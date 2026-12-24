#include "IndirectTrust.h"
#include "../protocol/ProtocolClock.h"
#include "../protocol/wire.h"
#include "Topology.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQueue>
#include <QUuid>
#include <algorithm>
#include <utility>

namespace {
constexpr qint64 lifetime = 5 * 60 * 1000;
qint64 now() { return ProtocolClock::utcMs(); }
QString nonce() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
bool fail(QString *error, const QString &message) {
    if (error)
        *error = message;
    return false;
}
bool backwards(const QString &phase) { return phase == "challenge" || phase == "result"; }
QString detail(const QString &code) {
    if (code == "requesting")
        return QStringLiteral("已请求交换身份卡，等待对端确认");
    if (code == "pending")
        return QStringLiteral("等待本机确认身份卡交换");
    if (code == "trusted")
        return QStringLiteral("本机已信任对端，尚未确认双方互信");
    if (code == "shared")
        return QStringLiteral("已向指定设备提供本机身份卡");
    if (code == "mutual")
        return QStringLiteral("双方已固定对方的终端公钥");
    if (code == "declined")
        return QStringLiteral("身份卡交换已拒绝");
    if (code == "expired")
        return QStringLiteral("身份卡交换已过期，可重新请求");
    return QStringLiteral("当前没有可用的身份卡交换路径");
}
}

void IndirectTrust::syncGraph() {
    if (!m_dirty)
        return;
    m_graph = m_top.graph();
    // 已认证直邻负责实际 TLS 可达性。跨多跳的签名邻边独立核对双方公钥；
    // 中继不要求每台旁观设备对远端某一次上线事件取得完全同步的观察。
    m_verifiedLinks.clear();
    const auto records = m_top.known();
    for (auto it = m_graph.cbegin(); it != m_graph.cend(); ++it) {
        const auto &id = it.key();
        const auto pin = it.value().toMap().value("fingerprint").toString();
        const auto links = records.value(id).toMap().value("links").toMap();
        for (auto edge = links.cbegin(); edge != links.cend(); ++edge) {
            const auto peer = edge.key();
            const auto peerPin = m_graph.value(peer).toMap().value("fingerprint").toString();
            const auto back = records.value(peer).toMap().value("links").toMap().value(id).toMap();
            if (!pin.isEmpty() && !peerPin.isEmpty() && edge.value().toMap().value("fingerprint") == peerPin
                && back.value("fingerprint") == pin)
                m_verifiedLinks[id].append(peer);
        }
    }
    m_dirty = false;
}

QStringList IndirectTrust::route(const QString &target) const {
    const auto self = m_top.m_net.identity().id();
    if (target == self || !m_graph.contains(target) || m_top.m_net.isDirect(target))
        return { };
    // 探测图的邻边须两端相互固定公钥。控制消息不借用文件转发授权，也不拨到未配对终端。
    for (bool onlineOnly : { true, false }) {
        QQueue<QStringList> queue;
        queue.enqueue({ self });
        QSet<QString> seen { self };
        while (!queue.isEmpty()) {
            const auto path = queue.dequeue();
            if (path.size() >= 16)
                continue;
            const auto outgoing = m_graph.value(path.last()).toMap().value("links").toMap();
            for (const auto &next : m_verifiedLinks.value(path.last())) {
                if (seen.contains(next) || !m_top.m_net.permitsIdentity(next))
                    continue;
                if (onlineOnly
                    && (!outgoing.contains(next)
                        || !m_graph.value(next).toMap().value("links").toMap().contains(path.last())))
                    continue;
                if (next != target && m_graph.value(next).toMap().value("indirectTrustVersion").toInt() != 1)
                    continue;
                auto extended = path;
                extended.append(next);
                if (next == target)
                    return extended.size() >= 3 ? extended : QStringList { };
                seen.insert(next);
                queue.enqueue(extended);
            }
        }
    }
    return { };
}

bool IndirectTrust::validPath(const Exchange &e) const {
    if (e.path.size() < 3 || e.path.size() > 16 || e.expires <= now()
        || QSet<QString>(e.path.begin(), e.path.end()).size() != e.path.size())
        return false;
    const auto &net = m_top.m_net;
    const int pos = e.path.indexOf(net.identity().id());
    if (pos < 0 || e.firstPin.isEmpty() || e.lastPin.isEmpty()
        || m_graph.value(e.path.first()).toMap().value("fingerprint") != e.firstPin
        || m_graph.value(e.path.last()).toMap().value("fingerprint") != e.lastPin)
        return false;
    for (int i = 0; i < e.path.size(); ++i) {
        const auto &id = e.path[i];
        if (!net.permitsIdentity(id))
            return false;
        if (i && !m_verifiedLinks.value(id).contains(e.path[i - 1]))
            return false;
    }
    // 与本机相邻的每一跳都必须仍是本范围获准的直接通道；端点在配置变为直邻后退出此流程。
    const auto direct = net.neighbors();
    return (pos == 0 || direct.contains(e.path[pos - 1]))
        && (pos + 1 == e.path.size() || direct.contains(e.path[pos + 1]))
        && (pos != 0 || !net.isDirect(e.path.last()))
        && (pos + 1 != e.path.size() || !net.isDirect(e.path.first()));
}

QString IndirectTrust::localCard() const {
    // 不发布监听地址、端口、邀请令牌。本机授予这张卡的对象、事务与有效期受外层签名约束。
    auto data = QJsonDocument::fromJson(m_top.m_net.card(m_top.m_config.value("name").toString()).toUtf8())
                    .object();
    data.remove("host");
    data.remove("port");
    return QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact));
}
bool IndirectTrust::matchesCard(const QString &card, const QString &peer, const QString &fingerprint) const {
    QString error;
    const auto data = Transport::inspectCard(card, &error);
    return !data.isEmpty() && data.value("id") == peer && data.value("scope") == m_top.m_scope
        && data.value("fingerprint") == fingerprint && m_top.m_net.permitsIdentity(peer);
}
bool IndirectTrust::pin(
    const QString &card, const QString &peer, const QString &fingerprint, QString *error) {
    if (!matchesCard(card, peer, fingerprint))
        return fail(error, QStringLiteral("身份卡与本轮核验的公钥不一致"));
    const auto known = m_top.m_net.trustedCertificate(peer);
    if (!known.isEmpty())
        return Identity::fingerprintOf(known) == fingerprint
            || fail(error, QStringLiteral("已有设备的固定公钥与身份卡不一致"));
    return m_top.m_net.importCard(card, false, error);
}
void IndirectTrust::update(const QString &peer, const QString &code, qint64 expires) {
    QVariantMap row { { "code", code }, { "detail", detail(code) }, { "expires", expires } };
    if (m_status.value(peer).toMap() == row)
        return;
    m_status[peer] = row;
    emit m_top.changed();
}
QVariantMap IndirectTrust::status() const {
    QVariantMap out;
    for (auto it = m_status.begin(); it != m_status.end(); ++it)
        if (m_top.m_net.permitsIdentity(it.key()))
            out.insert(it.key(), it.value());
    return out;
}
QVariantList IndirectTrust::requests() const {
    QVariantList out;
    for (const auto &e : m_in) {
        if (!e.awaitingApproval || !validPath(e))
            continue;
        out.append(QVariantMap { { "requestId", e.id }, { "peerId", e.path.first() },
            { "name", m_graph.value(e.path.first()).toMap().value("name") }, { "fingerprint", e.firstPin },
            { "localFingerprint", e.lastPin }, { "expires", e.expires } });
    }
    return out;
}

bool IndirectTrust::submit(const Exchange &e, const QCborMap &frame, const QString &next, bool autoGrant) {
    if (!validPath(e))
        return false;
    if (m_top.m_net.send(next, frame))
        return true;
    if (m_queue.size() >= 128)
        return false;
    // 已配置的按需直邻可能已释放空闲信道。用短时占用唤醒它，并在实际发送前重新检查权限。
    const auto token = QString::fromLatin1(frame.value(QStringLiteral("sig")).toByteArray().toHex());
    m_top.m_net.hold(next, token);
    m_queue.append({ e, frame, next, qMin(e.expires, now() + 10000), autoGrant });
    return true;
}
bool IndirectTrust::transmit(const Exchange &e, const QString &phase, const QVariantMap &fields) {
    QVariantMap body = fields;
    body.insert("protocol", "LinkDesk/indirect-trust/1");
    body.insert("phase", phase);
    body.insert("scope", m_top.m_scope);
    body.insert("path", e.path);
    body.insert("firstPin", e.firstPin);
    body.insert("lastPin", e.lastPin);
    body.insert("id", e.id);
    // 重发使用不同签名原文，沿途仍按原文去重；端点用事务和双向挑战保障幂等。
    body.insert("transmission", nonce());
    body.insert("expires", e.expires);
    body.insert("challenge", e.challenge);
    body.insert("manual", e.manual);
    const auto raw = QCborMap::fromVariantMap(body).toCborValue().toCbor();
    const auto sig = m_top.m_net.identity().sign(raw);
    if (sig.isEmpty())
        return false;
    const bool autoGrant
        = fields.contains("card") && ((phase == "offer" && !e.manual) || (phase == "result" && !e.approved));
    return submit(e,
        QCborMap::fromVariantMap({ { "layer", "indirectTrust" }, { "body", raw }, { "sig", sig } }),
        backwards(phase) ? e.path[e.path.size() - 2] : e.path[1], autoGrant);
}
bool IndirectTrust::sendOffer(const Exchange &e) {
    const bool grant = e.manual || m_top.m_config.value("allowIndirectTrust").toBool();
    return transmit(e, "offer", grant ? QVariantMap { { "card", localCard() } } : QVariantMap { });
}
void IndirectTrust::retry(const QString &id, qint64 time) {
    auto it = m_out.find(id);
    if (it == m_out.end())
        return;
    if (it->remoteWaiting) {
        if (time - it->lastStep >= 15000) {
            it->lastStep = time;
            sendOffer(it.value()); // 同一事务查回人工决定，不重开审批窗口也不延长截止时间。
        }
        return;
    }
    if (time - it->lastStep < qMin(15000, 4000 + it->retries * 1500))
        return;
    it->lastStep = time;
    ++it->retries;
    const auto peer = it->path.last();
    const auto path = route(peer);
    if (path.isEmpty() || m_graph.value(peer).toMap().value("fingerprint") != it->lastPin)
        return;
    if (path != it->path) {
        auto replacement = it.value();
        replacement.id = nonce();
        replacement.challenge.clear();
        replacement.path = path;
        m_out.erase(it);
        it = m_out.insert(replacement.id, replacement);
    }
    // 丢失 offer/result 时优先沿同一事务重发。周期性索取新挑战也能恢复对端进程重启。
    if (it->challenge.isEmpty() || it->retries % 3 == 0) {
        it->challenge.clear();
        transmit(it.value(), "ask");
    } else
        sendOffer(it.value());
}
bool IndirectTrust::request(const QString &id, bool manual, QString *error) {
    syncGraph();
    const auto path = route(id);
    if (path.isEmpty())
        return fail(error, detail("unavailable"));
    if (m_graph.value(id).toMap().value("indirectTrustVersion").toInt() != 1)
        return fail(error, QStringLiteral("对端版本不支持间接交换身份卡"));
    for (auto it = m_out.begin(); it != m_out.end(); ++it) {
        if (it->path.last() != id || it->expires <= now())
            continue;
        if (!manual || (it->manual && it->expires - lifetime + 3000 > now()))
            return true;
        m_out.erase(it); // 可重新发起尚未完成的单向交换，连续点按合并为一次请求。
        break;
    }
    if (m_out.size() >= 96)
        return fail(error, QStringLiteral("身份卡交换请求过多，请稍后重试"));
    Exchange e;
    e.path = path;
    e.firstPin = m_top.m_net.identity().fingerprint();
    e.lastPin = m_graph.value(id).toMap().value("fingerprint").toString();
    e.id = nonce();
    e.expires = now() + lifetime;
    e.lastStep = now();
    e.manual = manual;
    if (!transmit(e, "ask"))
        return fail(error, detail("unavailable"));
    m_out.insert(e.id, e);
    update(id, "requesting", e.expires);
    return true;
}

bool IndirectTrust::respond(Exchange &e, bool grant, bool waiting) {
    const auto peer = e.path.first();
    const bool pinned = !m_top.m_net.trustedCertificate(peer).isEmpty();
    QVariantMap fields { { "pinned", pinned }, { "waiting", waiting } };
    if (grant)
        fields.insert("card", localCard());
    if (!transmit(e, "result", fields)) {
        e.awaitingApproval = e.manual;
        update(peer, "unavailable", e.expires);
        return false;
    }
    e.shared |= grant;
    e.lastStep = now();
    e.awaitingApproval = waiting;
    QString code = grant ? "shared" : "declined";
    if (pinned)
        code = e.remotePinned ? "mutual" : "trusted";
    update(peer, waiting ? QStringLiteral("pending") : code, e.expires);
    return true;
}
void IndirectTrust::offer(Exchange &e, const QVariantMap &body) {
    const auto peer = e.path.first();
    const auto card = body.value("card").toString();
    if ((!card.isEmpty() && !matchesCard(card, peer, e.firstPin)) || (e.manual && card.isEmpty()))
        return;
    e.remoteCard = card;
    e.receivedOffer = true;
    // 同时点名请求同一终端已表达本人的双向同意。其余情况分别判断提供本机卡及固定对端卡。
    bool selected = false;
    for (const auto &out : std::as_const(m_out))
        if (out.manual && out.expires > now() && out.path.last() == peer && out.lastPin == e.firstPin)
            selected = true;
    e.approved |= selected;
    const bool grant = e.approved || m_top.m_config.value("allowIndirectTrust").toBool();
    if (!card.isEmpty() && (selected || m_top.m_config.value("trustAllIndirect").toBool())) {
        QString error;
        if (!pin(card, peer, e.firstPin, &error)) {
            emit m_top.issue(error);
            return;
        }
    }
    // 只有用户主动发起的交换才提示审批。自动索卡不向其他设备批量弹窗。
    const bool waiting
        = e.manual && (!grant || (!card.isEmpty() && m_top.m_net.trustedCertificate(peer).isEmpty()));
    respond(e, grant, waiting);
}
void IndirectTrust::result(Exchange &e, const QVariantMap &body) {
    const auto peer = e.path.last();
    const auto card = body.value("card").toString();
    const bool waiting = body.value("waiting").toBool();
    if (!card.isEmpty()) {
        QString error;
        if ((!e.manual && !m_top.m_config.value("trustAllIndirect").toBool())
            || !pin(card, peer, e.lastPin, &error)) {
            if (!error.isEmpty())
                emit m_top.issue(error);
            return;
        }
        e.shared = true;
    }
    const bool localPin = !m_top.m_net.trustedCertificate(peer).isEmpty();
    e.remoteWaiting = waiting;
    e.lastStep = now();
    const bool both = localPin && body.value("pinned").toBool();
    if (localPin && !card.isEmpty())
        transmit(e, "ack", { { "pinned", true } });
    update(peer, both ? "mutual" : localPin ? "trusted" : waiting ? "requesting" : "declined", e.expires);
    if (!waiting)
        m_out.remove(e.id);
}
bool IndirectTrust::answer(const QString &id, bool allow, QString *error) {
    syncGraph();
    auto it = m_in.find(id);
    if (it == m_in.end() || !it->awaitingApproval || !validPath(it.value()))
        return fail(error, QStringLiteral("身份卡申请已失效，请对端重新请求"));
    auto &e = it.value();
    const auto peer = e.path.first();
    if (allow && !e.remoteCard.isEmpty() && !pin(e.remoteCard, peer, e.firstPin, error))
        return false;
    e.approved = allow;
    e.declined = !allow;
    if (!respond(e, allow, false))
        return fail(error, detail("unavailable"));
    emit m_top.changed();
    return true;
}

void IndirectTrust::receive(const QString &neighbor, const QCborMap &frame) {
    const auto raw = frame.value(QStringLiteral("body")).toByteArray();
    const auto sig = frame.value(QStringLiteral("sig")).toByteArray();
    QCborMap decoded;
    if (!m_top.m_net.isOnline(neighbor) || raw.size() > 12000 || sig.size() > 160
        || !wire::decodeMap(raw, &decoded))
        return;
    const auto body = decoded.toVariantMap();
    const auto phase = body.value("phase").toString();
    if (body.value("protocol") != "LinkDesk/indirect-trust/1" || body.value("scope") != m_top.m_scope
        || (phase != "ask" && phase != "challenge" && phase != "offer" && phase != "result"
            && phase != "ack"))
        return;
    Exchange e;
    e.id = body.value("id").toString();
    e.path = body.value("path").toStringList();
    e.firstPin = body.value("firstPin").toString();
    e.lastPin = body.value("lastPin").toString();
    e.expires = body.value("expires").toLongLong();
    e.manual = body.value("manual").toBool();
    e.challenge = body.value("challenge").toString();
    syncGraph();
    if (QUuid(e.id).isNull() || e.expires > now() + lifetime + 15000 || !validPath(e)
        || (phase == "ask" ? !e.challenge.isEmpty() : QUuid(e.challenge).isNull()))
        return;
    const int step = backwards(phase) ? -1 : 1;
    const int pos = e.path.indexOf(m_top.m_net.identity().id());
    if (e.path.value(pos - step) != neighbor)
        return;
    const auto signer = backwards(phase) ? e.path.last() : e.path.first();
    const auto cert = m_top.m_latest.value(signer).toMap().value("cert").toByteArray();
    // 对重放按已核验过的原文字节去重。中继不能修改目标、完整路径、任一公钥指纹或批准内容。
    const auto digest = QCryptographicHash::hash(raw, QCryptographicHash::Sha256);
    if (m_seen.contains(digest) || m_seen.size() >= 8192 || !Identity::verify(cert, raw, sig))
        return;
    m_seen.insert(digest, e.expires);
    const auto next = e.path.value(pos + step);
    if (!next.isEmpty()) {
        submit(e, frame, next);
        return;
    }
    if (phase == "ask") {
        auto prior = m_in.find(e.id);
        if (prior != m_in.end()) {
            if (prior->path == e.path && prior->firstPin == e.firstPin && prior->lastPin == e.lastPin
                && prior->manual == e.manual && prior->expires == e.expires)
                transmit(prior.value(), "challenge");
            return;
        }
        if (m_in.size() >= 128)
            return;
        int count = 0;
        for (const auto &prior : std::as_const(m_in))
            if (prior.path.first() == signer && prior.expires > now() && ++count >= 4)
                return;
        // 首次签名请求本身不能触发固定或回卡。由本机产生全新挑战，重启前录下的申请不能授权。
        e.challenge = nonce();
        e.lastStep = now();
        if (transmit(e, "challenge"))
            m_in.insert(e.id, e);
        return;
    }
    auto &table = backwards(phase) ? m_out : m_in;
    auto it = table.find(e.id);
    if (it == table.end())
        return;
    auto &active = it.value();
    if (active.path != e.path || active.firstPin != e.firstPin || active.lastPin != e.lastPin
        || active.manual != e.manual || active.expires != e.expires)
        return;
    if (phase == "challenge") {
        if ((!active.challenge.isEmpty() && active.challenge != e.challenge)
            || (!active.manual && !m_top.m_config.value("trustAllIndirect").toBool()))
            return;
        active.challenge = e.challenge;
        active.lastStep = now();
        sendOffer(active);
        return;
    }
    if (active.challenge.isEmpty() || active.challenge != e.challenge)
        return;
    if (phase == "offer" && !active.receivedOffer) {
        offer(active, body);
        if (active.receivedOffer)
            for (const auto &id : m_in.keys())
                if (id != e.id && m_in.value(id).path.first() == signer)
                    m_in.remove(id);
    } else if (phase == "offer" && active.receivedOffer) {
        // 仅重答同一活事务的已核验内容。既有拒绝不能变成新的授权或审批弹窗。
        if (active.declined)
            respond(active, false, false);
        else if (body.value("card").toString() == active.remoteCard)
            offer(active, body);
    } else if (phase == "result")
        result(active, body);
    else if (phase == "ack" && active.receivedOffer && active.shared && body.value("pinned").toBool()) {
        active.remotePinned = true;
        if (!m_top.m_net.trustedCertificate(signer).isEmpty())
            update(signer, "mutual", active.expires);
        if (!active.awaitingApproval)
            m_in.erase(it);
    }
}

void IndirectTrust::tick() {
    const qint64 time = now();
    const bool changed = std::exchange(m_review, false);
    syncGraph();
    for (auto it = m_seen.begin(); it != m_seen.end();)
        if (it.value() <= time)
            it = m_seen.erase(it);
        else
            ++it;
    for (auto it = m_queue.begin(); it != m_queue.end();) {
        if (it->expires > time && (!it->autoGrant || m_top.m_config.value("allowIndirectTrust").toBool())
            && validPath(it->exchange) && !m_top.m_net.send(it->next, it->frame)) {
            ++it;
            continue;
        }
        const auto token = QString::fromLatin1(it->frame.value(QStringLiteral("sig")).toByteArray().toHex());
        m_top.m_net.release(it->next, token);
        it = m_queue.erase(it);
    }
    for (auto *table : { &m_in, &m_out }) {
        for (auto it = table->begin(); it != table->end();) {
            const auto &e = it.value();
            const auto peer = table == &m_in ? e.path.first() : e.path.last();
            const bool forbidden = std::any_of(e.path.cbegin(), e.path.cend(),
                [this](const QString &id) { return !m_top.m_net.permitsIdentity(id); });
            // 尚未证明持有密钥的入站挑战只短期占用槽位。连续丢包不会耗尽同一来源的四个位置五分钟。
            const bool unanswered = table == &m_in && !e.receivedOffer && time - e.lastStep >= 20000;
            if (e.expires <= time || forbidden || unanswered
                || (table == &m_out && !e.manual && !m_top.m_config.value("trustAllIndirect").toBool())) {
                const auto row = m_status.value(peer).toMap();
                const bool waiting = row.value("code") == "requesting" || row.value("code") == "pending";
                if (forbidden)
                    m_status.remove(peer);
                else if (waiting && row.value("expires") == e.expires)
                    update(peer, unanswered ? "unavailable" : "expired", e.expires);
                it = table->erase(it);
                emit m_top.changed();
            } else
                ++it;
        }
    }
    for (const auto &id : m_out.keys())
        retry(id, time);
    // 对端已收到“等待人工审批”后会静候。补发本机最终决定，确保丢失批准/拒绝回复时也能收尾。
    for (auto &e : m_in) {
        if (!e.awaitingApproval && !e.remotePinned && (e.approved || e.declined) && e.retries < 3
            && time - e.lastStep >= 6000 && validPath(e)) {
            ++e.retries;
            respond(e, e.approved, false);
        }
    }
    if (changed) {
        for (const auto &peer : m_status.keys()) {
            if (!m_top.m_net.permitsIdentity(peer)
                || (!m_graph.contains(peer)
                    && m_status.value(peer).toMap().value("expires").toLongLong() + lifetime < time))
                m_status.remove(peer);
        }
        for (auto it = m_retryAfter.begin(); it != m_retryAfter.end();)
            if (!m_graph.contains(it.key()))
                it = m_retryAfter.erase(it);
            else
                ++it;
        // 修改全局策略时同步处理已有待审卡，不必要求对方重新发送。
        for (auto &e : m_in) {
            if (!e.awaitingApproval || !validPath(e))
                continue;
            const bool pinNow = !e.remoteCard.isEmpty() && m_top.m_config.value("trustAllIndirect").toBool()
                && m_top.m_net.trustedCertificate(e.path.first()).isEmpty();
            const bool grantNow = !e.shared && m_top.m_config.value("allowIndirectTrust").toBool();
            if (pinNow || grantNow)
                offer(e, { { "card", e.remoteCard } });
        }
    }
    if (!m_top.m_config.value("trustAllIndirect").toBool()) {
        m_retryAfter.clear();
        return;
    }
    if (!changed && time < m_nextScan)
        return;
    m_nextScan = time + 5000;
    // 已发现及随后加入的成员都参加扫描。对方明确允许自动提供卡才静默索取，离线后限频重试。
    const auto observed = m_graph; // 发起请求会触发界面刷新，下一次取图时仍可安全遍历这份快照。
    for (auto it = observed.cbegin(); it != observed.cend() && m_out.size() < 8; ++it) {
        const auto &peer = it.key();
        if (!it.value().toMap().value("allowIndirectTrust").toBool() || !m_top.m_net.permitsIdentity(peer)
            || !m_top.m_net.trustedCertificate(peer).isEmpty() || m_retryAfter.value(peer) > time)
            continue;
        const bool started = request(peer, false, nullptr);
        m_retryAfter[peer] = time + (started ? 30000 : 5000);
    }
}
