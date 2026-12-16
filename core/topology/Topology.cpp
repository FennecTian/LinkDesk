// 拓扑探测与同步。以 A—B—C 为例，B 通过 EXPLORE 邀请 C，将 C 的 REPORT 合入自己的报告交给 A。
// A 汇总本轮名单后，MAP 沿树向下分发。每个成员签署 APPLIED，子树处理完 RELEASE 后再向父节点返回 RELEASED。
#include "Topology.h"
#include "IndirectTrust.h"
#include "../ProfileFile.h"
#include "../protocol/wire.h"
#include <QCborValue>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QSaveFile>
#include <QUuid>

namespace {
qint64 now() { return QDateTime::currentMSecsSinceEpoch(); }
// Android 也定义了 Q_OS_LINUX，优先识别 Android 才能让接收端选择正确的设备图标。
QString localPlatform() {
#if defined(Q_OS_ANDROID)
    return QStringLiteral("android");
#elif defined(Q_OS_WIN)
    return QStringLiteral("windows");
#elif defined(Q_OS_LINUX)
    return QStringLiteral("linux");
#else
    return QStringLiteral("unknown");
#endif
}
QByteArray encode(const QVariantMap &v) { return QCborMap::fromVariantMap(v).toCborValue().toCbor(); }
// 生成某个成员应签的确认原文。轮次、范围、清单摘要或成员编号有一项不同，验签用的字节就不同。
QByteArray proof(
    const QString &scope, const QString &round, const QByteArray &digest, const QString &member) {
    return encode({ { "op", "APPLIED" }, { "scope", scope }, { "round", round }, { "digest", digest },
        { "id", member } });
}
// 快照的 body 保留来源编码时的字节。需要查看字段时，使用与网络层相同的有界 CBOR 解码器。
QVariantMap unpack(const QVariantMap &v) {
    QCborMap result;
    return wire::decodeMap(v.value("body").toByteArray(), &result) ? result.toVariantMap() : QVariantMap { };
}
QVariantMap defaults(QVariantMap policy) {
    if (!policy.contains("allowSend"))
        policy["allowSend"] = true;
    if (!policy.contains("allowReceive"))
        policy["allowReceive"] = true;
    return policy;
}
}

Topology::Topology(Transport &net, QObject *parent)
    : QObject(parent)
    , m_trust(std::make_unique<IndirectTrust>(*this))
    , m_net(net) {
    // 每隔 250 毫秒检查一次各轮的待办分支。另一只单次定时器合并短时间内的多次补探测请求。
    m_tick.setInterval(250);
    m_autoProbe.setSingleShot(true);
    connect(&m_autoProbe, &QTimer::timeout, this, [this] {
        if (m_rounds.isEmpty())
            probe();
    });
    connect(&m_periodicProbe, &QTimer::timeout, this, [this] {
        if (m_rounds.isEmpty() && !m_net.neighbors().isEmpty())
            probe();
    });
    connect(&m_tick, &QTimer::timeout, this, &Topology::tick);
    connect(this, &Topology::changed, this, [this] { m_trust->refresh(); });
    // 按需信道正常空闲关闭会先收到 idleReleased，随后的 lost 据此保留已探到的成员。
    connect(&net, &Transport::idleReleased, this, [this](const QString &peer) { m_expected.insert(peer); });
    connect(&net, &Transport::ready, this, [this](const QString &peer) {
        m_expected.remove(peer);
        // 重连后的在线边也要通知其他邻居，否则它们可能一直沿用断线时的签名版本。
        pushLocal(peer);
        tick();
        emit changed();
    });
    connect(&net, &Transport::lost, this, [this](const QString &peer) {
        // 已结束的按需连接继续保留观测；下一笔业务若拨不通将通过失败反馈改道。
        if (!m_expected.remove(peer)) {
            pushLocal();
            if (m_members.contains(peer) && m_rounds.isEmpty())
                m_autoProbe.start(850);
        }
        emit changed();
    });
}

Topology::~Topology() = default;
bool Topology::requestIndirectTrust(const QString &id, QString *error) {
    return m_trust->request(id, true, error);
}
bool Topology::answerIndirectTrust(const QString &id, bool allow, QString *error) {
    return m_trust->answer(id, allow, error);
}
QVariantList Topology::indirectTrustRequests() const { return m_trust->requests(); }
QVariantMap Topology::indirectTrustStatus() const { return m_trust->status(); }

bool Topology::open(QString dir, QString scope, QVariantMap config, QString *error) {
    m_path = dir + "/topology.cbor";
    m_scope = scope;
    m_config = config;
    QFile f(m_path);
    if (f.exists()) {
        if (!f.open(QIODevice::ReadOnly)) {
            *error = ProfileFile::readError(f);
            return false;
        }
        QCborParserError err;
        auto obj = QCborValue::fromCbor(f.readAll(), &err);
        if (err.error != QCborError::NoError || !obj.isMap()) {
            *error = QStringLiteral("拓扑记录损坏");
            return false;
        }
        auto saved = obj.toMap().toVariantMap();
        // 先关闭已读文件。下面若需要生成新版快照，QSaveFile 会替换同一路径。
        f.close();
        m_latest = saved.value("latest").toMap();
        m_localPacket = m_latest.value(m_net.identity().id()).toMap();
        // 历史快照保留身份与最高版本。启动后以新探测重建在线成员。
    }
    if (snapshot().isEmpty()) {
        *error = QStringLiteral("无法写入本机拓扑版本");
        return false;
    }
    m_tick.start();
    return true;
}
bool Topology::save() {
    QSaveFile f(m_path);
    // 把各来源最新快照、本轮成员和摘要放进同一份文件，一次提交。
    const auto bytes = encode({ { "latest", m_latest }, { "members", m_members }, { "round", m_lastRound },
        { "digest", m_lastDigest } });
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.commit()) {
        emit issue(ProfileFile::writeError(f));
        return false;
    }
    return true;
}

QVariantMap Topology::snapshot() {
    QVariantMap links;
    QSet<QString> denied;
    // 枚举本机导入过的设备。先记录拒绝访问的身份，后面还要用它们过滤中继许可。
    for (auto &v : m_net.peers()) {
        const auto peer = v.toMap();
        const auto id = peer.value("id").toString();
        if (!peer.value("permitted", true).toBool() || peer.value("blocked").toBool()) {
            denied.insert(id);
            continue;
        }
        // 只公布已经配置且启用的直接通道。单独核对过终端公钥的远端设备不会成为本机邻边。
        if (!peer.value("direct").toBool() || peer.value("policy").toMap().value("paused").toBool())
            continue;
        auto p = defaults(peer.value("policy").toMap());
        // online 来自当前认证信道。下面两个 Evidence 分别描述实际拨出、拨入的结果。
        p["online"] = m_net.isOnline(id);
        p["fingerprint"] = peer.value("fingerprint");
        p["outEvidence"] = peer.value("outEvidence");
        p["inEvidence"] = peer.value("inEvidence");
        links[id] = p;
    }
    auto old = unpack(m_localPacket);
    // 先取出旧版本号，再比较业务字段。同一份邻边、设备设置和中继许可沿用原版本。
    auto rev = old.take("version").toLongLong();
    const auto allowed = m_config.value("whitelist").toStringList();
    auto authorized = [&](const QString &id) {
        return !denied.contains(id) && (!m_config.value("whitelistEnabled").toBool() || allowed.contains(id));
    };
    QVariantList grants;
    // 中继的来源和目标必须同时通过本范围的访问规则，才随快照发布相应授权。
    for (const auto &g : m_config.value("forwardAllow").toList()) {
        const auto rule = g.toMap();
        if (authorized(rule.value("from").toString()) && authorized(rule.value("to").toString()))
            grants.append(g);
    }
    QVariantMap body { { "scope", m_scope }, { "id", m_net.identity().id() },
        { "name", m_config.value("name") }, { "platform", localPlatform() },
        { "relay", m_config.value("relay", false) }, { "forwardAllow", grants }, { "links", links } };
    // 关闭任意转发时仍公布原先保存的有向授权。旧版设备会忽略这个新增字段。
    if (m_config.value("forwardAny").toBool())
        body["forwardAny"] = true;
    // 只公布能否应请求回卡。主动信任哪些远端是私有设置。
    body["indirectTrustVersion"] = 1;
    if (m_config.value("allowIndirectTrust").toBool())
        body["allowIndirectTrust"] = true;
    if (old == body)
        return m_localPacket;
    // 字段变化后增加本来源版本，并按最终发送的 CBOR 字节签名。
    body["version"] = rev + 1;
    auto bytes = encode(body);
    QVariantMap packet { { "body", bytes }, { "sig", m_net.identity().sign(bytes) },
        { "cert", m_net.identity().certificateDer() } };
    if (packet["sig"].toByteArray().isEmpty())
        return { };
    const auto id = m_net.identity().id();
    // 先试写新版本。磁盘提交失败时恢复内存中的旧包，避免向邻居通告本机无法恢复的版本。
    auto previous = m_latest.value(id);
    m_latest[id] = packet;
    if (!save()) {
        m_latest[id] = previous;
        return { };
    }
    m_localPacket = packet;
    return packet;
}

QVariantMap Topology::verify(const QVariantMap &packet, const QString &id) const {
    auto bytes = packet.value("body").toByteArray(), cert = packet.value("cert").toByteArray();
    // 先限制字节数并检查证书里的 UUID，再把该证书与此来源已有的身份记录比对。
    if (id.isEmpty() || bytes.size() > 96 * 1024 || cert.size() > 8192
        || Identity::idFromCertificate(cert) != id)
        return { };
    // 本机用自己的证书，已配对终端用本地保存的证书。其余来源可沿用上一次快照中记住的公钥。
    QByteArray bound
        = id == m_net.identity().id() ? m_net.identity().certificateDer() : m_net.trustedCertificate(id);
    if (bound.isEmpty())
        bound = m_latest.value(id).toMap().value("cert").toByteArray();
    if (!bound.isEmpty() && Identity::fingerprintOf(bound) != Identity::fingerprintOf(cert))
        return { };
    // 签名覆盖原始 body 字节。验签后再检查其中的范围、来源编号及版本。
    if (!Identity::verify(cert, bytes, packet.value("sig").toByteArray()))
        return { };
    auto body = unpack(packet);
    if (body.value("scope") != m_scope || body.value("id") != id || body.value("version").toLongLong() <= 0)
        return { };
    return body;
}

bool Topology::learn(const QString &id, const QVariantMap &packet) {
    auto body = verify(packet, id);
    if (body.isEmpty())
        return false;
    // 版本号由每台设备独立维护。旧版沿环路再次到达时，保留已记录的新版并停止转发。
    auto old = unpack(m_latest.value(id).toMap());
    if (body.value("version").toLongLong() <= old.value("version").toLongLong())
        return false;
    m_latest[id] = packet;
    return true;
}
void Topology::send(const QString &peer, const QString &op, const QString &id, const QVariantMap &data) {
    QVariantMap m = data;
    m["layer"] = "topology";
    m["op"] = op;
    m["round"] = id;
    m["scope"] = m_scope;
    // peer 是当前信道的直接邻居。跨多跳的报告由各节点调用 send() 逐跳接力。
    m_net.send(peer, QCborMap::fromVariantMap(m));
}
void Topology::configure(QVariantMap config) {
    const auto previous = m_localPacket;
    m_config = config;
    pushLocal();
    if (previous != m_localPacket && m_rounds.isEmpty() && !m_net.neighbors().isEmpty())
        m_autoProbe.start(1800);
    emit changed();
}
void Topology::setProbeInterval(int seconds) {
    if (!seconds)
        m_periodicProbe.stop();
    else if (!m_periodicProbe.isActive() || m_periodicProbe.interval() != seconds * 1000)
        m_periodicProbe.start(seconds * 1000);
}
void Topology::pushLocal(const QString &syncPeer) {
    const auto packet = snapshot();
    if (packet.isEmpty())
        return;
    const QVariantMap delta { { "id", m_net.identity().id() }, { "pack", packet } };
    for (const auto &peer : m_net.onlinePeers()) {
        if (peer == syncPeer) {
            // 新接通的一侧同时核对上轮清单摘要，决定是否需要补探测。
            auto handshake = delta;
            handshake["sync"] = true;
            handshake["digest"] = m_lastDigest;
            send(peer, "DELTA", { }, handshake);
        } else
            send(peer, "DELTA", { }, delta);
    }
}
QString Topology::probe() {
    // 根创建全新轮次号，用空的 parent 开始。其他设备可同时发起自己的轮次。
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    start(id, { });
    return id;
}
void Topology::start(const QString &id, const QString &parent) {
    m_autoProbe.stop();
    // 手动或邻居发起的探测也会刷新本机视图，下一次定时探测从本轮开始时重新计时。
    if (m_periodicProbe.isActive())
        m_periodicProbe.start();
    Round r;
    r.parent = parent;
    r.started = r.stageAt = now();
    r.serial = ++m_next;
    // 只枚举本机配置的邻居。即使知道 C 的地址，只有 A—B 通道的 A 也只会拨 B。
    for (const auto &n : m_net.neighbors()) {
        // 把轮次号作为占用标记。另一轮探测和文件任务可以同时占用同一信道。
        r.held.insert(n);
        m_net.hold(n, id);
        // 父节点已通过邀请与本机建立联系，剩余邻居才需要给出 SEEN、REPORT 或连接失败的结论。
        if (n != parent) {
            r.pending.insert(n);
            if (!m_net.isOnline(n))
                m_net.connectPeer(n, true);
        }
    }
    m_rounds[id] = r;
    m_status = QStringLiteral("探测中 · 正在联系已配置的邻居");
    emit changed();
    tick();
}
void Topology::tick() {
    m_trust->tick();
    const auto time = now();
    for (auto it = m_finished.begin(); it != m_finished.end();) {
        // 为结束的轮次保留两分钟记录。超过时间后丢弃旧轮次及可补发的释放答复。
        if (time - it.value() > 120000) {
            m_releaseReplies.remove(it.key());
            it = m_finished.erase(it);
        } else
            ++it;
    }
    // 在键的副本上迭代，某轮可能在本次 tick 内完成并从 m_rounds 移除。
    for (const auto &id : m_rounds.keys()) {
        if (!m_rounds.contains(id))
            continue;
        auto &r = m_rounds[id];
        // 65 秒仍未收尾就中止本轮并撤销占用，保留已经提交的本机快照。
        if (time - r.started > 65000) {
            finish(id, false);
            continue;
        }
        if (r.phase == "discover") {
            for (const auto &n : r.pending.values()) {
                // 对已连上但还没有答复的邻居，间隔超过 1.2 秒再次发送同一轮次的邀请。
                if (m_net.isOnline(n) && time - r.lastInvite.value(n) > 1200) {
                    send(n, "EXPLORE", id);
                    r.invited.insert(n);
                    r.lastInvite[n] = time;
                } else if (!r.invited.contains(n) && time - r.started > 4200)
                    // 从本轮开始计时，超过 4.2 秒仍未发出邀请便移出等待队列。
                    // 发过邀请且已断线的分支则等到第 5 秒。
                    r.pending.remove(n);
                else if (r.invited.contains(n) && !m_net.isOnline(n) && time - r.started > 5000)
                    r.pending.remove(n);
            }
            advance(id);
        } else if (r.phase == "reported" && time - r.retryAt > 1500) {
            // 报告、清单或释放通知可能在断线时丢失。沿原树重发，轮次号和清单摘要保持一致。
            send(r.parent, "REPORT", id, { { "members", r.members } });
            r.retryAt = time;
        } else if (r.phase == "map" && r.parent.isEmpty() && time - r.retryAt > 1500) {
            sendMap(id);
        } else if (r.phase == "release" && time - r.retryAt > 1500) {
            release(id);
        }
    }
}

void Topology::advance(const QString &id) {
    auto &r = m_rounds[id];
    // 发现阶段要等各邀请分支都有结果才能汇总。收到 SEEN 的交叉边不加入子树。
    if (r.phase != "discover" || !r.pending.isEmpty())
        return;
    auto packet = snapshot();
    if (packet.isEmpty()) {
        finish(id, false);
        return;
    }
    // 把本机也列入成员。中间节点把合好的子树交给父节点，根负责生成统一清单。
    r.members[m_net.identity().id()] = packet;
    if (!r.parent.isEmpty()) {
        r.phase = "reported";
        send(r.parent, "REPORT", id, { { "members", r.members } });
        return;
    }
    r.phase = "map";
    // QVariantMap 的设备键有稳定顺序。根对成员和签名快照整体编码取摘要，随后所有节点照此核对。
    r.digest = QCryptographicHash::hash(encode(r.members), QCryptographicHash::Sha256);
    apply(id);
}
void Topology::apply(const QString &id) {
    auto &r = m_rounds[id];
    // 并发轮次可能反序到达。若本机已应用后开始的一轮，拒绝用这份更早的清单覆盖它。
    if (r.serial < m_applied) {
        finish(id, false);
        return;
    }
    QVariantMap claims, pins;
    // 逐台验签，再记下每个来源自报的邻边和自己的证书指纹，供下一步交叉核对。
    for (auto it = r.members.begin(); it != r.members.end(); ++it) {
        const auto packet = it.value().toMap();
        const auto body = verify(packet, it.key());
        if (body.isEmpty()) {
            finish(id, false);
            return;
        }
        claims[it.key()] = body.value("links");
        pins[it.key()] = Identity::fingerprintOf(packet.value("cert").toByteArray());
    }
    // 新发现的身份须通过双端签名的邻边连接到本机。远端清单只能提供拓扑证据。
    QStringList frontier { m_net.identity().id() };
    QSet<QString> reachable { frontier.first() };
    for (qsizetype i = 0; i < frontier.size(); ++i) {
        const auto a = frontier[i];
        const auto adjacent = claims.value(a).toMap();
        // 从已到达的 a 检查候选 b。a 需记录 b 的公钥，b 也要在自己的签名快照里记录 a。
        for (auto it = adjacent.begin(); it != adjacent.end(); ++it) {
            const auto b = it.key();
            const auto back = claims.value(b).toMap().value(a).toMap();
            if (reachable.contains(b) || !pins.contains(b)
                || it.value().toMap().value("fingerprint") != pins.value(b)
                || back.value("fingerprint") != pins.value(a))
                continue;
            // 两端指纹都对得上才扩展搜索，每个 UUID 至多入队一次。
            reachable.insert(b);
            frontier.append(b);
        }
    }
    // 成员表中若有设备无法从本机沿已核对邻边到达，整份清单不予应用。
    if (reachable.size() != r.members.size()) {
        finish(id, false);
        return;
    }
    // 先保存四项旧值。提交文件失败时，一起恢复各来源快照、成员表、轮次号和摘要。
    const auto oldLatest = m_latest, oldMembers = m_members;
    const auto oldRound = m_lastRound;
    const auto oldDigest = m_lastDigest;
    for (auto it = r.members.begin(); it != r.members.end(); ++it)
        learn(it.key(), it.value().toMap());
    // 用本轮实际参加的成员替换上轮集合。未参加者退出当前成员视图，其历史快照仍可在 known() 查询。
    m_members = r.members;
    m_lastRound = id;
    m_lastDigest = r.digest;
    if (!save()) {
        m_latest = oldLatest;
        m_members = oldMembers;
        m_lastRound = oldRound;
        m_lastDigest = oldDigest;
        finish(id, false);
        return;
    }
    // 只有本地提交成功才记录轮序并签 APPLIED。这个确认代表成员已保存对应摘要的清单。
    m_applied = r.serial;
    r.phase = "map";
    r.confirmed.insert(m_net.identity().id());
    r.proofs[m_net.identity().id()]
        = m_net.identity().sign(proof(m_scope, id, r.digest, m_net.identity().id()));
    // 继续向子节点分发 MAP，再送出目前已有的确认。后续收到子树的签名会继续补报。
    sendMap(id);
    acknowledge(id);
}
void Topology::sendMap(const QString &id) {
    auto &r = m_rounds[id];
    r.retryAt = now();
    for (const auto &child : r.children)
        send(child, "MAP", id, { { "members", r.members }, { "digest", r.digest } });
}
void Topology::acknowledge(const QString &id) {
    auto &r = m_rounds[id];
    // 非根把原始成员签名打包向上传。父节点能逐份验签，不必代子孙节点作出确认。
    if (!r.parent.isEmpty()) {
        send(r.parent, "APPLIED", id, { { "digest", r.digest }, { "proofs", r.proofs } });
    } else {
        m_status = QStringLiteral("本轮 %1 台 · 已确认 %2/%1").arg(r.members.size()).arg(r.confirmed.size());
        // 根按成员编号计数。每台远端成员的签名都通过核验后，确认数与清单人数相等，开始释放。
        if (r.confirmed.size() == r.members.size()) {
            r.phase = "release";
            release(id);
        }
    }
    emit changed();
}
void Topology::release(const QString &id) {
    auto &r = m_rounds[id];
    r.retryAt = now();
    // 只给尚未报 RELEASED 的子节点发释放通知，已确认的子树无需重复处理。
    for (const auto &child : r.children)
        if (!r.released.contains(child))
            send(child, "RELEASE", id, { { "digest", r.digest } });
    // 叶节点可直接答复。有子节点的设备等所有子树都答复后再向父节点报 RELEASED。
    if (r.released.size() == r.children.size()) {
        if (!r.parent.isEmpty())
            send(r.parent, "RELEASED", id, { { "digest", r.digest } });
        finish(id, true);
    }
}
void Topology::finish(const QString &id, bool ok) {
    auto r = m_rounds.take(id);
    m_finished[id] = now();
    // 缓存原父节点和清单摘要。释放答复途中丢失时，已收尾的子节点仍能识别重发请求。
    if (ok && !r.parent.isEmpty())
        m_releaseReplies[id] = QVariantMap { { "parent", r.parent }, { "digest", r.digest } };
    // 仅释放本轮号对应的信道占用。Transport 继续检查其他轮次、文件任务和两端常连策略。
    for (const auto &n : r.held) {
        m_net.release(n, id);
    }
    if (r.serial >= m_applied)
        m_status = ok ? QStringLiteral("探测完成 · %1 台已确认").arg(r.members.size())
                      : QStringLiteral("探测未完成 · 可重新探测");
    emit changed();
}

bool Topology::handle(const QString &peer, const QCborMap &frame) {
    if (frame.value(QStringLiteral("layer")).toString() == "indirectTrust") {
        m_trust->receive(peer, frame);
        return true;
    }
    if (frame.value(QStringLiteral("layer")).toString() != "topology")
        return false;
    auto m = frame.toVariantMap();
    // layer 已经标明是拓扑帧。范围不符时直接返回 true，调用者会结束本帧的分发。
    if (m.value("scope") != m_scope)
        return true;
    const auto op = m.value("op").toString(), id = m.value("round").toString();
    if (op == "DELTA") {
        auto from = m.value("id").toString();
        auto packet = m.value("pack").toMap();
        // 两端仅由 UUID 较小的一方合并触发补同步。收到探测邀请时取消本地延迟触发。
        if (from == peer && m.value("sync").toBool() && m_rounds.isEmpty() && m_net.identity().id() < peer
            && (!m_members.contains(peer) || m_lastDigest != m.value("digest").toByteArray()))
            m_autoProbe.start(1600);
        // 未知来源由发现树建立。单个变更通告只能更新邻居或当前图中已有的来源。
        if (from != peer && !m_members.contains(from))
            return true;
        // learn() 只接纳更高的来源版本。重复收到的通告不会沿环路再次传播。
        if (learn(from, packet)) {
            save();
            for (const auto &n : m_net.onlinePeers())
                if (n != peer)
                    send(n, op, { }, { { "id", from }, { "pack", packet } });
            emit changed();
        }
        return true;
    }
    if (QUuid(id).isNull())
        return true;
    if (op == "EXPLORE") {
        // 第一次邀请决定父节点。环路中从另一条边遇到同一轮次，向那位邻居返回 SEEN。
        if (m_rounds.contains(id)) {
            const auto &r = m_rounds[id];
            if (r.parent != peer)
                send(peer, "SEEN", id);
            // 父节点重复邀请且本机已有子树报告时，重发原报告，便于父节点收齐分支。
            else if (r.phase == "reported")
                send(peer, "REPORT", id, { { "members", r.members } });
        } else if (m_finished.contains(id))
            send(peer, "SEEN", id);
        else if (m_rounds.size() < 8)
            start(id, peer);
        return true;
    }
    // 轮次已收尾时，只给当时的父节点补发匹配摘要的 RELEASED。
    if (!m_rounds.contains(id)) {
        const auto done = m_releaseReplies.value(id).toMap();
        if (op == "RELEASE" && !done.isEmpty() && done.value("parent") == peer
            && done.value("digest") == m.value("digest"))
            send(peer, "RELEASED", id, { { "digest", done.value("digest") } });
        return true;
    }
    auto &r = m_rounds[id];
    // 发现阶段只接受确实邀请过且尚在等待的邻居来报结果。
    if (r.phase == "discover" && r.invited.contains(peer) && r.pending.contains(peer)
        && (op == "SEEN" || op == "REPORT")) {
        if (op == "REPORT") {
            // 子树报告必须包括报告者本人。先限制条目数，再把设备编号和签名包合入本地成员表。
            auto members = m.value("members").toMap();
            if (!members.contains(peer) || members.size() + r.members.size() > 96) {
                finish(id, false);
                return true;
            }
            r.children.insert(peer);
            for (auto it = members.begin(); it != members.end(); ++it)
                r.members.insert(it.key(), it.value());
        }
        // SEEN 或 REPORT 都能结束该邻居的等待。只有 REPORT 把邻居登记成分发树的子节点。
        r.pending.remove(peer);
        advance(id);
    } else if (op == "MAP" && peer == r.parent && (r.phase == "reported" || r.phase == "map")) {
        // MAP 只能由本轮父节点下发。核对清单包含本机，再按收到的完整成员表重算摘要。
        auto members = m.value("members").toMap();
        auto digest = m.value("digest").toByteArray();
        if (!members.contains(m_net.identity().id()) || members.size() > 96
            || digest != QCryptographicHash::hash(encode(members), QCryptographicHash::Sha256))
            return true;
        if (r.phase == "reported") {
            r.members = members;
            r.digest = digest;
            apply(id);
        } else if (r.digest == digest) {
            // 重复收到同摘要 MAP 时，继续分发并补报已有签名，无需再次应用清单。
            sendMap(id);
            acknowledge(id);
        }
    } else if (op == "APPLIED" && r.children.contains(peer) && r.phase == "map"
        && r.digest == m.value("digest").toByteArray()) {
        // 这里只接受当前子节点送来的、与本轮清单摘要一致的 APPLIED。一个包可带多个成员的签名。
        const auto proofs = m.value("proofs").toMap();
        for (auto it = proofs.begin(); it != proofs.end(); ++it) {
            const auto n = it.key();
            // 先排除已计数及非本轮成员，再取该成员在已验清单中的证书。
            if (r.confirmed.contains(n) || !r.members.contains(n))
                continue;
            const auto cert = r.members.value(n).toMap().value("cert").toByteArray();
            // 按成员自己应该签的四项字段重建原文。验证通过才保留签名并把成员编号加入 confirmed。
            if (Identity::verify(cert, proof(m_scope, id, r.digest, n), it.value().toByteArray())) {
                r.proofs[n] = it.value();
                r.confirmed.insert(n);
            }
        }
        acknowledge(id);
    } else if (op == "RELEASE" && peer == r.parent && r.digest == m.value("digest").toByteArray()
        && (r.phase == "map" || r.phase == "release")) {
        // 父节点发来的同摘要 RELEASE 开始本子树收尾。每个直接子节点的 RELEASED 只计一次。
        r.phase = "release";
        release(id);
    } else if (op == "RELEASED" && r.phase == "release" && r.children.contains(peer)
        && r.digest == m.value("digest").toByteArray()) {
        r.released.insert(peer);
        release(id);
    }
    return true;
}

QVariantMap Topology::known() const {
    QVariantMap result;
    // 撤销本机配对只隐藏历史记录。本轮经其他邻居核验的设备和边仍属于探测图。
    for (auto it = m_latest.begin(); it != m_latest.end(); ++it)
        if (m_members.contains(it.key()) || !m_net.isForgotten(it.key()))
            result[it.key()] = unpack(it.value().toMap());
    return result;
}
QVariantMap Topology::graph() const {
    auto nodes = known();
    QVariantMap graph;
    QSet<QString> allowed;
    // 图中保留本轮成员、本机和当前已连上的直邻。刚回连的邻居可在整轮补探测前进入视图。
    for (auto it = m_members.begin(); it != m_members.end(); ++it)
        allowed.insert(it.key());
    const auto self = m_net.identity().id();
    allowed.insert(self);
    for (const auto &n : m_net.onlinePeers())
        allowed.insert(n);
    for (const auto &id : allowed) {
        if (!nodes.contains(id))
            continue;
        auto body = nodes[id].toMap(), links = body.value("links").toMap();
        for (auto it = links.begin(); it != links.end();) {
            const QString n = it.key();
            const auto cert = m_latest.value(n).toMap().value("cert").toByteArray();
            const auto p = it.value().toMap();
            // 本机已经建立的直接 TLS 会话可更新本端观察。远端边依据来源快照中的 online 字段。
            bool online = p.value("online").toBool();
            if (id == self && m_net.isOnline(n))
                online = true;
            if (n == self && m_net.isOnline(id))
                online = true;
            // 只保留另一端也在可见集合、且记录指纹能与其最新证书对应的在线边。
            if (!nodes.contains(n) || !allowed.contains(n) || !online || cert.isEmpty()
                || p.value("fingerprint").toString() != Identity::fingerprintOf(cert))
                it = links.erase(it);
            else
                ++it;
        }
        body["links"] = links;
        body["fingerprint"] = Identity::fingerprintOf(m_latest.value(id).toMap().value("cert").toByteArray());
        graph[id] = body;
    }
    return graph;
}
