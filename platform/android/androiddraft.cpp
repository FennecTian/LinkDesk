#include "androiddraft.h"
#include "app/AppController.h"
#include "ui/i18n/displaytext.h"

#include <QCoreApplication>
#include <QJniEnvironment>
#include <QJniObject>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>
#include <QUrl>

namespace {
constexpr auto DraftClass = "org/linkdesk/app/MobileDraft";
// 此指针仅在 Qt GUI 线程读写。顺序复制线程和 Activity 转交事件时不接触 QObject 状态。
QPointer<AndroidDraft> activeDraft;
void JNICALL javaChanged(JNIEnv *, jclass) {
    if (auto *app = QCoreApplication::instance())
        QMetaObject::invokeMethod(
            app,
            [] {
                if (activeDraft)
                    activeDraft->refresh();
            },
            Qt::QueuedConnection);
}
}

AndroidDraft::AndroidDraft(AppController *controller)
    : QObject(controller)
    , m_controller(controller) {
    activeDraft = this;
    QJniEnvironment env;
    const JNINativeMethod methods[] = { { const_cast<char *>("notifyChanged"), const_cast<char *>("()V"),
        reinterpret_cast<void *>(javaChanged) } };
    env.registerNativeMethods(DraftClass, methods, 1);
    refresh();
    recover();
    reclaim();
    // 只重试此前查库失败的提交；日常传输进度刷新不扫描历史附件。
    auto *cleanup = new QTimer(this);
    cleanup->setInterval(15000);
    connect(cleanup, &QTimer::timeout, this, [this] {
        if (!m_state.value("pendingId").toString().isEmpty())
            recover();
    });
    cleanup->start();
}

std::optional<QVariantMap> AndroidDraft::native(const char *action, const QVariantMap &args) {
    const auto json = QJsonDocument::fromVariant(args).toJson(QJsonDocument::Compact);
    const auto name = QJniObject::fromString(QString::fromLatin1(action));
    const auto payload = QJniObject::fromString(QString::fromUtf8(json));
    const auto result = QJniObject::callStaticObjectMethod(DraftClass, "dispatch",
        "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;", name.object<jstring>(),
        payload.object<jstring>());
    const auto envelope = QJsonDocument::fromJson(result.toString().toUtf8()).object();
    if (!envelope.value("ok").toBool()) {
        emit m_controller->notice(
            DisplayText::message(envelope.value("error").toString(QStringLiteral("Android 草稿暂不可用"))));
        return std::nullopt;
    }
    return envelope.value("value").toObject().toVariantMap();
}

void AndroidDraft::refresh() {
    auto snapshot = native("snapshot");
    if (!snapshot)
        return;
    const auto noticeId = snapshot->take("noticeId").toString();
    const auto notice = snapshot->take("noticeText").toString();
    if (!noticeId.isEmpty() && noticeId != m_noticeId) {
        m_noticeId = noticeId;
        QTimer::singleShot(0, this, [this, noticeId, notice] {
            emit m_controller->notice(DisplayText::message(notice));
            native("ackNotice", { { "id", noticeId } });
        });
    }
    if (m_state != *snapshot) {
        // 首次启动由 TransferService 主动检查。后续授权或撤销时，即使已关闭定时检查也立即更新。
        const bool accessChanged = m_state.contains("storageAllowed")
            && m_state.value("storageAllowed").toBool() != snapshot->value("storageAllowed").toBool();
        m_state = std::move(*snapshot);
        emit m_controller->androidDraftChanged();
        if (accessChanged)
            m_controller->command("scanInbox");
    }
}

void AndroidDraft::setQuota(qint64 bytes) {
    if (m_quota != bytes && native("setQuota", { { "bytes", bytes } }))
        m_quota = bytes;
}

void AndroidDraft::recover() {
    // 界面崩溃或系统回收时，发件箱事务可能已经成功。查原提交号后只清理属于该次提交的项目。
    const auto id = m_state.value("pendingId").toString();
    if (id.isEmpty())
        return;
    const QVariantMap key { { "submissionId", id } };
    const auto status = m_controller->command("androidSubmissionStatus", key);
    if (!status.isValid())
        return;
    native("finish", { { "submissionId", id }, { "success", status.toBool() } });
    refresh();
}

void AndroidDraft::reclaim() {
    if (m_reclaimRunning) {
        m_reclaimAgain = true;
        return;
    }
    m_reclaimRunning = true;
    QTimer::singleShot(0, this, [this] { reclaimPage({ }); });
}

void AndroidDraft::reclaimPage(QString after) {
    // 历史可能含数千个稳定源。按索引每页最多四个，下一帧再继续。
    const auto page = native("garbage", { { "after", after } });
    const auto paths = page ? page->value("paths").toStringList() : QStringList();
    if (paths.isEmpty()) {
        m_reclaimRunning = false;
        if (m_reclaimAgain) {
            m_reclaimAgain = false;
            reclaim();
        }
        return;
    }
    const auto ordinary = m_state.value("files").toStringList();
    QStringList done;
    for (const auto &path : paths) {
        if (ordinary.contains(path) || ordinary.contains(QUrl::fromLocalFile(path).toString()))
            continue;
        if (m_controller->command("releaseAndroidSource", { { "path", path } }).toBool())
            done << path;
    }
    if (!done.isEmpty())
        native("ackGarbage", { { "paths", done } });
    QTimer::singleShot(16, this, [this, last = paths.last()] { reclaimPage(last); });
}

std::optional<QVariant> AndroidDraft::command(const QString &action, const QVariantMap &args) {
    if (action == "requestStoragePermission")
        return native("requestStoragePermission").has_value();
    if (action == "listStorageFolders") {
        const auto result = native("listStorageFolders", args);
        return result ? QVariant(*result) : QVariant(false);
    }
    if (action == "shareAndroidFile")
        return native("shareFile", args).has_value();
    if (action == "sendAndroidDraft") {
        auto data = native("begin",
            { { "textAsFile", args.value("textAsFile").toBool() },
                { "seenBatch", m_state.value("activation") } });
        if (!data) {
            refresh();
            return false;
        }
        const auto id = data->value("submissionId").toString();
        bool queued = m_controller->command("sendDraft", *data).toBool();
        if (!queued) {
            const auto status = m_controller->command("androidSubmissionStatus", { { "submissionId", id } });
            if (!status.isValid()) {
                refresh();
                return false;
            }
            queued = status.toBool();
        }
        native("finish", { { "submissionId", id }, { "success", queued } });
        refresh();
        return queued;
    }
    static const QHash<QString, QByteArray> operations { { "editAndroidDraft", "edit" },
        { "pickAndroidFiles", "pick" }, { "retryAndroidItem", "retry" }, { "removeAndroidItem", "remove" },
        { "cancelAndroidBatch", "cancel" } };
    const auto it = operations.constFind(action);
    if (it == operations.cend())
        return std::nullopt;
    auto payload = args;
    if (action == "editAndroidDraft" && args.contains("text"))
        payload.insert("seenText", m_state.value("text"));
    if (!native(it.value().constData(), payload))
        return false;
    refresh();
    if (action == "cancelAndroidBatch" || action == "removeAndroidItem")
        reclaim();
    return true;
}
