// 主窗口的 QML 接口。它保存最近一次引擎快照，供各页面在 GUI 线程读取。
#pragma once
#include "Engine.h"
class AndroidDraft;
class AppController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap state READ state NOTIFY stateChanged)
    Q_PROPERTY(QVariantMap workspaceState READ workspaceState NOTIFY workspaceStateChanged)
    Q_PROPERTY(QVariantMap androidDraft READ androidDraft NOTIFY androidDraftChanged)
    Q_PROPERTY(QString licenseText READ licenseText CONSTANT)
public:
    // engine 已移交工作线程并完成 open；profile 是各网络范围共用的设备资料根目录。
    AppController(Engine *engine, const QString &profile, QObject *parent = nullptr);
    // 返回缓存的状态值，读取属性不会跨线程查询数据库。
    QVariantMap state() const { return m_displayState; }
    QVariantMap workspaceState() const { return m_workspaceState; }
    // Android 的分享进度、正文和收件人来自进程外可恢复的草稿。
    QVariantMap androidDraft() const;
    QString interfaceLanguage() const;
    QString licenseText() const;
    void retranslate();
    // QML 传命令名和字段表。发送返回是否成功入队，剪贴板图片返回文件路径，失败提示经 notice 发出。
    Q_INVOKABLE QVariant command(const QString &action, const QVariantMap &args = { });
signals:
    void stateChanged();
    void workspaceStateChanged();
    void androidDraftChanged();
    void attachmentFolderRequested(const QString &directory, const QVariantList &files, int selected);
    void languageChanged(const QString &language);
    void notice(const QString &text);

private:
    // 引擎的寿命由 main 的工作线程管理，控制器借用指针。
#ifdef Q_OS_ANDROID
    AndroidDraft *m_android = nullptr;
    bool openAndroidFolder(const QString &directory, const QString &filename = {});
#endif
    Engine *m_engine;
    QString m_profile;
    QVariantMap m_state;
    QVariantMap m_displayState;
    QVariantMap m_workspaceState;
};
