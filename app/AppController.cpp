// QML 调用此对象收发命令。剪贴板、打开文件和窗口由 GUI 线程处理，网络与数据库命令交给 Engine。
#include "AppController.h"
#ifdef Q_OS_ANDROID
#include "platform/android/androiddraft.h"
#include <QStandardPaths>
#endif
#include "ui/i18n/displaytext.h"
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QImageReader>
#include <QMimeData>
#include <QProcess>
#include <QUrl>
#include <QUuid>
#include <utility>
AppController::AppController(Engine *engine, const QString &profile, QObject *parent)
    : QObject(parent)
    , m_engine(engine)
    , m_profile(profile) {
    // 引擎和控制器属于不同线程。更新信号排入 GUI 事件队列，由这里接收整份快照。
    connect(engine, &Engine::updated, this, [this](const QVariantMap &s) {
        // 先替换缓存再通知绑定，同一次界面刷新读到同一份状态。
        const auto previousLanguage = interfaceLanguage();
        m_state = s;
#ifdef Q_OS_ANDROID
        if (m_android)
            m_android->setQuota(m_state.value("local").toMap().value("quotaMiB").toLongLong() * 1048576);
#endif
        const auto currentLanguage = interfaceLanguage();
        if (currentLanguage != previousLanguage)
            emit languageChanged(currentLanguage);
        retranslate();
    });
    connect(engine, &Engine::notice, this, [this](const QString &text) { emit notice(DisplayText::message(text)); });
    // 窗口加载前同步取一次初始快照。主线程等到引擎填好 m_state 才继续构造界面。
    QMetaObject::invokeMethod(engine, [&] { m_state = engine->state(); }, Qt::BlockingQueuedConnection);
    retranslate();
#ifdef Q_OS_ANDROID
    m_android = new AndroidDraft(this);
    m_android->setQuota(m_state.value("local").toMap().value("quotaMiB").toLongLong() * 1048576);
#endif
}
QVariantMap AppController::androidDraft() const {
#ifdef Q_OS_ANDROID
    if (m_android) return m_android->state();
#endif
    return {};
}
QString AppController::interfaceLanguage() const {
    return DisplayText::languageTag(m_state.value("local").toMap().value("language").toString());
}
QString AppController::licenseText() const {
    QFile license(QStringLiteral(":/LICENSE"));
    if (!license.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(license.readAll());
}
void AppController::retranslate() {
    m_displayState = DisplayText::snapshot(m_state);
    // 设备列表、网络图与设置表单只在其内容变化时更新，传输进度不会重建这些控件。
    auto workspace = m_displayState;
    workspace.remove("messages");
    if (workspace != m_workspaceState) {
        m_workspaceState = std::move(workspace);
        emit workspaceStateChanged();
    }
    emit stateChanged();
}
#ifdef Q_OS_ANDROID
static bool privateAndroidPath(const QString &path) {
    const auto root = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return !root.isEmpty() && QDir::cleanPath(path).startsWith(root + '/');
}

bool AppController::openAndroidFolder(const QString &directory, const QString &filename) {
    const bool external = !privateAndroidPath(directory);
    if (external) {
        const auto opened = m_android->openStorageFolder(directory);
        if (!opened || *opened)
            return opened.value_or(false);
        // 无文件管理器接受目录 Intent 时使用内置列表。
    } else if (filename.isEmpty()) {
        // 私有存储只允许浏览内置收件目录及其子目录，不能进入设备资料或密钥目录。
        const auto root = m_state.value("local").toMap().value("defaultInbox").toString();
        const auto path = QDir::cleanPath(directory);
        // Android 不保证应用能解析 /data/user/0 上层的规范路径。只逐级检查应用可访问的目录。
        bool allowed = !root.isEmpty() && (path == root || path.startsWith(root + '/'));
        for (QFileInfo current(path); allowed; current.setFile(current.absolutePath())) {
            allowed = current.isDir() && current.isReadable() && !current.isSymLink();
            if (current.absoluteFilePath() == root || current.isRoot())
                break;
        }
        if (!allowed) {
            emit notice(DisplayText::message("无法打开当前收件目录"));
            return false;
        }
    }
    QDir::Filters filter = QDir::Files | QDir::NoSymLinks | QDir::Hidden | QDir::NoDotAndDotDot;
    if (filename.isEmpty())
        filter |= QDir::Dirs;
    const auto entries = QDir(directory).entryInfoList(filter, QDir::Name | QDir::DirsFirst);
    QVariantList files;
    int selected = -1;
    for (const auto &entry : entries) {
        if (entry.fileName() == ".incoming-part" && entry.fileName() != filename)
            continue;
        if (entry.fileName() == filename)
            selected = files.size();
        files.append(QVariantMap { { "name", entry.fileName() }, { "path", entry.absoluteFilePath() },
            { "size", entry.size() }, { "isDirectory", entry.isDir() } });
    }
    if (selected < 0 && !filename.isEmpty()) {
        emit notice(DisplayText::message("无法打开文件所在文件夹"));
        return false;
    }
    emit attachmentFolderRequested(directory, files, selected);
    return true;
}
#endif
QVariant AppController::command(const QString &action, const QVariantMap &args) {
#ifdef Q_OS_ANDROID
    if (m_android) {
        if (auto result = m_android->command(action, args))
            return *result;
        if (action == "saveLocal" && args.contains("inbox")) {
            const auto path = args.value("inbox").toString();
            const auto defaultInbox = m_state.value("local").toMap().value("defaultInbox").toString();
            if (path != defaultInbox && !m_android->validateStorageFolder(path))
                return false;
        }
        if (action == "openStorageFolder")
            return openAndroidFolder(args.value("path").toString());
    }
#endif
    if (action == "openInbox") {
        const auto inbox = command("desktopSettings").toMap().value("inbox").toString();
#ifdef Q_OS_ANDROID
        return openAndroidFolder(inbox);
#else
        if (QFileInfo(inbox).isDir() && QDesktopServices::openUrl(QUrl::fromLocalFile(inbox)))
            return true;
        emit notice(DisplayText::message("无法打开当前收件目录"));
        return false;
#endif
    }
    if (action == "quitApplication") {
        // 选择已由窗口确认。下一次事件循环退出后，main 会收尾工作线程与正在使用的资料。
        QMetaObject::invokeMethod(qApp, [] { QCoreApplication::exit(0); }, Qt::QueuedConnection);
        return true;
    }
    if (action == "openScope") {
        const auto scope = args.value("scope").toString().trimmed();
        if (scope.isEmpty() || scope.size() > 96) {
            emit notice(DisplayText::message("请输入 1–96 个字符的范围名"));
            return false;
        }
        if (scope == m_state.value("local").toMap().value("scope").toString())
            return true;
        // 新进程沿用资料根目录，并显式传入目标范围名。启动入口按这两个参数查找已有窗口。
        auto executable = QCoreApplication::applicationFilePath();
#ifdef Q_OS_LINUX
        // AppImage 的挂载点随原进程退出而释放。新窗口从镜像独立启动，稍后仍能加载插件。
        const QString image = qEnvironmentVariable("APPIMAGE");
        if (!image.isEmpty() && QFileInfo(image).isExecutable())
            executable = image;
#endif
        const bool started = QProcess::startDetached(executable, { "--profile", m_profile, "--scope", scope });
        if (!started)
            emit notice(DisplayText::message("无法打开这个范围的窗口"));
        return started;
    }
    if (action == "copy") {
        const auto text = args.value("text").toString();
        auto *clipboard = QGuiApplication::clipboard();
        clipboard->setText(text);
        if (clipboard->text() == text)
            return true;
        emit notice(DisplayText::message("无法写入剪贴板"));
        return false;
    }
    if (action == "copyAttachments") {
        const auto items = args.value("items").toList();
        if (items.isEmpty())
            return false;
        QList<QUrl> urls;
        for (const auto &item : items) {
            const QFileInfo file(item.toMap().value("path").toString());
            // 路径可能在消息进入历史后被移动。先检查整组，再一次写入剪贴板。
            if (!file.isFile()) {
                emit notice(DisplayText::message("文件已移动或删除"));
                return false;
            }
            urls.append(QUrl::fromLocalFile(file.absoluteFilePath()));
        }
        auto *data = new QMimeData;
        data->setUrls(urls);
        if (urls.size() == 1 && items.first().toMap().value("kind") == "image") {
            // 资源管理器使用文件列表；画图等编辑器从同一份剪贴板读取原图像素。
            QImageReader reader(urls.first().toLocalFile());
            reader.setAutoTransform(true);
            const auto image = reader.read();
            if (!image.isNull())
                data->setImageData(image);
            else
                emit notice(DisplayText::message("图片无法解码，已按文件复制"));
        }
        auto *clipboard = QGuiApplication::clipboard();
        clipboard->setMimeData(data);
        const auto *stored = clipboard->mimeData();
        if (stored && stored->urls() == urls)
            return true;
        emit notice(DisplayText::message("无法写入剪贴板"));
        return false;
    }
    if (action == "clipboardFiles") {
        const auto *data = QGuiApplication::clipboard()->mimeData();
        QStringList files;
        if (data) {
            for (const auto &url : data->urls()) {
                const auto path = url.toLocalFile();
                if (!QFileInfo(path).isFile())
                    return QStringList();
                files.append(path);
            }
        }
        return files;
    }
    if (action == "clipboardImage") {
        // 在 GUI 线程从系统剪贴板取图像。空路径会让撰写区保留现有草稿。
        auto im = QGuiApplication::clipboard()->image();
        if (im.isNull())
            return QString();
        auto folder = m_state.value("local").toMap().value("draftDirectory").toString();
        QDir().mkpath(folder);
        // 一张粘贴图对应一个独立的 PNG 路径，多次粘贴不会覆盖前一张。
        auto path = folder + "/clipboard-" + QUuid::createUuid().toString(QUuid::WithoutBraces) + ".png";
        if (!im.save(path, "PNG")) {
            emit notice(DisplayText::message("无法保存剪贴板图片"));
            return QString();
        }
        // 只有文件保存成功才把路径交给 QML 加入待发附件。
        return path;
    }
    if (action == "openFile" || action == "openContainingFolder") {
        const QFileInfo file(args.value("path").toString());
#ifdef Q_OS_ANDROID
        if (!privateAndroidPath(file.absoluteFilePath()) && !androidDraft().value("storageAllowed").toBool()) {
            emit notice(DisplayText::message("请先在本机设置中授权访问外部存储"));
            return false;
        }
#endif
        if (!file.isFile()) {
            emit notice(DisplayText::message("文件已移动或删除"));
            return false;
        }
        if (action == "openFile") {
#ifdef Q_OS_ANDROID
            if (!privateAndroidPath(file.absoluteFilePath()))
                return m_android->viewStorageFile(file.absoluteFilePath());
#endif
            if (QDesktopServices::openUrl(QUrl::fromLocalFile(file.absoluteFilePath())))
                return true;
            emit notice(DisplayText::message("无法打开文件"));
            return false;
        }
        // 历史收件可能存放在旧目录，发件指向实际源文件。两者都从本条附件取父目录。
#ifdef Q_OS_ANDROID
        return openAndroidFolder(file.absolutePath(), file.fileName());
#else
        if (QDesktopServices::openUrl(QUrl::fromLocalFile(file.absolutePath())))
            return true;
        emit notice(DisplayText::message("无法打开文件所在文件夹"));
        return false;
#endif
    }
    QVariant answer;
    QString error;
    // 发送命令返回本地入队结果。传输层随后在线程池计算文件摘要，在引擎线程按窗口分块发送。
    // 投递到引擎线程并阻塞当前调用。返回时 answer 与 error 已写完，闭包引用的局部变量仍在栈上。
    QMetaObject::invokeMethod(
        m_engine, [&] { answer = m_engine->command(action, args, &error); }, Qt::BlockingQueuedConnection);
    // 回到 GUI 线程后显示错误；调用者用返回值决定是否清空草稿或关闭编辑框。
    if (!error.isEmpty())
        emit notice(DisplayText::message(error));
#ifdef Q_OS_ANDROID
    if (m_android && (action == "forceDeleteMessage" || action == "forceClearHistory" || action == "clearHistory" || action == "clearCache"))
        m_android->reclaim();
#endif
    return answer;
}
