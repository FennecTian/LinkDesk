// 网络拓扑服务。Engine 调用 probe() 发起发现，Router 把邻居的控制帧交给 handle()，界面和选路器从 graph() 取图。
#pragma once
#include "../network/transport.h"
#include <QHash>
#include <QSet>
#include <QTimer>

class IndirectTrust;

// 每轮有自己的发现树、邀请、清单摘要及信道占用。所有方法在网络线程运行。
class Topology final : public QObject {
    Q_OBJECT
public:
    // net 由引擎持有。这里借用它的认证信道、设备身份与邻居配置，订阅连接变化。
    explicit Topology(Transport &net, QObject *parent = nullptr);
    ~Topology() override;
    // 加载本范围的 topology.cbor，准备好本机签名快照后启动定时器。失败时经 error 报告原因。
    bool open(QString directory, QString scope, QVariantMap config, QString *error);
    // 接收本机设置的副本，把产生变化的邻边和转发许可通告给当前邻居。
    void configure(QVariantMap config);
    // 定时发起完整探测，传 0 关闭。已在进行的轮次、连接变化触发的补探测照常执行。
    void setProbeInterval(int seconds);
    // 返回新轮次的 UUID。发现、收齐确认和释放均异步进行，进度由 status() 报告。
    QString probe();
    // peer 是实际送来这帧的已认证邻居。拓扑层识别并消费帧时返回 true，包括无效的本层帧。
    bool handle(const QString &peer, const QCborMap &frame);
    // 取本轮成员、本机及已连接直邻中的可用图，供选路和绘图。
    QVariantMap graph() const;
    // 取各来源最新的已保存快照，可包含本轮未探到的设备。
    QVariantMap known() const;
    // 只在当前已核对的拓扑内向指定远端交换终端身份卡，不创建直接通道。
    bool requestIndirectTrust(const QString &id, QString *error);
    bool answerIndirectTrust(const QString &requestId, bool allow, QString *error);
    QVariantList indirectTrustRequests() const;
    QVariantMap indirectTrustStatus() const;
    QString status() const { return m_status; }
signals:
    // 本机视图或轮次进度有变化时通知引擎刷新。issue() 传回写盘等错误的具体原因。
    void changed();
    void issue(const QString &message);

private:
    friend class IndirectTrust;
    std::unique_ptr<IndirectTrust> m_trust;
    struct Round {
        // parent 为空表示本机是根。其他节点沿首次收到 EXPLORE 的邻边向上报告。
        QString parent, phase = "discover";
        // pending 是还等结论的邻居，invited 是已发邀请的邻居，children 是交回子树报告的分支。
        // held 记录这轮占用的信道。confirmed 按成员计数，released 按直接子节点计数。
        QSet<QString> pending, invited, children, held, confirmed, released;
        QVariantMap members, proofs; // 来源签名快照，以及绑定本轮摘要的逐台确认。
        // 按邻居记录最近发送 EXPLORE 的时间，单位为毫秒。
        QHash<QString, qint64> lastInvite;
        // digest 是本轮成员及各自签名快照的 SHA-256，各方以相同摘要确认同一份清单。
        QByteArray digest;
        qint64 started = 0, stageAt = 0, retryAt = 0;
        // serial 只用于本机比较并发轮次的先后。跨设备通信使用轮次 UUID。
        quint64 serial = 0;
    };
    Transport &m_net;
    QString m_path, m_scope, m_status;
    // m_latest 保留各来源的最高已采纳版本。m_members 是上次本机成功应用的成员集合。
    QVariantMap m_config, m_latest, m_members, m_localPacket;
    quint64 m_next = 0, m_applied = 0;
    QHash<QString, Round> m_rounds;
    // 已结束轮次短期保留，用于识别迟到的邀请、给原父节点重发 RELEASED。
    QHash<QString, qint64> m_finished;
    QVariantMap m_releaseReplies;
    QString m_lastRound;
    QByteArray m_lastDigest;
    QTimer m_tick, m_autoProbe, m_periodicProbe;
    QSet<QString> m_expected; // 正常释放临时会话时保留本轮观测。
    QVariantMap snapshot();
    QVariantMap verify(const QVariantMap &packet, const QString &id) const;
    bool save();
    bool learn(const QString &id, const QVariantMap &packet);
    void pushLocal(const QString &syncPeer = { });
    void start(const QString &id, const QString &parent);
    void advance(const QString &id);
    void apply(const QString &id);
    void sendMap(const QString &id);
    void acknowledge(const QString &id);
    void release(const QString &id);
    void finish(const QString &id, bool ok);
    void tick();
    void send(const QString &peer, const QString &op, const QString &id, const QVariantMap &data = { });
};
