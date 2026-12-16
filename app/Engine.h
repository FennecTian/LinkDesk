#pragma once
#include "../core/services/Router.h"
#include <QLockFile>
#include <QTimer>

// 一个引擎管理一个 profile 及范围。GUI 与无窗口入口共用命令和状态快照。
class Engine final : public QObject {
    Q_OBJECT
public:
    // 由工作线程收尾时销毁，按依赖关系依次释放路由、拓扑、传输和网络对象。
    ~Engine() override;
    // 在引擎线程打开 directory 下的指定范围。options 可覆盖名称、监听地址与端口，失败写入 error。
    bool open(const QString &directory, const QVariantMap &options, QString *error);
    // 桌面控制器和标准输入把命令投递到引擎线程。配置命令返回保存结果，state、probe 等返回各自的数据。
    QVariant command(const QString &action, QVariantMap args, QString *error);
    // 在引擎线程汇总在线设备、待收件和逐台回执，调用者持有返回的值副本。
    QVariantMap state() const;
signals:
    // 快照按刷新定时器合并推送，UI 收到后替换之前的状态。
    void updated(const QVariantMap &state);
    void notice(const QString &text);

private:
    QString m_dir, m_scope, m_listenStatus;
    QString m_profileRoot, m_androidShareRoot;
    QVariantMap m_config, m_diagnostics;
    // 锁持有至该范围的连接和任务库关闭，防止两个进程同时写同一份资料。
    std::unique_ptr<QLockFile> m_lock;
    Transport *m_net = nullptr;
    Topology *m_top = nullptr;
    TransferService *m_transfer = nullptr;
    Router *m_router = nullptr;
    QTimer *m_refresh = nullptr;
    bool save(const QVariantMap &config, QString *error);
    bool removeDevice(const QString &id, QString *error);
    bool listen(const QVariantMap &settings, QString *error);
    // 打开范围和成功保存刷新偏好后调用，不改动协议重试、保活和超时。
    void applyRefreshIntervals();
    void refresh();
    QVariantMap local() const { return m_config.value("local").toMap(); }
};
