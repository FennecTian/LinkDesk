// 范围内的间接身份交换。中继只转交端点签名的控制消息，证书固定由两个终端分别决定。
#pragma once
#include <QCborMap>
#include <QHash>
#include <QVariantMap>
class Topology;

class IndirectTrust final {
public:
    explicit IndirectTrust(Topology &top)
        : m_top(top) { }
    bool request(const QString &id, bool manual, QString *error);
    bool answer(const QString &requestId, bool allow, QString *error);
    QVariantList requests() const;
    QVariantMap status() const;
    void receive(const QString &neighbor, const QCborMap &frame);
    void refresh() { m_dirty = m_review = true; }
    void tick();

private:
    struct Exchange {
        QString id, challenge, remoteCard, firstPin, lastPin;
        QStringList path; // 始终从最初请求者指向答复者，回复逐跳逆向返回。
        qint64 expires = 0, lastStep = 0;
        int retries = 0;
        bool manual = false, awaitingApproval = false, shared = false, receivedOffer = false;
        bool approved = false, remotePinned = false, remoteWaiting = false, declined = false;
    };
    struct Delivery {
        Exchange exchange;
        QCborMap frame;
        QString next;
        qint64 expires;
        bool autoGrant; // 自动出示本机卡时，在排队期间关闭授权须撤销尚未送出的帧。
    };
    Topology &m_top;
    QHash<QString, Exchange> m_in, m_out;
    QHash<QByteArray, qint64> m_seen;
    QList<Delivery> m_queue;
    QVariantMap m_status, m_graph;
    QHash<QString, QStringList> m_verifiedLinks;
    QHash<QString, qint64> m_retryAfter;
    qint64 m_nextScan = 0;
    bool m_dirty = true, m_review = true;
    void syncGraph();
    QStringList route(const QString &target) const;
    bool validPath(const Exchange &exchange) const;
    bool transmit(const Exchange &exchange, const QString &phase, const QVariantMap &fields = { });
    bool sendOffer(const Exchange &exchange);
    void retry(const QString &id, qint64 time);
    bool submit(const Exchange &exchange, const QCborMap &frame, const QString &next, bool autoGrant = false);
    QString localCard() const;
    bool matchesCard(const QString &card, const QString &peer, const QString &pin) const;
    bool pin(const QString &card, const QString &peer, const QString &fingerprint, QString *error);
    void offer(Exchange &exchange, const QVariantMap &body);
    void result(Exchange &exchange, const QVariantMap &body);
    bool respond(Exchange &exchange, bool grant, bool waiting);
    void update(const QString &peer, const QString &code, qint64 expires);
};
