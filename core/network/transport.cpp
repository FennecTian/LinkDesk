// 相邻两台设备之间的一跳传输。setup() 注册握手回调，read() 收到第一帧后交给 greet() 检查 HELLO，
// 或交给 pair() 处理配对。
#include "transport.h"
#include "ChannelPaths.h"
#include "../ProfileFile.h"
#include "../protocol/wire.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFutureWatcher>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QPointer>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSet>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QTcpServer>
#include <QTimer>
#include <QUuid>
#include <QtConcurrentRun>
#include <functional>

using namespace Qt::StringLiterals;

namespace {
// QSslSocket 提前 bind 时，新建的内部 TCP 套接字会先读应用默认代理，稍后才继承外层设置。
// 进程启动时只设置一次直连基线。各通道只给自己的出站套接字设置按实际目标查询的代理。
void initializeDirectSockets() {
    QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
}
Q_COREAPP_STARTUP_FUNCTION(initializeDirectSockets)

// 握手限时包括 TCP 建连和 HELLO。进入配对审批后，tick() 改用邀请的截止时间。
constexpr int handshakeMs = 12000;
constexpr int reverseWindowMs = 3500;
const QByteArray addressPairAlpn = QByteArrayLiteral("linkdesk-address-pair/1");
const QByteArray channelTestAlpn = QByteArrayLiteral("linkdesk-channel-test/1");
const QByteArray bandwidthAlpn = QByteArrayLiteral("linkdesk-bandwidth/1");
constexpr qint64 sampleBytes = 4 * 1024 * 1024;
constexpr int sampleChunk = 128 * 1024;
constexpr int initialChunk = 4 * 1024;
// 写队列分别按单连接和整个 Transport 限额。send() 把 Qt 尚待加密和已经加密待发的字节都算进去。
constexpr qint64 linkBufferBytes = 2 * 1024 * 1024;
constexpr qint64 globalBufferBytes = 16 * 1024 * 1024;

bool fail(QString *error, const QString &message) {
    if (error)
        *error = message;
    return false;
}

// Qt 接受 TCP 连接后交出原生描述符，下面直接交给 QSslSocket 接管，避免先用普通 socket 读取 TLS 握手数据。
class Listener final : public QTcpServer {
public:
    using QTcpServer::QTcpServer;
    std::function<void(qintptr)> acceptSocket;

protected:
    void incomingConnection(qintptr socket) override { acceptSocket(socket); }
};

struct PeerSocket final : public QSslSocket {
    explicit PeerSocket(QObject *parent)
        : QSslSocket(parent) {
        // 邀请、地址配对和入站均直连。使用代理的普通通道在出拨之前覆盖此值。
        setProxy(QNetworkProxy::NoProxy);
    }
    // id 来自对端证书。wanted 是本机拨号前认定的目标，两者要在握手时核对。
    QString id;
    QString wanted;
    // 一条连接的双方共用 initiator 和 nonce。双向同时拨号时，两个值决定保留哪一条。
    QString nonce;
    QString initiator;
    QString endpoint;
    // 邀请连接临时保留身份卡和审批状态。pairPin 是申请方准备拨号时从邀请读取的公钥指纹。
    QString pairCard;
    QString pairPin;
    QString pairName;
    QString inviteToken;
    QString requestId;
    QString addressKey;
    enum AddressStep { Ordinary, Offer, Callback, Resume } addressStep = Ordinary;
    bool explicitTest = false;
    QString pathId;
    bool preferredDial = false;
    bool bandwidthOnly = false;
    bool bandwidthCapable = false;
    // 两端各自分配接收时钟编号。样本随这个 socket 一同销毁，不能移用于其他通道。
    QString localClockId, peerClockId;
    qint64 peerClockOffset = 0;
    QString sendSample, receiveSample;
    qint64 sampleSent = 0, sampleAcked = 0, sampleReceived = 0, sampleStartNs = 0;
    QList<qint64> sampleEnds;
    qint64 approvalDeadline = 0;
    bool pairFinished = false;
    bool outbound = false;
    bool useSystemProxy = false;
    bool pendingReconnect = false;
    bool probe = false;
    // greeted 表示 HELLO 已通过。业务帧还需要检查这条连接是否被选为该邻居的主连接。
    bool greeted = false;
    bool retired = false;
    bool remoteHold = false;
    bool closingIdle = false;
    qint64 created = 0;
    // 业务和租约更新 lastTraffic，所有有效帧更新 lastHeard。
    // 因此即使心跳正常，长时间没有业务且双方都无占用的通道仍能按时释放。
    qint64 lastTraffic = 0;
    qint64 lastHeard = 0;
    qint64 lastPing = 0;
    QByteArray buffer;
};

// 一次地址配对会跨越几条 TCP 连接。随机编号区分尝试，固定的 UUID 和公钥把反拨及重连绑定到首次 TLS 对端。
struct AddressPair {
    QString key, id, pin, remoteCard;
    QString host, observedHost;
    quint16 port = 0;
    bool initiator = false;
    bool approved = false;
    bool callbackSeen = false;
    bool reverseOk = false;
    bool committed = false;
    qint64 expires = 0, resumeAt = 0;
    int resumeAttempts = 0;
};

bool usableIp(const QHostAddress &ip) {
    return !ip.isNull() && !ip.isMulticast() && ip != QHostAddress::Any && ip != QHostAddress::AnyIPv4
        && ip != QHostAddress::AnyIPv6 && ip != QHostAddress::Broadcast;
}

// 这里只检查主机字段能否作为拨号输入。远端身份要等 TLS 握手时用证书确认。
bool validHost(const QString &host) {
    return !host.trimmed().isEmpty() && host.size() <= 253 && !host.contains(QChar::Null)
        && !host.contains(u'/') && !host.contains(u'\\') && !host.contains(u' ') && !host.contains(u'\n');
}

QVariantMap defaultPolicy() {
    return { { u"strategy"_s, u"keep"_s }, { u"dial"_s, true }, { u"pollSeconds"_s, 300 } };
}

// 导入的终端证书可以用于中继。要成为可用直邻，还须配置直接通道、解除暂停并通过封禁检查。
bool directAllowed(const QVariantMap &peer) {
    return peer.value(u"direct"_s).toBool() && !peer.value(u"blocked"_s).toBool()
        && !peer.value(u"policy"_s).toMap().value(u"paused"_s).toBool();
}
}

struct Transport::State {
    State(Transport *owner, ProxyLookup lookup)
        : q(owner)
        , proxyLookup(std::move(lookup))
        , listener(owner)
        , timer(owner) {
        // 连接超时和重试都使用单调时钟，以免调整系统时间后已有会话提前过期。
        elapsed.start();
        // 监听用户选定的本机地址。HTTP 代理不能为直邻提供入站 TCP 监听。
        listener.setProxy(QNetworkProxy::NoProxy);
        listener.acceptSocket = [this](qintptr descriptor) {
            auto *sock = new PeerSocket(q);
            if (!sock->setSocketDescriptor(descriptor)) {
                sock->deleteLater();
                return;
            }
            // 未完成握手和等待审批的连接也占用名额，最多同时保留 96 条。
            if (sessions.size() >= 96) {
                sock->abort();
                sock->deleteLater();
                return;
            }
            // 先绑定证书检查和读写回调，再让这个 socket 以 TLS 服务端身份开始握手。
            setup(sock);
            sock->startServerEncryption();
        };
        timer.setInterval(500);
        QObject::connect(&timer, &QTimer::timeout, q, [this] { tick(); });
    }
    Transport *q;
    ProxyLookup proxyLookup;
    Identity self;
    Listener listener;
    QTimer timer;
    QElapsedTimer elapsed;
    QString directory;
    QString advertisedHost;
    quint16 advertisedPort = 0;
    QString scope = u"default"_s;
    QString selfId;
    // records 是当前范围 peers.json 的内存副本，按设备 UUID 索引。
    QVariantMap records;
    QVariantMap channelDefaults = defaultPolicy();
    bool allowlistEnabled = false;
    QSet<QString> allowlist;
    // sessions 包含握手中、审批中和已就绪的连接。chosen 每个邻居只留一条，业务收发都检查它。
    QSet<PeerSocket *> sessions;
    QHash<QString, PeerSocket *> chosen;
    // 每项任务用自己的 reason 持有通道。一项任务结束时，其他任务的占用仍然有效。
    QHash<QString, QSet<QString>> holds;
    QHash<QString, int> failures;
    QHash<QString, qint64> nextDial;
    QSet<QString> reverseTried;
    QSet<QString> backpressure;
    // 一个实例同时开放一个入口。生成新邀请使上一份失效，成功后立即清除凭据。
    QString inviteToken;
    qint64 inviteDeadline = 0;
    QHash<QString, PeerSocket *> approvals;
    QString pairMode = u"prompt"_s, localName, addressStatus;
    QHash<QString, std::shared_ptr<AddressPair>> addressPairs;
    // 测速按队列串行运行，避免两条候选链路互抢带宽。入站样本计数在各 socket 独立维护。
    struct SpeedJob { QString peer, path; };
    QList<SpeedJob> speedJobs;
    bool speedBatchActive = false;
    QHash<QString, QSet<QString>> chooseAfterTests; // 仅记录本批次纳入优选的设备及其候选通道编号。
    SpeedJob measuring;
    QVariantMap measuredConfig;
    PeerSocket *measurementSocket = nullptr;

    void pairingStatus(const QString &text) {
        addressStatus = text;
        emit q->changed();
    }

    bool writeRecords(const QVariantMap &data, QString *error) {
        const auto bytes = QJsonDocument(QJsonObject::fromVariantMap(data)).toJson(QJsonDocument::Compact);
        QSaveFile file(QDir(directory).filePath(u"peers.json"_s));
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
            return fail(error, ProfileFile::writeError(file));
        return true;
    }

    bool savePeer(const QString &id, const QVariantMap &record, QString *error) {
        // 先改副本，将整个记录文件提交成功后再换内存版本。写盘出错时，界面仍看到上次成功的记录。
        auto next = records;
        next[id] = record;
        if (!writeRecords(next, error))
            return false;
        records = std::move(next);
        emit q->changed();
        return true;
    }

    QVariantMap peer(const QString &id) const {
        const auto p = records.value(id).toMap();
        return p.value("forgotten").toBool() ? QVariantMap{} : p;
    }
    bool onList(const QString &id) const { return !allowlistEnabled || allowlist.contains(id); }
    bool mayPair(const QString &id) const { return onList(id) && !peer(id).value("blocked").toBool(); }
    bool canUse(const QString &id) const { return onList(id) && directAllowed(peer(id)); }
    bool mayMeasure(const QString &id) const {
        const auto p = peer(id);
        return onList(id) && p.value("direct").toBool() && !p.value("blocked").toBool();
    }
    // 普通通道可以另建测速会话。仅连入通道必须复用这条路径上已认证的实际连接。
    bool hasMeasurementPath(const QString &id, const QVariantMap &path) const {
        const auto *s = chosen.value(id);
        if (s && s->pendingReconnect && s->pathId == path.value("channelId"))
            return false;
        return !ChannelPaths::incomingOnly(path) || (s && !s->retired && !s->outbound
            && s->pathId == path.value("channelId") && s->state() == QAbstractSocket::ConnectedState);
    }
    static bool sameEndpoint(const QVariantMap &a, const QVariantMap &b, bool includeProxy = true) {
        if (ChannelPaths::incomingOnly(a) && ChannelPaths::incomingOnly(b))
            return a.value("localHost") == b.value("localHost");
        if (includeProxy && a.value("useSystemProxy").toBool() != b.value("useSystemProxy").toBool())
            return false;
        for (const auto key : {"remoteHost", "remotePort", "localHost", "localPort"})
            if (a.value(key) != b.value(key))
                return false;
        return true;
    }
    void reconnect(const QString &id, PeerSocket *keep = nullptr) {
        // 先把路由层在旧信道上的流收尾。恢复时由任务回到已确认偏移重新建路。
        nextDial.remove(id);
        failures.remove(id);
        const auto copy = sessions;
        for (auto *s : copy)
            if (s != keep && (s->wanted == id || s->id == id) && !s->bandwidthOnly && s->addressStep == PeerSocket::Ordinary
                && s->requestId.isEmpty() && s->pairCard.isEmpty() && s->pairPin.isEmpty())
                retire(s);
        if (canUse(id) && localHold(id))
            dial(id, false);
    }
    bool localHold(const QString &id) const {
        const auto rule = peer(id).value(u"policy"_s).toMap();
        return !holds.value(id).isEmpty() || rule.value(u"strategy"_s) == u"keep"_s;
    }
    bool busy(const PeerSocket *s) const {
        // 常连策略本身不占用业务流。每条经过本机的传输（包括接收和中继）都有独立的 hold。
        return !holds.value(s->id).isEmpty() || pending(s) || s == measurementSocket || !s->receiveSample.isEmpty();
    }

    // 两个方向各留最近一次结果。对方成功拨入只能证明这个方向可达，反向还要由本机实拨。
    void observation(
        const QString &id, bool outbound, bool success, const QString &address, const QString &detail) {
        auto record = peer(id);
        if (record.isEmpty())
            return;
        const auto obs = QVariantMap { { u"success"_s, success }, { u"endpoint"_s, address },
            { u"time"_s, QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs) },
            { u"detail"_s, detail } };
        record[outbound ? u"outbound"_s : u"inbound"_s] = obs;
        QString error;
        if (!savePeer(id, record, &error))
            emit q->diagnostic(id, error);
    }

    void retire(PeerSocket *s, const QString &reason = { }) {
        // 套接字错误、断开信号和主动关闭都可能走到这里。第一位调用者负责清理。
        if (s->retired)
            return;
        s->retired = true;
        if (measurementSocket == s)
            finishMeasurement(0, reason.isEmpty() ? u"测速信道已关闭"_s : reason);
        const auto id = s->wanted.isEmpty() ? s->id : s->wanted;
        // 旧连接的断开事件可能晚于新连接就绪。只有 chosen 还指向本连接时，才撤销该设备的在线状态。
        const bool primary = chosen.value(id) == s;
        if (primary)
            chosen.remove(id);
        sessions.remove(s);
        if (approvals.remove(s->requestId))
            emit q->changed();
        // 普通出拨在 HELLO 前失败才累计拨号退避。配对有单独的审批结果和过期时间。
        if (!s->bandwidthOnly && !s->greeted && s->outbound && !id.isEmpty() && s->pairCard.isEmpty()
            && s->addressStep == PeerSocket::Ordinary) {
            if (!reason.isEmpty())
                observation(id, true, false, s->endpoint, reason);
            if (!s->explicitTest) {
                // 常规失败从 1 秒逐次退避至 60 秒。手动检测有独立的结果，不调整业务拨号的重试时钟。
                const auto delay = qMin(60000, 1000 << qMin(6, failures.value(id)));
                failures[id] = qMin(6, failures.value(id) + 1);
                const auto backoff = elapsed.elapsed() + delay + QRandomGenerator::global()->bounded(350);
                nextDial[id] = qMax(nextDial.value(id), backoff);
                // 旧版同一邻居有多个备用端点。未手动选路时沿用重试轮转，每次把实际使用的策略同步给拓扑。
                auto p = peer(id);
                auto paths = p.value("paths").toList();
                const auto index = ChannelPaths::index(paths, s->pathId);
                if (!reason.isEmpty() && !s->useSystemProxy && !p.value("pinSelection").toBool()
                    && !chosen.contains(id) && index >= 0 && paths.size() > 1 && p.value("selectedPath") == s->pathId) {
                    ChannelPaths::project(p, paths, paths[(index + 1) % paths.size()].toMap().value("channelId").toString());
                    QString error;
                    if (savePeer(id, p, &error))
                        emit q->pathPolicyChanged();
                    else
                        emit q->diagnostic(id, error);
                }
            }
        }
        // 反拨失败时仍在等发起方重连。初次连接还未获准就断开则可以直接报告失败。
        const auto attempt = addressPairs.value(s->addressKey);
        if (attempt && s->addressStep == PeerSocket::Offer && !attempt->approved) {
            addressPairs.remove(s->addressKey);
            if (!s->pairFinished)
                pairingStatus(reason.isEmpty() ? u"配对连接已关闭"_s : reason);
        }
        s->abort();
        s->deleteLater();
        if (!reason.isEmpty() && !s->pairFinished)
            emit q->diagnostic(id, reason);
        // 冗余连接结束只清理自身。主连接结束才通知业务层邻居已断开。
        if (primary) {
            if (s->closingIdle && !localHold(id))
                emit q->idleReleased(id);
            emit q->lost(id);
            emit q->changed();
        }
    }

    // 取用终端证书也检查白名单和封禁。因此即使中间邻居可用，仍可单独停用远端终端的身份。
    QByteArray certDer(const QString &id) const {
        const auto p = peer(id);
        return !onList(id) || p.value(u"blocked"_s).toBool()
            ? QByteArray()
            : QByteArray::fromBase64(p.value(u"certificate"_s).toByteArray());
    }

    QString authenticate(PeerSocket *s, bool checkingCertificate = false) const {
        // 从 TLS 实际出示的 DER 证书提取 UUID。证书解析或自签校验失败会得到空编号。
        const auto der = s->peerCertificate().toDer();
        const auto id = Identity::idFromCertificate(der);
        const auto p = peer(id);
        if (id.isEmpty() || id == selfId || p.value(u"blocked"_s).toBool())
            return { };
        // 指纹取证书中的公钥。已有 UUID 对应另一把钥匙时，直接拒绝，同名邀请也不能覆盖旧记录。
        const auto fingerprint = Identity::fingerprintOf(der);
        if (!p.isEmpty() && p.value(u"fingerprint"_s).toString() != fingerprint)
            return { };
        if (s->outbound && s->addressStep != PeerSocket::Ordinary) {
            const auto attempt = addressPairs.value(s->addressKey);
            if (!attempt || !onList(id))
                return { };
            // 首拨使用用户输入的地址。后续主动连接必须出示首次捕获的同一公钥。
            return (attempt->id.isEmpty() || (attempt->id == id && attempt->pin == fingerprint)) ? id : QString();
        }
        // 首次申请方尚未保存邻居记录，按邀请里预先核对的 UUID 和完整指纹验证这次拨号。
        if (!s->pairPin.isEmpty())
            return (onList(id) && s->wanted == id && s->pairPin == fingerprint) ? id : QString();
        // 有有效邀请时允许入站 TLS 进入配对专用状态。正常 HELLO 仍要求已有邻居且固定公钥匹配。
        // sslErrors 回调早于 Qt 发布 ALPN。先校验证书结构、自签和既有公钥，encrypted 再按最终协商的协议判定权限。
        if (!s->outbound && (checkingCertificate || (!inviteToken.isEmpty() && inviteDeadline > elapsed.elapsed())
                || s->sslConfiguration().nextNegotiatedProtocol() == addressPairAlpn))
            return id;
        if (s->bandwidthOnly || s->sslConfiguration().nextNegotiatedProtocol() == bandwidthAlpn)
            return mayMeasure(id) && (!s->outbound || s->wanted == id)
                    && fingerprint == p.value("fingerprint").toString() ? id : QString();
        // UUID 只标识资料，握手必须证明对端持有该记录固定的公钥。
        if (!canUse(id) || (s->outbound && s->wanted != id)
            || p.value(u"fingerprint"_s).toString() != fingerprint)
            return { };
        return id;
    }

    qint64 pending(const PeerSocket *s) const { return s->bytesToWrite() + s->encryptedBytesToWrite(); }

    bool write(PeerSocket *s, wire::FrameClass type, const QCborMap &map) {
        // 控制帧走 0 号流。发起方用 1 号流发业务，接入方用 2 号流，read() 会按相反方向核对。
        const auto stream = type == wire::FrameClass::Application ? (s->outbound ? 1u : 2u) : 0u;
        const auto bytes = wire::encode(type, stream, map);
        return !bytes.isEmpty() && s->write(bytes) == bytes.size();
    }

    // HELLO 把协议版本、范围、设备号与此次拨号关联。接入方会回送发起者及其随机编号。
    void hello(PeerSocket *s) {
        s->localClockId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        write(s, wire::FrameClass::Hello,
            { { u"v"_s, 1 }, { u"scope"_s, scope }, { u"id"_s, selfId }, { u"nonce"_s, s->nonce },
                { u"clockId"_s, s->localClockId }, { u"clockMs"_s, elapsed.elapsed() },
                { u"initiator"_s, s->initiator }, { u"hold"_s, localHold(s->id) },
                { u"probe"_s, s->probe }, { u"testOnly"_s, s->explicitTest },
                { u"speedVersion"_s, 1 }, { u"pathDial"_s, s->preferredDial },
                { u"listenPort"_s, advertisedPort ? advertisedPort : q->port() } });
    }

    // 占用情况改变后将当前结果通知邻居，双方都释放占用后才有机会空闲断开。
    void updateLease(const QString &id) {
        if (auto *s = chosen.value(id)) {
            s->lastTraffic = elapsed.elapsed();
            write(s, wire::FrameClass::Lease, { { u"hold"_s, localHold(id) } });
        }
    }

    void drained() {
        // 先取走当前等待者。若 writable 的槽立即重试仍然遇到限额，它能重新登记到下一批。
        const auto waiting = std::exchange(backpressure, { });
        for (const auto &id : waiting)
            if (chosen.contains(id))
                emit q->writable(id);
    }

    void setup(PeerSocket *s) {
        s->created = s->lastTraffic = s->lastHeard = s->lastPing = elapsed.elapsed();
        sessions.insert(s);
        auto config = QSslConfiguration::defaultConfiguration();
        // 直连固定使用 TLS 1.3。双方各出示自己的证书，用留在本机的私钥完成握手签名。
        config.setProtocol(QSsl::TlsV1_3);
        // 首次按地址配对与显式检测各自协商用途。普通连接和旧版邀请继续使用原有握手。
        if (!s->outbound)
            config.setAllowedNextProtocols({addressPairAlpn, channelTestAlpn, bandwidthAlpn});
        else if (s->bandwidthOnly)
            config.setAllowedNextProtocols({bandwidthAlpn});
        else if (s->addressStep != PeerSocket::Ordinary)
            config.setAllowedNextProtocols({addressPairAlpn});
        else if (s->explicitTest)
            config.setAllowedNextProtocols({channelTestAlpn});
        config.setLocalCertificate(self.certificate());
        config.setPrivateKey(self.privateKey());
        config.setPeerVerifyMode(QSslSocket::VerifyPeer);
        config.setPeerVerifyDepth(2);
        // 信任来自预先交换的设备公钥。清空通用 CA 列表，并关闭会话票据和持久化会话。
        config.setCaCertificates({ });
        config.setSslOption(QSsl::SslOptionDisableSessionTickets, true);
        config.setSslOption(QSsl::SslOptionDisableSessionPersistence, true);
        s->setSslConfiguration(config);
        s->setReadBufferSize(linkBufferBytes);
        QObject::connect(s, &QSslSocket::sslErrors, q, [this, s](const QList<QSslError> &errors) {
            if (s->retired)
                return;
            // Qt 报证书错误时先核对身份。只有这个设备能进入普通或配对流程，才继续检查具体错误类别。
            if (authenticate(s, true).isEmpty()) {
                retire(s, u"身份核验失败，请核对两端配对指纹、通道和封禁状态"_s);
                return;
            }
            // 自签证书常见的链错误和主机名不符在此单列。过期等其余错误都会关闭连接。
            for (const auto &e : errors) {
                if (e.error() != QSslError::SelfSignedCertificate && e.error() != QSslError::HostNameMismatch
                    && e.error() != QSslError::CertificateUntrusted
                    && e.error() != QSslError::UnableToGetLocalIssuerCertificate
                    && e.error() != QSslError::UnableToVerifyFirstCertificate) {
                    retire(s, e.errorString());
                    return;
                }
            }
            // 固定公钥取代 CA 链和 DNS 名称校验；证书有效期与密钥签名已通过核验。
            s->ignoreSslErrors(errors);
        });
        QObject::connect(s, &QSslSocket::encrypted, q, [this, s] {
            if (s->retired)
                return;
            // 控制帧通常很小。握手后关闭 Nagle 合并，让短帧也能及时发出。
            s->setSocketOption(QAbstractSocket::LowDelayOption, 1);
            const auto protocol = s->sslConfiguration().nextNegotiatedProtocol();
            if (s->bandwidthOnly && protocol != bandwidthAlpn) {
                retire(s, u"对方版本不支持带宽测速"_s);
                return;
            }
            s->bandwidthOnly = protocol == bandwidthAlpn;
            // encrypted 也会在没有 sslErrors 的握手上触发，这里统一核对最终证书和实际协商版本。
            s->id = authenticate(s);
            if (s->id.isEmpty() || s->sessionProtocol() != QSsl::TlsV1_3) {
                retire(s, u"未通过 TLS 1.3 双向身份核验"_s);
                return;
            }
            // 携带邀请指纹的连接只提交配对请求。普通出拨发 HELLO，接入方等待对方的第一帧。
            if (s->addressStep != PeerSocket::Ordinary) {
                if (s->sslConfiguration().nextNegotiatedProtocol() != addressPairAlpn) {
                    retire(s, u"地址配对不可用，请使用身份卡"_s);
                    return;
                }
                const auto attempt = addressPairs.value(s->addressKey);
                if (!attempt) { retire(s); return; }
                QCborMap frame { { u"tx"_s, s->addressKey }, { u"scope"_s, scope } };
                if (s->addressStep == PeerSocket::Offer) {
                    attempt->id = s->id;
                    attempt->pin = Identity::fingerprintOf(s->peerCertificate().toDer());
                    frame.insert(u"action"_s, u"offer"_s);
                    frame.insert(u"card"_s, q->card(localName, s->localAddress().toString()));
                    s->approvalDeadline = attempt->expires;
                    pairingStatus(u"已连接，等待对方批准配对"_s);
                } else {
                    frame.insert(u"action"_s, s->addressStep == PeerSocket::Callback ? u"callback"_s : u"resume"_s);
                }
                write(s, wire::FrameClass::Pair, frame);
            } else if (!s->pairPin.isEmpty()) {
                const auto local = q->card(s->pairName, q->port() ? s->localAddress().toString() : QString());
                write(s, wire::FrameClass::Pair,
                    { { u"action"_s, u"request"_s }, { u"card"_s, local }, { u"token"_s, s->inviteToken } });
                s->approvalDeadline = elapsed.elapsed() + 300000;
            } else if (s->explicitTest && chosen.contains(s->id)
                && s->sslConfiguration().nextNegotiatedProtocol() != channelTestAlpn) {
                // 旧版会让检测用的 HELLO 与活动传输竞争主连接。单独记录此端点的 TLS 握手结果。
                observation(s->id, true, true, s->endpoint, u"TLS 1.3（旧版未核验网络范围）"_s);
                retire(s);
            } else if (s->outbound)
                hello(s);
        });
        QObject::connect(s, &QIODevice::readyRead, q, [this, s] { read(s); });
        QObject::connect(s, &QSslSocket::encryptedBytesWritten, q, [this](qint64) { drained(); });
        QObject::connect(s, &QAbstractSocket::errorOccurred, q, [this, s](QAbstractSocket::SocketError code) {
            if (code == QAbstractSocket::ProxyAuthenticationRequiredError || code == QAbstractSocket::ProxyConnectionRefusedError
                || code == QAbstractSocket::ProxyConnectionClosedError || code == QAbstractSocket::ProxyConnectionTimeoutError
                || code == QAbstractSocket::ProxyNotFoundError || code == QAbstractSocket::ProxyProtocolError) {
                retire(s, u"系统代理连接失败，请检查代理地址、认证和目标端口"_s);
                return;
            }
            const auto reason = s->bandwidthOnly && code == QAbstractSocket::SslHandshakeFailedError
                ? u"测速 TLS 协商失败，请核对对端版本和设备身份："_s + s->errorString() : s->errorString();
            retire(s, reason);
        });
        QObject::connect(s, &QAbstractSocket::disconnected, q, [this, s] { retire(s); });
    }

    void greet(PeerSocket *s, const QCborMap &m) {
        const auto record = peer(s->id);
        // 把 HELLO 自报的编号与 TLS 已验证的编号比对，再检查范围、版本和本地直连授权。
        if (m.value(u"v"_s).toInteger() != 1 || m.value(u"scope"_s).toString() != scope
            || m.value(u"id"_s).toString() != s->id || !(s->bandwidthOnly ? mayMeasure(s->id) : canUse(s->id)) || !s->pairCard.isEmpty()
            || !s->requestId.isEmpty() || s->addressStep != PeerSocket::Ordinary
            || s->sslConfiguration().nextNegotiatedProtocol() == addressPairAlpn
            || peer(s->id).value(u"fingerprint"_s).toString()
                != Identity::fingerprintOf(s->peerCertificate().toDer())) {
            retire(s, u"HELLO 中的身份、范围或协议版本不匹配"_s);
            return;
        }
        // nonce 由发起者生成，接收者原样应答。回包中的 initiator 和 nonce 必须属于眼前这条连接。
        const auto nonce = m.value(u"nonce"_s).toString();
        const auto initiator = m.value(u"initiator"_s).toString();
        const auto rule = peer(s->id).value(u"policy"_s).toMap();
        // 常规入拨受 acceptDial 控制。明确发起的方向测试可单独通过，便于记录实际可达性。
        if (QUuid::fromString(nonce).isNull() || initiator != (s->outbound ? selfId : s->id)
            || (s->outbound && nonce != s->nonce)
            || (!s->bandwidthOnly && !s->outbound && !m.value(u"probe"_s).toBool()
                && !rule.value(u"acceptDial"_s, true).toBool())) {
            retire(s, u"对端拨号方向或会话编号不符"_s);
            return;
        }
        s->initiator = initiator;
        s->nonce = nonce;
        s->bandwidthCapable = m.value(u"speedVersion"_s).toInteger() == 1;
        if (!s->bandwidthCapable)
            s->preferredDial = false; // 旧端沿用 UUID/nonce 仲裁顺序。
        if (s->bandwidthOnly) {
            if (!s->bandwidthCapable) {
                retire(s, u"对方未协商带宽测速"_s);
                return;
            }
            s->greeted = true;
            if (!s->outbound)
                hello(s);
            else
                startSample(s);
            return;
        }
        if (!s->outbound) {
            const auto path = ChannelPaths::selected(record);
            s->pathId = path.value("channelId").toString();
            s->preferredDial = m.value(u"pathDial"_s).toBool();
            // 有多条候选时，不让另一网卡的反拨抢占手动选择的路径。只接入的被动通道没有远端拨号端点。
            if (!m.value(u"testOnly"_s).toBool() && !matchesIncoming(s, path, record,
                    m.value(u"listenPort"_s).toInteger())) {
                retire(s, u"入站连接与选中通道的端点不匹配"_s);
                return;
            }
        }
        s->greeted = true;
        // 只使用本条 TLS 连接完成身份和方向校验后的样本。旧端会忽略新增字段。
        const auto clockId = m.value(u"clockId"_s).toString();
        const auto sample = m.value(u"clockMs"_s).toInteger(-1);
        if (!QUuid(clockId).isNull() && sample >= 0 && sample < (1LL << 52)) {
            s->peerClockId = clockId;
            s->peerClockOffset = sample - elapsed.elapsed();
        }
        // 把对端随 HELLO 声明的占用状态保存下来，后续 LEASE 可以更新它。
        s->remoteHold = m.value(u"hold"_s).toBool();
        if (!s->outbound) {
            s->probe = m.value(u"probe"_s).toBool();
            s->explicitTest = s->probe && m.value(u"testOnly"_s).toBool();
            hello(s);
        }
        // 先记录这个方向握手成功，再仲裁。即使两端最终只留一条连接，每次实际成功的拨号方向仍可单独查询。
        observation(
            s->id, s->outbound, true, s->outbound ? s->endpoint : s->peerAddress().toString(), u"TLS 1.3"_s);
        if (s->retired)
            return;
        if (s->explicitTest) {
            // 已有业务信道时，独立检测只记录方向结果，不参与主信道仲裁。
            s->disconnectFromHost();
            return;
        }
        // 两端使用发起者 UUID 和该发起者的随机会话编号仲裁，会选出同一条连接。
        if (auto *other = chosen.value(s->id)) {
            // 已有连接的二元组较小时沿用它。两条连接到达双方的先后顺序无需一致。
            if (std::make_tuple(!other->preferredDial, other->initiator, other->nonce)
                <= std::make_tuple(!s->preferredDial, s->initiator, s->nonce)) {
                // 先发回冗余连接的 HELLO 使对端也能保留两个方向的成功证据。
                s->disconnectFromHost();
                return;
            }
            // 新连接排序更靠前，先撤销旧主连接，再登记新的 chosen 项。
            retire(other);
        }
        chosen[s->id] = s;
        failures.remove(s->id);
        emit q->ready(s->id);
        emit q->changed();
        // 首次收到该邻居入拨后，排到下一次事件循环实拨其已配置地址，独立验证出站方向。
        if (!s->outbound && !reverseTried.contains(s->id)) {
            reverseTried.insert(s->id);
            QTimer::singleShot(0, q, [this, id = s->id] { dial(id, true, true); });
        }
    }

    // 首拨使用用户给定的 B 地址。反拨和重连只向事务中已经选定的单个地址发起一条 TLS 连接。
    bool openPairSocket(const AddressPair &attempt, PeerSocket::AddressStep step) {
        if (sessions.size() >= 96 || !attempt.port)
            return false;
        auto *s = new PeerSocket(q);
        s->outbound = true;
        s->wanted = attempt.id;
        s->addressStep = step;
        s->addressKey = attempt.key;
        s->endpoint = u"%1:%2"_s.arg(attempt.host).arg(attempt.port);
        setup(s);
        s->connectToHostEncrypted(attempt.host, attempt.port);
        return true;
    }

    bool matchesCard(PeerSocket *s, const QString &card) const {
        QString error;
        const auto data = Transport::inspectCard(card, &error);
        return data.value(u"id"_s) == s->id && data.value(u"scope"_s) == scope
            && data.value(u"fingerprint"_s).toString() == Identity::fingerprintOf(s->peerCertificate().toDer());
    }

    // 固定公钥后，保存双方分别实测的方向。没有验证的公告地址不进入常连重试队列。
    bool commitAddressPair(AddressPair &attempt, const QString &card, QString *error) {
        auto info = QJsonDocument::fromJson(card.toUtf8()).object();
        const bool verifiedEndpoint = attempt.initiator || attempt.reverseOk;
        info[u"host"_s] = verifiedEndpoint ? attempt.host : QString();
        info[u"port"_s] = verifiedEndpoint ? int(attempt.port) : 0;
        if (!q->importCard(QString::fromUtf8(QJsonDocument(info).toJson(QJsonDocument::Compact)), true, error))
            return false;
        reverseTried.insert(attempt.id);
        const QString target = attempt.port ? u"%1:%2"_s.arg(attempt.host).arg(attempt.port) : attempt.observedHost;
        const auto detail = attempt.reverseOk ? u"TLS 1.3"_s : u"反向连接未验证，使用发起方连接"_s;
        observation(attempt.id, attempt.initiator, true,
            attempt.initiator ? target : attempt.observedHost, u"TLS 1.3"_s);
        observation(attempt.id, !attempt.initiator, attempt.reverseOk,
            attempt.initiator ? attempt.observedHost : target, detail);
        attempt.committed = true;
        pairingStatus(attempt.reverseOk ? u"配对完成，两个方向均可连接"_s
                                       : u"配对完成，通过发起方连接"_s);
        return true;
    }

    void finishAddress(PeerSocket *s, AddressPair &attempt) {
        QString error;
        if (!attempt.committed && !commitAddressPair(attempt, attempt.remoteCard, &error)) {
            retire(s, error);
            return;
        }
        // 接收方在短期内保留批准结果。同一身份重连时可重发确认，避免恰好掉线留下单向信任。
        write(s, wire::FrameClass::Pair, { { u"action"_s, u"complete"_s }, { u"tx"_s, attempt.key },
            { u"scope"_s, scope }, { u"reverse"_s, attempt.reverseOk },
            { u"card"_s, q->card(localName, s->localAddress().toString()) } });
        s->pairFinished = true;
        s->disconnectFromHost();
    }

    bool answerAddress(PeerSocket *s, bool allow, QString *error) {
        const auto attempt = addressPairs.value(s->addressKey);
        if (!attempt || attempt->expires <= elapsed.elapsed() || s->pairFinished)
            return fail(error, u"配对请求已过期"_s);
        if (allow && (pairMode == u"manual" || !mayPair(s->id)))
            return fail(error, u"当前配对策略或白名单不允许此设备"_s);
        approvals.remove(s->requestId);
        s->pairFinished = true;
        attempt->approved = allow;
        write(s, wire::FrameClass::Pair, { { u"action"_s, allow ? u"wait"_s : u"denied"_s },
            { u"tx"_s, attempt->key }, { u"scope"_s, scope } });
        s->disconnectFromHost();
        if (!allow) {
            addressPairs.remove(attempt->key);
        } else {
            attempt->expires = elapsed.elapsed() + 30000;
            // 等待通告离开初始连接后再开始一次反向握手。没有可核对的回拨地址时只等 A 重连。
            if (attempt->port)
                QTimer::singleShot(150, q, [this, key = attempt->key] {
                    const auto txn = addressPairs.value(key);
                    if (txn && txn->approved && !txn->committed && mayPair(txn->id))
                        openPairSocket(*txn, PeerSocket::Callback);
                });
        }
        emit q->changed();
        return true;
    }

    void addressFrame(PeerSocket *s, const QCborMap &m) {
        const auto action = m.value(u"action"_s).toString();
        const auto key = m.value(u"tx"_s).toString();
        if (s->sslConfiguration().nextNegotiatedProtocol() != addressPairAlpn
            || QUuid(key).isNull() || key.size() != 36 || m.value(u"scope"_s).toString() != scope
            || s->pairFinished || !s->pairPin.isEmpty() || (s->addressStep == PeerSocket::Ordinary && !s->requestId.isEmpty())
            || (!s->addressKey.isEmpty() && s->addressKey != key)) {
            retire(s, u"配对会话或网络范围不匹配"_s);
            return;
        }
        const auto pin = Identity::fingerprintOf(s->peerCertificate().toDer());
        auto attempt = addressPairs.value(key);
        if (!s->outbound && action == u"offer" && s->addressStep == PeerSocket::Ordinary && !attempt) {
            const auto card = m.value(u"card"_s).toString();
            if (pairMode == u"manual") {
                write(s, wire::FrameClass::Pair, { { u"action"_s, u"manual"_s }, { u"tx"_s, key }, { u"scope"_s, scope } });
                s->pairFinished = true;
                s->disconnectFromHost();
                return;
            }
            if (approvals.size() >= 8 || addressPairs.size() >= 16 || !matchesCard(s, card)) {
                retire(s, u"地址配对不可用，请使用身份卡"_s);
                return;
            }
            // 同一台设备只留一个待审批编号。重复点击不会弹出一串相同的请求。
            for (const auto &entry : std::as_const(addressPairs))
                if (!entry->initiator && !entry->committed && entry->id == s->id) {
                    retire(s, u"此设备已有配对请求"_s);
                    return;
                }
            const auto data = QJsonDocument::fromJson(card.toUtf8()).object();
            attempt = std::make_shared<AddressPair>();
            attempt->key = key;
            attempt->id = s->id;
            attempt->pin = pin;
            attempt->remoteCard = card;
            attempt->observedHost = s->peerAddress().toString();
            attempt->expires = elapsed.elapsed() + 300000;
            const QHostAddress claimed(data.value(u"host"_s).toString());
            const int callbackPort = data.value(u"port"_s).toInt();
            if (usableIp(claimed) && claimed.isEqual(s->peerAddress()) && callbackPort > 0 && callbackPort <= 65535) {
                attempt->host = s->peerAddress().toString();
                attempt->port = quint16(callbackPort);
            }
            addressPairs.insert(key, attempt);
            s->addressKey = key;
            s->addressStep = PeerSocket::Offer;
            s->requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
            s->pairCard = card;
            s->approvalDeadline = attempt->expires;
            approvals.insert(s->requestId, s);
            if (pairMode == u"auto" && onList(s->id) && !q->isForgotten(s->id)) {
                QString error;
                if (!answerAddress(s, true, &error))
                    retire(s, error);
            } else
                emit q->changed();
            return;
        }
        // 后续连接均需出示首次 TLS 会话的同一对端公钥。知道随机编号不会替代证书认证。
        if (!attempt || attempt->id != s->id || attempt->pin != pin || !onList(s->id)
            || attempt->expires <= elapsed.elapsed()) {
            retire(s, u"配对状态已失效或对端身份不匹配"_s);
            return;
        }
        if (s->outbound && attempt->initiator && s->addressStep == PeerSocket::Offer && !attempt->approved) {
            if (action == u"denied" || action == u"manual") {
                s->pairFinished = true;
                addressPairs.remove(key);
                pairingStatus(action == u"manual" ? u"地址配对不可用，请使用身份卡"_s : u"对方拒绝配对"_s);
                s->disconnectFromHost();
                return;
            }
            if (action == u"wait") {
                attempt->approved = true;
                attempt->observedHost = s->peerAddress().toString();
                attempt->expires = elapsed.elapsed() + 24000;
                attempt->resumeAt = elapsed.elapsed() + reverseWindowMs;
                s->pairFinished = true;
                pairingStatus(u"对方已批准，正在检测反向连接"_s);
                s->disconnectFromHost();
                return;
            }
        }
        if (!attempt->approved) { retire(s); return; }
        if (!s->outbound && s->addressStep == PeerSocket::Ordinary) {
            s->addressKey = key;
            if (attempt->initiator && action == u"callback") {
                s->addressStep = PeerSocket::Callback;
                attempt->callbackSeen = true;
                write(s, wire::FrameClass::Pair, { { u"action"_s, u"callback-ok"_s },
                    { u"tx"_s, key }, { u"scope"_s, scope } });
                return;
            }
            if (!attempt->initiator && action == u"resume") {
                s->addressStep = PeerSocket::Resume;
                finishAddress(s, *attempt);
                return;
            }
        }
        if (s->outbound && !attempt->initiator && s->addressStep == PeerSocket::Callback
            && action == u"callback-ok" && !attempt->committed) {
            attempt->reverseOk = true;
            finishAddress(s, *attempt);
            return;
        }
        if (attempt->initiator && action == u"complete"
            && (s->addressStep == PeerSocket::Callback || s->addressStep == PeerSocket::Resume)) {
            const auto card = m.value(u"card"_s).toString();
            QString error;
            if (!matchesCard(s, card)) { retire(s, u"配对身份卡与 TLS 指纹不符"_s); return; }
            attempt->reverseOk = attempt->callbackSeen && m.value(u"reverse"_s).toBool();
            if (!commitAddressPair(*attempt, card, &error)) { retire(s, error); return; }
            addressPairs.remove(key);
            s->pairFinished = true;
            s->disconnectFromHost();
            return;
        }
        retire(s, u"配对步骤与当前会话不符"_s);
    }

    void pair(PeerSocket *s, const QCborMap &m) {
        if (s->sslConfiguration().nextNegotiatedProtocol() == addressPairAlpn
            || m.contains(u"tx"_s) || s->addressStep != PeerSocket::Ordinary) {
            addressFrame(s, m);
            return;
        }
        const auto action = m.value(u"action"_s).toString();
        // 申请方只接受一次答复。只有已验证过邀请指纹的那条连接有权使本地配对生效。
        if (s->outbound) {
            if (s->pairPin.isEmpty() || s->pairFinished || (action != u"accept" && action != u"reject")) {
                retire(s, u"配对答复与请求不匹配"_s);
                return;
            }
            if (action == u"accept") {
                QString error;
                // 把原邀请中的身份卡保存为直接邻居。保存失败则终止本次配对并报告错误。
                if (!q->importCard(s->pairCard, true, &error)) {
                    retire(s, error);
                    return;
                }
            }
            s->pairFinished = true;
            emit q->diagnostic(s->id, action == u"accept" ? u"对方已批准配对"_s : u"对方拒绝配对"_s);
            s->disconnectFromHost();
            return;
        }
        // 邀请方检查凭据、截止时间和待审批数量。同一条连接上只保留一个待审批请求。
        const auto token = m.value(u"token"_s).toString();
        if (action != u"request" || pairMode == u"manual" || s->pairFinished || !s->requestId.isEmpty() || token.isEmpty()
            || inviteToken != token || inviteDeadline <= elapsed.elapsed() || approvals.size() >= 8) {
            retire(s, u"配对邀请已失效或已有待处理请求"_s);
            return;
        }
        const auto card = m.value(u"card"_s).toString();
        QString error;
        const auto data = Transport::inspectCard(card, &error);
        // 卡内 UUID、公钥必须和本次 TLS 对端一致。转交他人的真实身份卡也不能通过这一步。
        if (data.value(u"id"_s) != s->id || data.value(u"scope"_s) != scope
            || data.value(u"fingerprint"_s).toString()
                != Identity::fingerprintOf(s->peerCertificate().toDer())
            || peer(s->id).value(u"blocked"_s).toBool()) {
            retire(s, u"配对申请与 TLS 身份或网络范围不符"_s);
            return;
        }
        // 给用户显示的指纹来自本次 TLS 对端证书。审批通过前，不创建邻边、不接收内容。
        s->inviteToken = token;
        s->pairCard = card;
        // 审批界面使用新生成的 requestId 找回这条等待中的 socket，截止时间沿用生成邀请时的值。
        s->requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        s->approvalDeadline = inviteDeadline;
        approvals.insert(s->requestId, s);
        if (pairMode == u"auto" && onList(s->id) && !q->isForgotten(s->id)) {
            if (!q->answerPair(s->requestId, true, &error))
                retire(s, error);
        } else
            emit q->changed();
    }

    void read(PeerSocket *s) {
        if (s->retired || !s->isEncrypted())
            return;
        // 交替读取和消费，突发到达的多个合法数据帧不会被误判为单帧超长。
        while (!s->retired && s->bytesAvailable() > 0) {
            s->buffer += s->read(65536);
            for (;;) {
                wire::Frame f;
                // next() 每次只取一个完整帧，尾部半帧留在 buffer，等下次 readyRead 补齐。
                const auto result = wire::next(s->buffer, &f);
                if (result == wire::Decode::NeedBytes)
                    break;
                if (result == wire::Decode::Invalid) {
                    retire(s, u"无效的帧头、CBOR 长度或嵌套结构"_s);
                    return;
                }
                // 帧结构完整就刷新存活时间。交给业务层之前还要检查握手状态和当前主连接。
                s->lastHeard = elapsed.elapsed();
                if (!s->greeted && !s->bandwidthOnly && f.type == wire::FrameClass::Pair) {
                    pair(s, f.map);
                } else if (!s->greeted && f.type == wire::FrameClass::Hello) {
                    greet(s, f.map);
                } else if (s->greeted && f.type == wire::FrameClass::Bandwidth && s->bandwidthCapable
                    && (s->bandwidthOnly || chosen.value(s->id) == s) && mayMeasure(s->id)) {
                    bandwidthFrame(s, f.map);
                } else if (!s->greeted || s->bandwidthOnly || chosen.value(s->id) != s || f.type == wire::FrameClass::Hello) {
                    retire(s, u"帧到达未获准的会话"_s);
                } else if (f.type == wire::FrameClass::Heartbeat) {
                    // 收到 ping 才回 pong。心跳不更新业务空闲计时，两端仍可按策略释放通道。
                    if (!f.map.value(u"pong"_s).toBool()) {
                        write(s, f.type, { { u"pong"_s, true }, { u"clockMs"_s, elapsed.elapsed() },
                            { u"echo"_s, f.map.value(u"pingMs"_s).toInteger(-1) } });
                    } else if (!s->peerClockId.isEmpty()) {
                        const auto sample = f.map.value(u"clockMs"_s).toInteger(-1);
                        const auto rtt = s->lastHeard - s->lastPing;
                        if (f.map.value(u"echo"_s).toInteger(-1) == s->lastPing && rtt >= 0 && rtt <= 5000
                            && sample >= 0 && sample < (1LL << 52))
                            s->peerClockOffset = sample - s->lastHeard + rtt / 2;
                    }
                } else if (f.type == wire::FrameClass::Lease) {
                    // hold 表示对端还有占用。收到对端的 idle 通知时，本机也必须没有占用才记为空闲关闭。
                    s->remoteHold = f.map.value(u"hold"_s).toBool();
                    s->closingIdle = f.map.value(u"idle"_s).toBool() && !localHold(s->id);
                    s->lastTraffic = s->lastHeard;
                } else if (f.stream == (s->outbound ? 2u : 1u)) {
                    s->lastTraffic = s->lastHeard;
                    // 上层拿到已解码的 CBOR 和实际发送邻居的 UUID，用它处理拓扑消息或转交业务数据。
                    emit q->received(s->id, f.map);
                } else {
                    retire(s, u"帧的业务流方向无效"_s);
                }
                if (s->retired)
                    return;
            }
        }
    }

    bool matchesIncoming(PeerSocket *s, const QVariantMap &path, const QVariantMap &record, qint64 peerListener) const {
        const auto remote = QHostAddress(path.value("remoteHost").toString());
        const auto local = QHostAddress(path.value("localHost").toString());
        const auto sourcePort = path.value("localPort").toUInt();
        if (!sourcePort && local.isNull() && record.value("paths").toList().size() <= 1
            && !record.value("pinSelection").toBool())
            return true;
        if (!local.isNull() && local != QHostAddress::AnyIPv4 && local != QHostAddress::AnyIPv6
            && !local.isEqual(s->localAddress()))
            return false;
        // 仅连入使用全局监听端口。本机拨号源端口和上次的远端地址均不限制来访者。
        if (ChannelPaths::incomingOnly(path))
            return true;
        if (sourcePort && sourcePort != s->localPort())
            return false;
        if (!remote.isNull() && !remote.isEqual(s->peerAddress()))
            return false;
        const auto destination = path.value("remotePort").toInt();
        return !destination || destination == peerListener || destination == s->peerPort();
    }

    bool openPath(const QString &id, const QVariantMap &path, bool probe, bool explicitTest, bool speed) {
        auto *s = new PeerSocket(q);
        s->wanted = id;
        s->pathId = path.value("channelId").toString();
        s->outbound = true;
        s->useSystemProxy = path.value("useSystemProxy").toBool();
        s->probe = probe;
        s->explicitTest = explicitTest;
        s->bandwidthOnly = speed;
        s->preferredDial = peer(id).value("pinSelection").toBool();
        s->initiator = selfId;
        s->nonce = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto host = path.value("remoteHost").toString();
        const auto port = quint16(path.value("remotePort").toUInt());
        s->endpoint = u"%1:%2"_s.arg(host).arg(port);
        if (speed)
            measurementSocket = s;
        setup(s);
        if (!s->useSystemProxy)
            return connectPath(s, path, QNetworkProxy::NoProxy);

        // 系统自动配置可能阻塞。查询只持有目标和解析器的副本；关闭通道后丢弃迟到的结果。
        using Lookup = QFutureWatcher<QList<QNetworkProxy>>;
        auto *watch = new Lookup(s);
        QObject::connect(watch, &Lookup::finished, s, [this, s, path, watch] {
            watch->deleteLater();
            if (s->retired)
                return;
            // 专用测速可以与主连接同时存在。等待期间通道可能已经删除、改址或关闭代理。
            const auto record = peer(s->wanted);
            const auto paths = record.value("paths").toList();
            const auto i = ChannelPaths::index(paths, s->pathId);
            if (i < 0 || !sameEndpoint(path, paths.at(i).toMap())
                || (s->bandwidthOnly ? !mayMeasure(s->wanted) : !canUse(s->wanted))) {
                retire(s);
                return;
            }
            // 只采用系统首选结果。无法处理或连接失败时不尝试列表末尾的直连。
            const auto proxy = watch->result().value(0);
            if (proxy.type() == QNetworkProxy::NoProxy || proxy.type() == QNetworkProxy::HttpProxy
                || proxy.type() == QNetworkProxy::Socks5Proxy)
                connectPath(s, path, proxy);
            else
                retire(s, u"系统未返回可用的 TCP 代理"_s);
        });
        watch->setFuture(QtConcurrent::run(proxyLookup, QNetworkProxyQuery(host, port)));
        return true;
    }

    bool connectPath(PeerSocket *s, const QVariantMap &path, const QNetworkProxy &proxy) {
        const auto host = path.value("remoteHost").toString();
        const auto port = quint16(path.value("remotePort").toUInt());
        auto address = QHostAddress(path.value("localHost").toString());
        const auto localPort = quint16(path.value("localPort").toUInt());
        const bool bind = !address.isNull() || localPort;
        if (proxy.type() != QNetworkProxy::NoProxy) {
            if (proxy.hostName().isEmpty() || !proxy.port()) {
                retire(s, u"系统未返回可用的 TCP 代理"_s);
                return false;
            }
            if (bind) {
                retire(s, u"系统代理不支持指定本机 IP 或源端口，请关闭此通道的系统代理或改用自动绑定"_s);
                return false;
            }
            s->setProxy(proxy);
        } else if (bind) {
            if (address.isNull())
                address = QHostAddress(host).protocol() == QAbstractSocket::IPv6Protocol ? QHostAddress::AnyIPv6 : QHostAddress::AnyIPv4;
            if (!s->bind(address, localPort)) {
                retire(s, u"无法绑定通道本机地址或源端口："_s + s->errorString());
                return false;
            }
        }
        s->connectToHostEncrypted(host, port);
        return true;
    }

    void startSample(PeerSocket *s) {
        s->sendSample = QUuid::createUuid().toString(QUuid::WithoutBraces);
        s->sampleSent = s->sampleAcked = 0;
        s->sampleStartNs = elapsed.nsecsElapsed();
        pumpSample(s);
    }
    void pumpSample(PeerSocket *s) {
        // 以收到对端应用确认的有效字节计时。加密套接字写队列只保持四块未确认数据。
        // 低速线路满一秒后只等在途块，局域网最多发送 4 MiB，均不写收件文件。
        const auto ns = elapsed.nsecsElapsed() - s->sampleStartNs;
        const bool done = s->sampleSent == sampleBytes || (s->sampleAcked && ns >= 1000000000);
        if (done && s->sampleAcked == s->sampleSent) {
            write(s, wire::FrameClass::Bandwidth, {{u"op"_s, u"end"_s}, {u"id"_s, s->sendSample}});
            const auto rate = qMax<qint64>(1, s->sampleAcked * 1000000000LL / qMax<qint64>(1, ns));
            finishMeasurement(rate, {});
            return;
        }
        static const QByteArray data(sampleChunk, '\x5a');
        // 第一块仅 4 KiB；再按实测速率调整块长，慢速公网链路不必等首个半兆字节窗口发完。
        const auto estimated = s->sampleAcked * 100000000LL / qMax<qint64>(1, ns);
        const int chunk = int(qBound(qint64(initialChunk), estimated / initialChunk * initialChunk, qint64(sampleChunk)));
        const int window = s->sampleAcked ? 4 : 1;
        while (!done && s->sampleSent < sampleBytes && s->sampleEnds.size() < window) {
            const int n = qMin<qint64>(chunk, sampleBytes - s->sampleSent);
            if (!write(s, wire::FrameClass::Bandwidth, {{u"op"_s, u"data"_s}, {u"id"_s, s->sendSample},
                    {u"at"_s, s->sampleSent}, {u"block"_s, QByteArray::fromRawData(data.constData(), n)}})) {
                retire(s, u"测速窗口写入失败"_s);
                return;
            }
            s->sampleSent += n;
            s->sampleEnds.append(s->sampleSent);
        }
    }
    void bandwidthFrame(PeerSocket *s, const QCborMap &frame) {
        // 按需连接上实际交换的测速帧也属于活动，避免在采样期间被空闲计时器关闭。
        s->lastTraffic = s->lastHeard;
        const auto op = frame.value(u"op"_s).toString(), token = frame.value(u"id"_s).toString();
        const auto at = frame.value(u"at"_s).toInteger(-1);
        if (op == u"ack" && s == measurementSocket && !s->sendSample.isEmpty() && token == s->sendSample
            && !s->sampleEnds.isEmpty() && at == s->sampleEnds.first()) {
            s->sampleEnds.removeFirst();
            s->sampleAcked = at;
            pumpSample(s);
            return;
        }
        if (op == u"end" && token == s->receiveSample && !token.isEmpty()) {
            s->receiveSample.clear();
            s->sampleReceived = 0;
            if (s->bandwidthOnly)
                s->disconnectFromHost(); // 由接收端主动关闭，发起端固定源端口可用于随后的正式连接。
            return;
        }
        const auto block = frame.value(u"block"_s);
        const auto bytes = block.toByteArray().size();
        if (op == u"data" && !(s->bandwidthOnly && s->outbound) && !QUuid(token).isNull()
            && (s->receiveSample.isEmpty() || s->receiveSample == token) && at == s->sampleReceived
            && block.isByteArray() && bytes >= initialChunk && bytes <= sampleChunk && bytes % initialChunk == 0
            && at <= sampleBytes - bytes) {
            s->receiveSample = token;
            s->sampleReceived += bytes;
            write(s, wire::FrameClass::Bandwidth, {{u"op"_s, u"ack"_s}, {u"id"_s, token}, {u"at"_s, s->sampleReceived}});
            return;
        }
        retire(s, u"无效测速窗口或确认"_s);
    }
    void finishMeasurement(qint64 rate, const QString &reason) {
        auto *s = measurementSocket;
        measurementSocket = nullptr;
        // 结果先落盘，当前行仍报告测速中，直到下一项开始或整个批次完成选路。
        const auto job = measuring;
        if (s) {
            s->sendSample.clear();
        }
        auto p = peer(job.peer);
        auto paths = p.value("paths").toList();
        const int i = ChannelPaths::index(paths, job.path);
        if (i >= 0 && sameEndpoint(paths[i].toMap(), measuredConfig)) {
            auto row = paths[i].toMap();
            row["speedStatus"] = rate ? "success" : "failed";
            row["speedBps"] = rate;
            row["speedError"] = reason;
            row["measuredAt"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
            paths[i] = row;
            p["paths"] = paths;
            QString error;
            if (!savePeer(job.peer, p, &error)) {
                chooseAfterTests.remove(job.peer);
                emit q->diagnostic(job.peer, error);
            }
        }
        QTimer::singleShot(0, q, [this]{ nextMeasurement(); });
    }
    void nextMeasurement() {
        if (speedJobs.isEmpty()) {
            const auto completed = std::exchange(chooseAfterTests, {});
            for (auto it = completed.cbegin(); it != completed.cend(); ++it) {
                const auto &id = it.key();
                auto p = peer(id);
                // 跳过本轮没测的通道和已经断开的仅连入通道，不抹掉它们的历史成绩。
                auto paths = p.value("paths").toList();
                paths.removeIf([&](const QVariant &v) {
                    const auto row = v.toMap();
                    return !it.value().contains(row.value("channelId").toString()) || !hasMeasurementPath(id, row);
                });
                p["paths"] = paths;
                const auto best = ChannelPaths::fastest(p);
                if (!best.isEmpty() && best != p.value("selectedPath")) {
                    QString error;
                    if (!q->selectPath(id, best, &error))
                        emit q->diagnostic(id, error);
                }
            }
            measuring = {};
            speedBatchActive = false;
            emit q->changed();
            return;
        }
        measuring = speedJobs.takeFirst();
        const auto p = peer(measuring.peer);
        const auto paths = p.value("paths").toList();
        measuredConfig = paths.value(ChannelPaths::index(paths, measuring.path)).toMap();
        emit q->changed();
        if (!mayMeasure(measuring.peer) || measuredConfig.isEmpty()) {
            finishMeasurement(0, u"通道已删除或设备未获准连接"_s);
            return;
        }
        if (auto *s = chosen.value(measuring.peer); s && s->pathId == measuring.path) {
            if (s->pendingReconnect) {
                finishMeasurement(0, u"正在等待通道按新设置重连"_s);
                return;
            }
            if (!s->bandwidthCapable) {
                // 已收到该通道的 HELLO，能力缺失可以直接报告。其他候选仍各自完成 TLS 协商。
                finishMeasurement(0, u"对方版本不支持带宽测速"_s);
                return;
            }
            if (s->outbound || ChannelPaths::incomingOnly(measuredConfig)) {
                // 复用同一个实际四元组，固定源端口的活动连接不必为了测速而断开。
                measurementSocket = s;
                startSample(s);
                return;
            }
        }
        if (ChannelPaths::incomingOnly(measuredConfig)) {
            finishMeasurement(0, u"仅接受对方连入的通道需要连接后才能测速"_s);
            return;
        }
        if (sessions.size() >= 96) {
            finishMeasurement(0, u"通道无可拨号端点或会话已满"_s);
            return;
        }
        openPath(measuring.peer, measuredConfig, true, false, true);
    }
    bool dial(const QString &id, bool probe, bool testReverse = false, bool explicitTest = false) {
        const auto record = peer(id);
        const auto rule = record.value(u"policy"_s).toMap();
        const auto path = ChannelPaths::selected(record);
        // 普通拨号已有主连接便返回。反向实测可并行于已建立的入站连接，但仍受权限和会话数限制。
        if (!canUse(id) || ChannelPaths::incomingOnly(path) || (!testReverse && chosen.contains(id))
            || (!probe && !rule.value(u"dial"_s, true).toBool()) || sessions.size() >= 96)
            return false;
        for (auto *s : std::as_const(sessions))
            if (!s->bandwidthOnly && s->outbound && s->wanted == id && !(explicitTest && s->greeted))
                return false;
        return openPath(id, path, probe, explicitTest, false);
    }

    void tick() {
        const auto now = elapsed.elapsed();
        if (measurementSocket && !measurementSocket->sendSample.isEmpty()
            && elapsed.nsecsElapsed() - measurementSocket->sampleStartNs > 30'000'000'000LL)
            retire(measurementSocket, u"测速未在 30 秒内收到确认"_s);
        if (inviteDeadline && now >= inviteDeadline)
            inviteToken.clear();
        for (const auto &key : addressPairs.keys()) {
            const auto attempt = addressPairs.value(key);
            if (now >= attempt->expires) {
                addressPairs.remove(key);
                if (!attempt->committed && attempt->initiator)
                    pairingStatus(u"地址配对超时，请检查地址、端口和对方的配对设置"_s);
            } else if (attempt->initiator && attempt->resumeAt && now >= attempt->resumeAt && attempt->resumeAttempts < 2) {
                // 反拨没有完成时，由能连通的 A 重新连接 B。最多补拨两次处理偶发断线。
                ++attempt->resumeAttempts;
                attempt->resumeAt = now + handshakeMs + 500;
                pairingStatus(u"正在重连对方并交换身份卡"_s);
                openPairSocket(*attempt, PeerSocket::Resume);
            }
        }
        // 超时处理可能从 sessions 中移除连接，因此遍历指针集合的副本。
        const auto current = sessions;
        for (auto *s : current) {
            if (s->retired)
                continue;
            if (s->pendingReconnect && chosen.value(s->id) == s && !busy(s)) {
                reconnect(s->id);
                continue;
            }
            // 新邀请取代旧邀请时，旧凭据上的入站审批也随之过期。
            if (s->approvalDeadline
                && (now >= s->approvalDeadline
                    || (!s->outbound && s->addressStep == PeerSocket::Ordinary && !s->pairFinished && inviteToken != s->inviteToken)))
                retire(s, u"配对邀请已失效"_s);
            else if (!s->greeted && !s->approvalDeadline && now - s->created > handshakeMs)
                retire(s, u"端口连接或身份核验超时"_s);
            else if (s->bandwidthOnly) {
                if (now - s->created > 35000)
                    retire(s, u"测速会话已超时"_s);
            }
            // 对端超过 55 秒未发来有效帧就判为失联。即使没有业务，心跳应答也会刷新 lastHeard。
            else if (s->greeted && now - s->lastHeard > 55000)
                retire(s, u"心跳超时"_s);
            // 双方都没有占用、发送队列已清空且业务已空闲 12 秒，才能通知对端即将断开。
            else if (s->greeted && s != measurementSocket && !localHold(s->id) && !s->remoteHold && !pending(s)
                && now - s->lastTraffic > 12000) {
                s->closingIdle = true;
                write(s, wire::FrameClass::Lease, { { u"hold"_s, false }, { u"idle"_s, true } });
                s->disconnectFromHost();
            } else if (s->greeted && now - s->lastPing > 15000) {
                s->lastPing = now;
                write(s, wire::FrameClass::Heartbeat, { { u"pingMs"_s, now } });
            }
        }
        // 扫描离线邻居时先检查各自的下次拨号时间。常连与有占用的通道及时重试，轮询按约定周期执行。
        for (const auto &id : records.keys()) {
            if (chosen.contains(id) || now < nextDial.value(id))
                continue;
            const auto rule = peer(id).value(u"policy"_s).toMap();
            const auto strategy = rule.value(u"strategy"_s).toString();
            if (strategy == u"keep" || !holds.value(id).isEmpty())
                dial(id, false);
            else if (strategy == u"poll") {
                nextDial[id] = now + qint64(rule.value(u"pollSeconds"_s, 300).toInt()) * 1000;
                dial(id, false);
            }
        }
    }
};

Transport::Transport(QObject *parent, ProxyLookup lookup)
    : QObject(parent)
    , d(std::make_unique<State>(this, std::move(lookup))) { }

Transport::~Transport() {
    // QObject 基类晚于 State 析构，先断开捕获 State 的套接字回调。
    d->timer.stop();
    d->listener.close();
    for (auto *s : findChildren<QSslSocket *>(QString(), Qt::FindDirectChildrenOnly)) {
        s->disconnect(this);
    }
}

void Transport::setScope(const QString &scope) {
    if (d->directory.isEmpty())
        d->scope = scope;
}

bool Transport::open(const QString &directory, QString *error, const QString &identityDirectory) {
    // 同一个实例只打开一次，范围也在此固定。先检查随包 TLS 后端，再读取本机身份和配对记录。
    if (!d->directory.isEmpty() || d->scope.isEmpty() || d->scope.size() > 128)
        return fail(error, u"设备资料已经打开或网络范围无效"_s);
    if (QSslSocket::activeBackend() != u"openssl" && !QSslSocket::setActiveBackend(u"openssl"_s))
        return fail(error, u"无法装入 Qt OpenSSL 插件，请检查随包的 TLS 组件"_s);
    if (!QSslSocket::supportsSsl() || !QSslSocket::supportedProtocols().contains(QSsl::TlsV1_3))
        return fail(error, u"本机 TLS 组件不支持 TLS 1.3"_s);
    if (!QDir().mkpath(directory))
        return fail(error, u"无法建立网络范围资料目录"_s);
    // 同一台设备可以在多个范围共用密钥，各范围仍从自己的目录加载 peers.json。
    if (!d->self.open(identityDirectory.isEmpty() ? directory : identityDirectory, error))
        return false;
    if (d->self.privateKey().isNull() || d->self.certificate().isNull())
        return fail(error, u"Qt 无法装入设备身份"_s);
    QFile file(QDir(directory).filePath(u"peers.json"_s));
    if (file.exists()) {
        if (!file.open(QIODevice::ReadOnly))
            return fail(error, ProfileFile::readError(file));
        if (file.size() > 16 * 1024 * 1024)
            return fail(error, u"无法读取配对记录"_s);
        QJsonParseError parse;
        const auto doc = QJsonDocument::fromJson(file.readAll(), &parse);
        if (file.error() != QFileDevice::NoError)
            return fail(error, ProfileFile::readError(file));
        // Windows 上仍在读取的文件无法被 QSaveFile 原子替换。迁移旧通道前释放本进程的句柄。
        file.close();
        if (parse.error != QJsonParseError::NoError || !doc.isObject())
            return fail(error, u"配对记录格式无效"_s);
        d->records = doc.object().toVariantMap();
    }
    d->directory = directory;
    auto migrated = d->records;
    bool updated = false;
    for (auto it = migrated.begin(); it != migrated.end(); ++it) {
        auto p = it.value().toMap();
        if (ChannelPaths::migrate(p)) {
            it.value() = p;
            updated = true;
        }
    }
    if (updated) {
        if (!d->writeRecords(migrated, error))
            return false;
        d->records = std::move(migrated);
    }
    d->selfId = d->self.id();
    // 身份和邻居资料都就绪后才启动超时与拨号定时器。
    d->timer.start();
    return true;
}

bool Transport::listen(const QString &address, quint16 port, QString *error) {
    QHostAddress chosen;
    if (!chosen.setAddress(address.trimmed()))
        return fail(error, u"请输入要监听的本机 IPv4 或 IPv6 地址"_s);
    if (d->listener.isListening() && d->listener.serverPort() == port
        && d->listener.serverAddress() == chosen)
        return true;
    // 改监听地址前保存实际使用的旧地址和端口。新绑定失败时尝试恢复，失败原因随结果交给界面。
    const bool restoring = d->listener.isListening();
    const auto oldAddress = d->listener.serverAddress();
    const auto oldPort = d->listener.serverPort();
    d->listener.close();
    if (!d->listener.listen(chosen, port)) {
        auto reason = u"监听 %1:%2 失败：%3"_s.arg(address).arg(port).arg(d->listener.errorString());
        if (restoring && !d->listener.listen(oldAddress, oldPort))
            reason += u"；恢复原监听失败："_s + d->listener.errorString();
        emit changed();
        return fail(error, reason);
    }
    emit changed();
    return true;
}

void Transport::stopListening() {
    d->listener.close();
    emit changed();
}
quint16 Transport::port() const { return d->listener.isListening() ? d->listener.serverPort() : 0; }
void Transport::setAdvertisedEndpoint(const QString &host, quint16 port) {
    d->advertisedHost = host.trimmed();
    d->advertisedPort = port;
}
const Identity &Transport::identity() const { return d->self; }

QString Transport::card(const QString &name, const QString &host) const {
    // 身份卡携带公开证书、从公钥算出的指纹及可选拨号地址。port 为 0 表示本机此时没有监听。
    QJsonObject card { { u"version"_s, 1 }, { u"scope"_s, d->scope }, { u"id"_s, d->selfId },
        { u"name"_s, name.left(96) }, { u"fingerprint"_s, d->self.fingerprint() },
        { u"certificate"_s, QString::fromLatin1(d->self.certificateDer().toBase64()) },
        { u"host"_s, d->advertisedHost.isEmpty() ? host.trimmed() : d->advertisedHost },
        { u"port"_s, int(port() && d->advertisedPort ? d->advertisedPort : port()) } };
    return QString::fromUtf8(QJsonDocument(card).toJson(QJsonDocument::Compact));
}

QVariantMap Transport::inspectCard(const QString &card, QString *error) {
    if (card.size() > 32768) {
        fail(error, u"身份资料过长"_s);
        return { };
    }
    const auto obj = QJsonDocument::fromJson(card.toUtf8()).object();
    // 按严格 Base64 解码证书，再从证书读取设备号并计算指纹。界面展示的卡面字段须与两者相符。
    const auto der = QByteArray::fromBase64(
        obj.value(u"certificate"_s).toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    const auto id = Identity::idFromCertificate(der);
    const auto pin = Identity::fingerprintOf(der);
    if (id.isEmpty() || id != obj.value(u"id"_s).toString() || obj.value(u"version"_s).toInt() != 1
        || obj.value(u"scope"_s).toString().isEmpty() || pin != obj.value(u"fingerprint"_s).toString()) {
        fail(error, u"请核对身份卡中的设备编号、网络范围和完整公钥指纹"_s);
        return { };
    }
    return obj.toVariantMap();
}

QString Transport::createInvite(const QString &name, const QString &host, QString *error) {
    if (d->pairMode == u"manual") {
        fail(error, u"当前仅允许手动交换身份卡，请复制本机身份卡"_s);
        return { };
    }
    // 邀请需要对方能拨入的地址。监听全部网卡时，分享给对方的仍应是具体 IP 或主机名。
    auto data = QJsonDocument::fromJson(card(name, host).toUtf8()).object();
    if (!host.isEmpty())
        data[u"host"_s] = host.trimmed();
    const auto advertised = data.value(u"host"_s).toString();
    if (!port() || !validHost(advertised) || advertised == u"0.0.0.0" || advertised == u"::") {
        fail(error, u"请先开启监听，再填写对方可访问的 IP 或主机名"_s);
        return { };
    }
    // 生成新凭据会覆盖上一次邀请。expires 供对方检查，本机用单调时钟决定是否仍接受申请。
    d->inviteToken = QString::fromLatin1(
        QUuid::createUuid().toRfc4122().toHex() + QUuid::createUuid().toRfc4122().toHex());
    d->inviteDeadline = d->elapsed.elapsed() + 300000;
    data[u"invite"_s] = d->inviteToken;
    data[u"expires"_s] = ProtocolClock::utcMs() / 1000 + 300;
    return QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact));
}

bool Transport::requestPair(const QString &invite, const QString &localName, QString *error) {
    const auto data = inspectCard(invite, error);
    if (data.isEmpty())
        return false;
    const auto host = data.value(u"host"_s).toString();
    const auto port = data.value(u"port"_s).toInt();
    const auto id = data.value(u"id"_s).toString();
    const auto pin = data.value(u"fingerprint"_s).toString();
    const auto token = data.value(u"invite"_s).toString();
    const auto known = d->peer(id);
    // 申请方也受当前范围白名单约束。已知设备再次发来邀请时，继续沿用本机保存的指纹。
    if (!d->onList(id))
        return fail(error, u"请先将这台设备明确加入本范围的白名单"_s);
    if (id == d->selfId || known.value(u"blocked"_s).toBool() || data.value(u"scope"_s) != d->scope
        || (!known.isEmpty() && known.value(u"fingerprint"_s) != pin))
        return fail(error, u"设备范围、封禁状态或既有配对指纹与邀请不符"_s);
    if (token.size() != 64 || !validHost(host) || port < 1 || port > 65535
        || data.value(u"expires"_s).toLongLong() <= ProtocolClock::utcMs() / 1000)
        return fail(error, u"邀请已过期或监听地址无效，请对方重新生成"_s);
    // 同一个目标已有请求等待答复时，保留原请求，避免界面出现多次配对。
    for (auto *s : std::as_const(d->sessions))
        if (s->outbound && !s->pairPin.isEmpty() && !s->pairFinished && s->wanted == id)
            return fail(error, u"正在等待对方处理此设备的配对请求"_s);
    if (d->sessions.size() >= 96)
        return fail(error, u"当前会话已满，请稍后重试"_s);
    auto *s = new PeerSocket(this);
    s->outbound = true;
    s->wanted = id;
    // 把已核对的指纹保存在本次会话上。authenticate() 会使用 TLS 的真实证书重新计算并对照。
    s->pairPin = pin;
    s->pairCard = invite;
    s->pairName = localName.left(96);
    s->inviteToken = token;
    d->setup(s);
    s->connectToHostEncrypted(host, quint16(port));
    return true;
}

void Transport::setPairingPolicy(const QString &mode, const QString &localName) {
    d->localName = localName.left(96);
    d->pairMode = mode == u"auto" || mode == u"manual" ? mode : u"prompt"_s;
    if (d->pairMode == u"manual") {
        const auto pending = d->approvals;
        for (auto *s : pending)
            if (s->addressStep == PeerSocket::Offer) {
                QString ignored;
                d->answerAddress(s, false, &ignored);
            } else
                d->retire(s, u"当前仅允许手动交换身份卡"_s);
        d->inviteToken.clear();
        // 手动模式立即撤回已经批准、尚未交换身份卡的入站请求。
        for (const auto &key : d->addressPairs.keys()) {
            const auto attempt = d->addressPairs.value(key);
            if (!attempt->initiator && !attempt->committed)
                d->addressPairs.remove(key);
        }
    }
}

bool Transport::pairAddress(const QString &host, quint16 port, QString *error) {
    const QHostAddress ip(host.trimmed());
    if (!usableIp(ip) || !port)
        return fail(error, u"请输入对方的网络 IP 和端口"_s);
    for (const auto &active : std::as_const(d->addressPairs))
        if (active->initiator && active->host == ip.toString() && active->port == port)
            return fail(error, u"此地址已有配对请求"_s);
    if (d->addressPairs.size() >= 16 || d->sessions.size() >= 96)
        return fail(error, u"配对请求已满，请稍后重试"_s);
    auto attempt = std::make_shared<AddressPair>();
    attempt->key = QUuid::createUuid().toString(QUuid::WithoutBraces);
    attempt->initiator = true;
    attempt->host = ip.toString();
    attempt->port = port;
    attempt->expires = d->elapsed.elapsed() + 300000;
    d->addressPairs.insert(attempt->key, attempt);
    d->pairingStatus(u"正在连接对方地址"_s);
    return d->openPairSocket(*attempt, PeerSocket::Offer);
}

QString Transport::pairStatus() const { return d->addressStatus; }

QVariantList Transport::pairRequests() const {
    QVariantList requests;
    // 只展示仍在内存中等待决定的请求。卡内用于展示的指纹已在 pair() 中与对端证书核对。
    for (auto *s : std::as_const(d->approvals)) {
        const auto obj = QJsonDocument::fromJson(s->pairCard.toUtf8()).object();
        requests.append(QVariantMap { { u"requestId"_s, s->requestId }, { u"id"_s, s->id },
            { u"name"_s, obj.value(u"name"_s).toString() }, { u"host"_s, obj.value(u"host"_s).toString() },
            { u"fingerprint"_s, obj.value(u"fingerprint"_s).toString() },
            { u"method"_s, s->addressStep == PeerSocket::Offer ? u"address"_s : u"invite"_s } });
    }
    return requests;
}

bool Transport::answerPair(const QString &requestId, bool allow, QString *error) {
    auto *s = d->approvals.value(requestId);
    if (s && s->addressStep == PeerSocket::Offer)
        return d->answerAddress(s, allow, error);
    // 用户点击批准时，再查一次凭据和截止时间，避免对旧对话框里已经失效的请求授权。
    if (!s || s->retired || s->pairFinished || s->inviteToken != d->inviteToken
        || d->inviteDeadline <= d->elapsed.elapsed())
        return fail(error, u"配对请求已失效，请对方重新申请"_s);
    if (allow && d->peer(s->id).value(u"blocked"_s).toBool())
        return fail(error, u"该设备已被封禁"_s);
    // 先按本范围的导入规则保存对方公钥和直接通道。授权或写盘失败时把原因交给界面。
    if (allow && !importCard(s->pairCard, true, error))
        return false;
    // 决定落盘后才发答复；一旦批准，令同一凭据的所有其他申请失效。
    if (allow)
        d->inviteToken.clear();
    s->pairFinished = true;
    d->approvals.remove(requestId);
    d->write(s, wire::FrameClass::Pair, { { u"action"_s, allow ? u"accept"_s : u"reject"_s } });
    s->disconnectFromHost();
    emit changed();
    return true;
}

bool Transport::importCard(const QString &card, bool direct, QString *error) {
    const auto obj = inspectCard(card, error);
    if (obj.isEmpty())
        return false;
    const auto id = obj.value(u"id"_s).toString();
    const auto pin = obj.value(u"fingerprint"_s).toString();
    const auto der = QByteArray::fromBase64(obj.value(u"certificate"_s).toByteArray());
    if (!d->onList(id))
        return fail(error, u"请先将这台设备明确加入本范围的白名单"_s);
    if (id == d->selfId || obj.value(u"scope"_s).toString() != d->scope)
        return fail(error, u"请选择当前范围内另一台设备的身份卡"_s);
    // 复用同一设备原有记录。保留已设的封禁和密钥绑定，不因再次导入卡片而覆盖它们。
    auto record = d->peer(id);
    if (record.value(u"blocked"_s).toBool())
        return fail(error, u"该设备已被封禁"_s);
    if (!record.isEmpty() && record.value(u"fingerprint"_s).toString() != pin)
        return fail(error, u"已有设备的固定公钥与身份卡不一致"_s);
    const auto host = obj.value(u"host"_s).toString().trimmed();
    const int port = obj.value(u"port"_s).toInt();
    // 关闭监听的设备也能主动拨入。port 为 0 时可建立邻居关系，暂不添加拨号端点。
    if (direct && (port < 0 || port > 65535 || (port != 0 && !host.isEmpty() && !validHost(host))))
        return fail(error, u"请检查身份卡上的监听地址和端口"_s);
    // 首次配对或从仅信任身份升级为直邻时，才套用当前范围的新通道默认策略。
    if (record.isEmpty() || (direct && !record.value(u"direct"_s).toBool()))
        record[u"policy"_s] = d->channelDefaults;
    if (!record.contains(u"blocked"_s)) {
        record[u"blocked"_s] = false;
    }
    record[u"id"_s] = id;
    const auto name = obj.value(u"name"_s).toString().trimmed().left(96);
    record[u"name"_s] = name.isEmpty() ? id : name;
    record[u"fingerprint"_s] = pin;
    record[u"certificate"_s] = QString::fromLatin1(der.toBase64());
    // 重复导入仅用于认证终端的卡，会保留原有的直接通道。是否撤销通道由 removeChannel() 决定。
    record[u"direct"_s] = direct || record.value(u"direct"_s).toBool();
    const auto prior = d->peer(id).value("selectedPath").toString();
    if (direct && !ChannelPaths::importEndpoint(record, host, port, d->channelDefaults,
            !record.value("pinSelection").toBool(), error))
        return false;
    if (!d->savePeer(id, record, error))
        return false;
    if (!prior.isEmpty() && prior != record.value("selectedPath"))
        d->reconnect(id);
    // 常连策略在记录写入成功后立即尝试建连。按需策略等待任务占用，轮询策略在 tick() 中检查拨号时间。
    if (d->canUse(id) && record.value(u"policy"_s).toMap().value(u"strategy"_s) == u"keep"_s)
        connectPeer(id);
    return true;
}

bool Transport::setEndpoint(const QString &id, const QString &host, quint16 port, QString *error) {
    auto record = d->peer(id);
    if (!record.value(u"direct"_s).toBool() || !validHost(host.trimmed()) || !port)
        return fail(error, u"请选择直接邻居并填写有效地址与端口"_s);
    const auto before = record.value("selectedPath");
    if (!ChannelPaths::importEndpoint(record, host, port, d->channelDefaults, true, error)
        || !d->savePeer(id, record, error))
        return false;
    if (before != record.value("selectedPath"))
        d->reconnect(id);
    return true;
}

bool Transport::savePath(const QString &id, const QString &channelId, const QVariantMap &changes, QString *error) {
    auto peer = d->peer(id);
    if (peer.isEmpty() || !permitsIdentity(id))
        return fail(error, u"请先核对或解封设备身份"_s);
    auto paths = peer.value("paths").toList();
    const bool add = channelId.isEmpty();
    const auto i = ChannelPaths::index(paths, channelId);
    if ((!add && i < 0) || (add && paths.size() >= 32))
        return fail(error, u"通道不存在或每台设备已有 32 条通道"_s);
    const auto before = paths.value(i).toMap();
    auto row = add ? ChannelPaths::make({}, 0, d->channelDefaults) : before;
    if (add && !changes.value("incomingOnly").toBool() && !changes.value("remotePort").toInt())
        return fail(error, u"新通道需要对方的 IP 和端口"_s);
    if (!ChannelPaths::update(row, changes, error, add))
        return false;
    for (int j = 0; j < paths.size(); ++j)
        if (i != j && State::sameEndpoint(paths[j].toMap(), row))
            return fail(error, u"这组本机与对端地址已配置为通道"_s);
    if (add)
        paths.append(row);
    else
        paths[i] = row;
    auto selected = peer.value("selectedPath").toString();
    if (selected.isEmpty())
        selected = row.value("channelId").toString();
    ChannelPaths::project(peer, paths, selected);
    peer["pinSelection"] = true;
    if (!d->savePeer(id, peer, error))
        return false;
    if (selected == row.value("channelId") && (add || !State::sameEndpoint(before, row)
            || before.value("policy") != row.value("policy"))) {
        // 转为仅连入时保留合规的现有入站会话，同时撤销旧地址上尚未完成的出拨。
        auto *s = d->chosen.value(id);
        // 完整保存会补齐缺省策略。只要端点未变且仍获准，就保留已认证的入站或等待出站传输结束。
        const bool samePath = s && s->pathId == selected && d->canUse(id);
        const auto policy = row.value("policy").toMap();
        const bool sameAddress = !add && State::sameEndpoint(before, row, false);
        const bool keepIncoming = samePath && !s->outbound && policy.value("acceptDial", true).toBool()
            && (sameAddress || (ChannelPaths::incomingOnly(row) && d->matchesIncoming(s, row, peer, 0)));
        bool keep = keepIncoming;
        if (samePath && s->outbound && sameAddress && policy.value("dial", true).toBool()) {
            s->pendingReconnect = s->useSystemProxy != row.value("useSystemProxy").toBool();
            keep = !s->pendingReconnect || d->busy(s);
        }
        d->reconnect(id, keep ? s : nullptr);
        if (keep) {
            d->updateLease(id);
            emit changed();
        }
    }
    emit pathPolicyChanged();
    return true;
}

bool Transport::selectPath(const QString &id, const QString &channelId, QString *error) {
    auto peer = d->peer(id);
    const auto paths = peer.value("paths").toList();
    if (ChannelPaths::index(paths, channelId) < 0 || !permitsIdentity(id))
        return fail(error, u"请选择已获准设备的有效通道"_s);
    const bool changedPath = peer.value("selectedPath") != channelId;
    peer["pinSelection"] = true;
    ChannelPaths::project(peer, paths, channelId);
    if (!d->savePeer(id, peer, error))
        return false;
    d->chooseAfterTests.remove(id);  // 用户在测速期间明确改选的通道优先。
    if (changedPath)
        d->reconnect(id);
    emit pathPolicyChanged();
    return true;
}

bool Transport::removePath(const QString &id, const QString &channelId, QString *error) {
    auto p = d->peer(id);
    auto paths = p.value("paths").toList();
    const auto i = ChannelPaths::index(paths, channelId);
    if (i < 0)
        return fail(error, u"通道不存在"_s);
    if (paths.size() == 1) {
        if (!removeChannel(id, error))
            return false;
    } else {
        paths.removeAt(i);
        const auto active = p.value("selectedPath").toString();
        ChannelPaths::project(p, paths, active == channelId ? paths.first().toMap().value("channelId").toString() : active);
        if (!d->savePeer(id, p, error))
            return false;
        if (active == channelId)
            d->reconnect(id);
    }
    emit pathPolicyChanged();
    return true;
}

bool Transport::testSpeed(const QString &id, const QString &channelId, QString *error) {
    if (d->speedBatchActive)
        return fail(error, u"已有通道测速正在进行"_s);
    bool waitingForIncoming = false;
    bool waitingForReconnect = false;
    for (const auto &peerId : id.isEmpty() ? d->records.keys() : QStringList{id}) {
        if (!d->mayMeasure(peerId))
            continue;
        const auto paths = d->peer(peerId).value("paths").toList();
        for (const auto &v : paths) {
            const auto row = v.toMap();
            const auto key = row.value("channelId").toString();
            if (!channelId.isEmpty() && key != channelId)
                continue;
            if (!d->hasMeasurementPath(peerId, row)) {
                if (ChannelPaths::incomingOnly(row))
                    waitingForIncoming = true;
                else
                    waitingForReconnect = true;
                continue;
            }
            d->speedJobs.append({peerId, key});
            if (channelId.isEmpty())
                d->chooseAfterTests[peerId].insert(key);
        }
    }
    if (d->speedJobs.isEmpty() && waitingForReconnect)
        return fail(error, u"正在等待通道按新设置重连"_s);
    if (d->speedJobs.isEmpty())
        return fail(error, waitingForIncoming ? u"仅接受对方连入的通道需要连接后才能测速"_s : u"没有可测速的已配对通道"_s);
    d->speedBatchActive = true;
    d->nextMeasurement();
    return true;
}

bool Transport::removeChannel(const QString &id, QString *error) {
    auto record = d->peer(id);
    if (!record.value(u"direct"_s).toBool())
        return fail(error, u"该设备没有直接通道"_s);
    // 只撤销本机直连关系及其地址、方向记录和策略。UUID、证书和已固定的公钥留给终端核验。
    record[u"direct"_s] = false;
    record.remove(u"endpoints"_s);
    record.remove("paths");
    record.remove("selectedPath");
    record.remove("pinSelection");
    record.remove(u"inbound"_s);
    record.remove(u"outbound"_s);
    record[u"policy"_s] = defaultPolicy();
    if (!d->savePeer(id, record, error))
        return false;
    d->holds.remove(id);
    d->reverseTried.remove(id);
    // 按已认证的 id 和待拨的 wanted 同时查找，以覆盖尚未走完握手的出站连接。
    const auto sessions = d->sessions;
    for (auto *s : sessions)
        if (s->id == id || s->wanted == id)
            d->retire(s);
    return true;
}

bool Transport::isForgotten(const QString &id) const {
    return d->records.value(id).toMap().value("forgotten").toBool();
}
bool Transport::isDirect(const QString &id) const { return d->peer(id).value("direct").toBool(); }

bool Transport::removeDevice(const QString &id, QString *error) {
    if (id == d->selfId || d->peer(id).isEmpty())
        return fail(error, u"设备身份尚未导入"_s);
    if (!d->savePeer(id, {{ "forgotten", true }}, error))
        return false;
    d->holds.remove(id);
    d->nextDial.remove(id);
    d->failures.remove(id);
    d->reverseTried.remove(id);
    d->chooseAfterTests.remove(id);
    d->speedJobs.removeIf([&](const State::SpeedJob &job) { return job.peer == id; });
    for (auto it = d->addressPairs.begin(); it != d->addressPairs.end();)
        it = it.value()->id == id ? d->addressPairs.erase(it) : std::next(it);
    const auto sessions = d->sessions;
    for (auto *s : sessions)
        if (s->id == id || s->wanted == id)
            d->retire(s);
    return true;
}

bool Transport::setBlocked(const QString &id, bool blocked, QString *error) {
    auto record = d->peer(id);
    if (record.isEmpty())
        return fail(error, u"设备身份尚未导入"_s);
    record[u"blocked"_s] = blocked;
    if (!d->savePeer(id, record, error))
        return false;
    // 封禁记录写入后立即清理现有连接。之后的握手和终端证书查询会读取相同的封禁状态。
    if (blocked) {
        const auto sessions = d->sessions;
        for (auto *s : sessions)
            if (s->id == id || s->wanted == id)
                d->retire(s);
    }
    return true;
}

void Transport::setAllowlist(bool enabled, const QStringList &ids) {
    const QSet<QString> list(ids.begin(), ids.end());
    if (enabled == d->allowlistEnabled && list == d->allowlist)
        return;
    d->allowlistEnabled = enabled;
    d->allowlist = list;
    // 只保留明确获准的业务信道。新入站的邀请申请仍可供用户核对并手工纳入名单。
    const auto sessions = d->sessions;
    for (auto *s : sessions) {
        // 出站连接在握手前已有 wanted，入站连接要从 TLS 证书取得 id 后才能按名单处置。
        const auto id = s->outbound ? s->wanted : s->id;
        if (!id.isEmpty() && !d->onList(id) && (s->outbound || s->greeted))
            d->retire(s, u"设备不在本范围的白名单内"_s);
    }
    emit changed();
}

bool Transport::setPolicy(const QString &id, const QVariantMap &changes, QString *error) {
    auto record = d->peer(id);
    if (!record.value(u"direct"_s).toBool())
        return fail(error, u"请选择已配置的直接邻居"_s);
    auto rule = record.value(u"policy"_s).toMap();
    // 只合并本次修改的策略字段，例如只改检查周期时，原有的拨号和接听设置继续生效。
    for (auto it = changes.cbegin(); it != changes.cend(); ++it)
        rule[it.key()] = it.value();
    const auto strategy = rule.value(u"strategy"_s).toString();
    const int seconds = rule.value(u"pollSeconds"_s).toInt();
    if ((strategy != u"keep" && strategy != u"poll" && strategy != u"demand") || seconds < 1
        || seconds > 604800)
        return fail(error, u"请选择有效的建连策略和 1～604800 秒的检查周期"_s);
    record[u"policy"_s] = rule;
    auto paths = record.value("paths").toList();
    const auto i = ChannelPaths::index(paths, record.value("selectedPath").toString());
    if (i >= 0) {
        auto row = paths[i].toMap();
        row["policy"] = rule;
        paths[i] = row;
        ChannelPaths::project(record, paths, record.value("selectedPath").toString());
    }
    if (!d->savePeer(id, record, error))
        return false;
    // 撤销旧策略预约的拨号时间。暂停立即关闭相关连接，恢复或调整则告知对端新的占用状态。
    d->nextDial.remove(id);
    if (rule.value(u"paused"_s).toBool()) {
        const auto sessions = d->sessions;
        for (auto *s : sessions)
            if (!s->bandwidthOnly && (s->id == id || s->wanted == id))
                d->retire(s);
    } else {
        d->updateLease(id);
    }
    return true;
}

bool Transport::permitsIdentity(const QString &id) const {
    // 这里回答本范围是否允许这个设备号。调用方核验具体签名时还要取得可信证书。
    return !id.isEmpty() && (id == d->selfId || (d->mayPair(id) && !isForgotten(id)));
}
void Transport::setChannelDefaults(const QVariantMap &values) {
    d->channelDefaults = defaultPolicy();
    for (auto it = values.begin(); it != values.end(); ++it)
        d->channelDefaults[it.key()] = it.value();
}
QVariantMap Transport::policy(const QString &id) const { return d->peer(id).value(u"policy"_s).toMap(); }
QByteArray Transport::trustedCertificate(const QString &id) const {
    return id == d->selfId ? d->self.certificateDer() : d->certDer(id);
}
QVariantList Transport::peers() const {
    QVariantList peers;
    for (auto it = d->records.cbegin(); it != d->records.cend(); ++it) {
        auto p = it.value().toMap();
        if (p.value("forgotten").toBool())
            continue;
        // 在线状态从当前会话表读取。入站、出站结果取自上一次实测，离线后仍能显示。
        p[u"online"_s] = d->chosen.contains(it.key());
        p[u"permitted"_s] = permitsIdentity(it.key());
        auto paths = p.value("paths").toList();
        const auto *s = d->chosen.value(it.key());
        for (auto &v : paths) {
            auto row = v.toMap();
            const auto key = row.value("channelId").toString();
            row["selected"] = p.value("selectedPath") == key;
            row["online"] = s && s->pathId == key;
            row["incomingOnly"] = ChannelPaths::incomingOnly(row);
            row["useSystemProxy"] = row.value("useSystemProxy", false).toBool();
            row["canMeasure"] = d->mayMeasure(it.key()) && d->hasMeasurementPath(it.key(), row);
            if (row.value("online").toBool()) {
                row["pendingReconnect"] = s->pendingReconnect;
                const auto proxy = s->proxy();
                if (s->outbound && proxy.type() != QNetworkProxy::NoProxy) {
                    row["connectionMode"] = proxy.type() == QNetworkProxy::Socks5Proxy ? "socks5" : "http";
                    row["proxyHost"] = proxy.hostName();
                    row["proxyPort"] = proxy.port();
                } else {
                    row["connectionMode"] = s->outbound ? "direct" : "incoming";
                }
                row["actualLocalHost"] = s->localAddress().toString();
                row["actualLocalPort"] = s->localPort();
                row["actualRemoteHost"] = s->peerAddress().toString();
                row["actualRemotePort"] = s->peerPort();
            }
            if (d->measuring.peer == it.key() && d->measuring.path == key)
                row["speedStatus"] = "running";
            v = row;
        }
        p["paths"] = paths;
        for (const auto &direction : { u"inbound"_s, u"outbound"_s }) {
            const auto obs = p.value(direction).toMap();
            const auto key = direction == u"inbound" ? u"inEvidence"_s : u"outEvidence"_s;
            p[key] = obs.isEmpty()
                ? u"尚未测试"_s
                : u"%1 · %2 · %3 · %4"_s.arg(obs.value(u"success"_s).toBool() ? u"成功"_s : u"失败"_s,
                      obs.value(u"endpoint"_s).toString(), obs.value(u"detail"_s).toString(),
                      obs.value(u"time"_s).toString());
        }
        peers.append(p);
    }
    return peers;
}
QStringList Transport::neighbors() const {
    QStringList ids;
    for (auto it = d->records.cbegin(); it != d->records.cend(); ++it)
        if (d->canUse(it.key()))
            ids.append(it.key());
    return ids;
}
QStringList Transport::onlinePeers() const { return d->chosen.keys(); }
bool Transport::isOnline(const QString &id) const { return d->chosen.contains(id); }
ProtocolClock::Reference Transport::outgoingClock(const QString &target) const {
    const auto *s = d->chosen.value(target);
    if (s && !s->peerClockId.isEmpty())
        return { s->peerClockId, d->elapsed.elapsed() + s->peerClockOffset };
    return { { }, ProtocolClock::utcMs() };
}
ProtocolClock::Reference Transport::incomingClock(const QString &peer) const {
    const auto *s = d->chosen.value(peer);
    if (s && !s->peerClockId.isEmpty())
        return { s->localClockId, d->elapsed.elapsed() };
    return { { }, ProtocolClock::utcMs() };
}
void Transport::connectPeer(const QString &id, bool probe) { d->dial(id, probe, probe); }
bool Transport::testConnection(const QString &id, QString *error) {
    if (!d->canUse(id))
        return fail(error, u"通道已暂停或此设备未获准连接"_s);
    if (ChannelPaths::incomingOnly(ChannelPaths::selected(d->peer(id))))
        return fail(error, u"此通道没有可检测的对端地址"_s);
    return d->dial(id, true, true, true) || fail(error, u"连接检测正在进行或会话已满"_s);
}
void Transport::hold(const QString &id, const QString &reason) {
    if (!d->canUse(id) || d->holds.value(id).contains(reason))
        return;
    // 按 reason 去重占用。连接还没建立时，tick() 会看见该占用并在可拨号时尝试连接。
    d->holds[id].insert(reason);
    d->updateLease(id);
}
void Transport::release(const QString &id, const QString &reason) {
    if (d->holds.contains(id) && d->holds[id].remove(reason))
        // 当前连接会收到更新后的占用状态。只有最后一个任务结束且通道没有设为常连时，hold 字段才会变为 false。
        d->updateLease(id);
}
bool Transport::send(const QString &id, const QCborMap &frame) {
    auto *s = d->chosen.value(id);
    if (!s)
        return false;
    // 先累计所有连接尚待发送的明文与密文字节，单条连接和这个 Transport 的全部连接各自有一个上限。
    qint64 total = 0;
    for (const auto *item : std::as_const(d->sessions))
        total += d->pending(item);
    // 为下一帧按最大负载预留空间。剩余空间装不下这份预留量就记下邻居，待 encryptedBytesWritten 唤醒发送方重试。
    if (d->pending(s) + wire::maxPayload > linkBufferBytes || total + wire::maxPayload > globalBufferBytes) {
        d->backpressure.insert(id);
        return false;
    }
    s->lastTraffic = d->elapsed.elapsed();
    return d->write(s, wire::FrameClass::Application, frame);
}
