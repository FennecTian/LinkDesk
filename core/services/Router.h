#pragma once
#include "../network/tlstunnel.h"
#include "../routing/Routes.h"
#include "../topology/Topology.h"
#include "../transfer/TransferService.h"
#include <QElapsedTimer>
#include <QQueue>
#include <QSharedPointer>

// 路由器只为当前在线的一笔投递转接 TLS 字节。发件、续传和最终回执属于两个终端。
class Router final : public QObject {
    Q_OBJECT
public:
    // 借用同一引擎线程内的三个服务。Engine 在这些服务之前销毁 Router。
    Router(
        Transport &net, Topology &top, TransferService &transfer, QString scope, QObject *parent = nullptr);
    // 替换本机按目标保存的规则，并复核活动路径是否满足新的硬性要求。
    void configure(const QVariantMap &rules);
    // peer 是直接来帧的已认证邻居。路由器按帧类别交给拓扑、转交下一跳或交给终端。
    void receive(const QString &peer, const QCborMap &frame);
    // target 是业务对端 UUID。复用现有流或为正向任务发起建路，未能建路时通知传输层更新状态。
    void send(const QString &target, const QCborMap &frame);
signals:
    void issue(const QString &detail);

private:
    struct BusinessFrame {
        QCborMap frame;
        qint64 dataBytes;
    };
    struct Stream {
        // id 标识这一次建路，item 是跨重连保持的单项编号。
        QString id, item, kind, reason;
        QStringList path;
        // 本机在完整路径中的下标。0 是发件端，最后一个下标是收件端，中间位置只转发。
        int pos = 0;
        bool direct = false, directReady = false;
        // bytes 是声明的单项字节数，activity 和 opened 是自 Unix 纪元起的毫秒数。
        qint64 bytes = 0, activity = 0, opened = 0;
        qint64 forwardWire = 0, returnWire = 0;
        // 多跳和限速直连的两个终端持有内层 TLS；中继没有解密状态。
        std::unique_ptr<TlsTunnel> tls;
        QByteArray plain;
        QQueue<BusinessFrame> waiting;
    };
    using Session = QSharedPointer<Stream>;
    struct Packet {
        QString stream, peer;
        QCborMap frame;
        // cost 是计费字节，rate 为字节/秒，buffered 是该包实际计入队列的字节数。
        qint64 cost = 0, rate = 0, buffered = 0;
    };
    Transport &m_net;
    Topology &m_top;
    TransferService &m_transfer;
    QString m_scope, m_self;
    QVariantMap m_rules, m_graph;
    QHash<QString, Session> m_active;
    QHash<QString, QString> m_items;
    QHash<QString, QString> m_lastWriter;
    // 前两表的过期时间为系统毫秒，creditAt 使用单调时钟的纳秒数给每个邻居分配发送额度。
    QHash<QString, qint64> m_seen, m_failed, m_creditAt;
    QHash<QString, QQueue<Packet>> m_queues;
    QTimer m_timer;
    QElapsedTimer m_clock;
    qint64 m_buffered = 0;
    bool trusted(const QString &id) const;
    void sendFrame(const QString &target, const QCborMap &frame, qint64 dataBytes);
    bool eligible(const Session &s, QString *why) const;
    void configureGraph();
    void open(const QString &peer, const QCborMap &frame);
    void attach(const Session &s);
    void close(
        const Session &s, const QString &reason, const QString &skip = { }, const QString &failedEdge = { });
    bool wire(const Session &s, const QString &peer, const QCborMap &frame, qint64 cost = 0,
        qint64 bufferedBytes = -1);
    void drain();
    void pump(const Session &s);
    void deliver(const Session &s, const QCborMap &frame);
    void tick();
};
