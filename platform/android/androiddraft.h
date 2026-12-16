#pragma once
#include <QObject>
#include <QVariantMap>
#include <optional>

class AppController;

// Qt GUI 线程与原生持久草稿之间的桥。控制器拥有此对象，引擎单独负责发件箱和已发送源引用。
class AndroidDraft final : public QObject {
public:
    explicit AndroidDraft(AppController *controller);
    QVariantMap state() const { return m_state; }
    std::optional<QVariant> command(const QString &action, const QVariantMap &args);
    void refresh();
    void reclaim();
    void setQuota(qint64 bytes);
    bool validateStorageFolder(const QString &path) {
        return native("validateStorageFolder", { { "path", path } }).has_value();
    }
    bool viewStorageFile(const QString &path) {
        return native("viewStorageFile", { { "path", path } }).has_value();
    }
    std::optional<bool> openStorageFolder(const QString &path) {
        const auto result = native("openStorageFolder", { { "path", path } });
        if (!result)
            return std::nullopt;
        return result->value("opened").toBool();
    }

private:
    std::optional<QVariantMap> native(const char *action, const QVariantMap &args = { });
    void recover();
    AppController *m_controller;
    QVariantMap m_state;
    void reclaimPage(QString after);
    bool m_reclaimRunning = false;
    bool m_reclaimAgain = false;
    QString m_noticeId;
    qint64 m_quota = -1;
};
