// 从一份待投递单项建立临时路径。两端负责业务帧，中间设备只根据签名路由声明转发 TLS 密文。
#include "Router.h"
#include "../protocol/wire.h"
#include <QCborArray>
#include <QRandomGenerator>
#include <QUuid>
#include <QtEndian>
#include <limits>

namespace {
// 同一附件可能发往多台设备，按对端 UUID 和单项 ID 一起查找传输流。
QString key(const QString &peer, const QString &item) { return peer + "/" + item; }
// 正向操作由原始发件人发起，进度和回执等响应沿原路径返回。
bool forward(const QString &op) {
    return op == "OFFER" || op == "DATA" || op == "FINISH" || op == "CANCEL" || op == "STOP_MESSAGE";
}
QVariantMap localLink(const QVariantMap &graph, const QString &from, const QString &to) {
    return graph.value(from).toMap().value("links").toMap().value(to).toMap();
}
}
Router::Router(Transport &net, Topology &top, TransferService &transfer, QString scope, QObject *parent)
    : QObject(parent)
    , m_net(net)
    , m_top(top)
    , m_transfer(transfer)
    , m_scope(scope)
    , m_self(net.identity().id()) {
    connect(&net, &Transport::received, this, &Router::receive);
    connect(&top, &Topology::changed, this, &Router::configureGraph);
    connect(&net, &Transport::lost, this, [this](const QString &id) {
        // 只关闭经过该邻居的活动流，其他路径仍可继续传输。
        for (const auto &s : m_active.values())
            if (s->path.value(s->pos - 1) == id || s->path.value(s->pos + 1) == id)
                close(s, QStringLiteral("邻居已断开"), id);
    });
    // 套接字恢复可写后，在下一次事件循环继续排队的帧，避免嵌套进入 drain。
    connect(&net, &Transport::writable, this, [this] { drain(); }, Qt::QueuedConnection);
    connect(&transfer, &TransferService::outgoing, this, &Router::sendFrame);
    m_clock.start();
    m_timer.setTimerType(Qt::PreciseTimer);
    m_timer.setInterval(250);
    connect(&m_timer, &QTimer::timeout, this, &Router::tick);
    m_timer.start();
    configureGraph();
}
void Router::configureGraph() {
    auto previous = m_graph;
    m_graph = m_top.graph();
    // 已撤销配对的节点仍能被探测。选路前排除它，避免优先选中不可用的中继而漏掉备用路径。
    m_graph.removeIf([this](QVariantMap::iterator it) { return m_net.isForgotten(it.key()); });
    if (previous == m_graph)
        return;
    for (const auto &s : m_active.values()) {
        QString why;
        // 节点或授权变动后先检查正在使用的流，已失效的路径当场关闭。
        if (!eligible(s, &why)) {
            close(s, why);
            continue;
        }
        if (s->pos + 1 >= s->path.size())
            continue;
        const auto n = s->path[s->pos + 1];
        auto rate = [&](const QVariantMap &graph) {
            return Routes::permission(
                localLink(graph, m_self, n), localLink(graph, n, m_self), s->kind, s->bytes)
                .rate;
        };
        // 下一跳限速改变时重建流，新流按新速率从接收端已确认位置续传。
        if (rate(previous) != rate(m_graph))
            close(s, QStringLiteral("限速已更新，按已确认位置恢复"));
    }
}
void Router::configure(const QVariantMap &rules) {
    m_rules = rules;
    configureGraph();
    for (const auto &s : m_active.values()) {
        QString why;
        if (!eligible(s, &why)) {
            close(s, why);
            continue;
        }
        // 目标路径规则属于发件方，只在路径起点检查中间节点的实际顺序。
        if (s->pos == 0) {
            const auto r = m_rules.value(s->path.last()).toMap();
            auto via = s->path.mid(1, s->path.size() - 2);
            if ((r.value("directOnly").toBool() && !via.isEmpty())
                || (!r.value("required").toStringList().isEmpty()
                    && r.value("required").toStringList() != via))
                close(s, QStringLiteral("目标路径规则已更新"));
        }
    }
}
bool Router::trusted(const QString &peer) const {
    return m_net.permitsIdentity(peer) && !m_net.trustedCertificate(peer).isEmpty();
}
bool Router::eligible(const Session &s, QString *why) const {
    const auto &path = s->path;
    int pos = s->pos;
    // 删除远端中继也须撤回经过它的已有流，即使本机连接的第一跳仍可用。
    if (std::any_of(path.cbegin(), path.cend(), [this](const QString &id) { return m_net.isForgotten(id); })) {
        *why = QStringLiteral("本范围访问规则已拒绝该端点");
        return false;
    }
    // 本机范围的访问规则分别检查发件端与收件端，即使本机只承担中继也要满足。
    if ((path.first() != m_self && !m_net.permitsIdentity(path.first()))
        || (path.last() != m_self && !m_net.permitsIdentity(path.last()))) {
        *why = QStringLiteral("本范围访问规则已拒绝该端点");
        return false;
    }
    // 处在路径中间时，用原始发件人和最终收件人匹配本机的定向转发许可。
    if (pos != 0 && pos != path.size() - 1
        && !Routes::canForward(m_graph.value(m_self).toMap(), path.first(), path.last())) {
        *why = QStringLiteral("本机未授权此来源和目标间的转发");
        return false;
    }
    // 处在任一端时，还要能从本机的信任记录中取得另一端的证书。
    if ((pos == 0 && !trusted(path.last())) || (pos == path.size() - 1 && !trusted(path.first()))) {
        *why = QStringLiteral("需双方核对终端身份卡");
        return false;
    }
    // 每个节点只核对与自己相邻的一跳或两跳。其他边由沿途设备各自检查。
    for (int i = qMax(0, pos - 1); i <= qMin(pos, int(path.size() - 2)); ++i) {
        auto a = path[i], b = path[i + 1];
        const auto other = a == m_self ? b : a;
        // 快照可以比连接状态旧，转发前还要确认本机与邻居此刻在线。
        if (!m_net.isOnline(other)) {
            *why = QStringLiteral("等待邻居连接");
            return false;
        }
        // 边的发送方、接收方依数据方向确定。本机这一侧用最新配置，对侧读该邻居的图声明。
        auto out = a == m_self ? m_net.policy(b) : localLink(m_graph, a, b);
        auto in = b == m_self ? m_net.policy(a) : localLink(m_graph, b, a);
        if (a == m_self && !out.contains("allowSend"))
            out["allowSend"] = true;
        if (b == m_self && !in.contains("allowReceive"))
            in["allowReceive"] = true;
        // 用建路时声明的完整单项字节数检查限额，分块隧道不能降低这个数。
        auto edge = Routes::permission(out, in, s->kind, s->bytes);
        if (!edge.allowed) {
            *why = edge.reason;
            return false;
        }
    }
    return true;
}
void Router::attach(const Session &s) {
    s->opened = m_clock.elapsed();
    m_active[s->id] = s;
    const int n = s->pos;
    // 为当前流占用两侧相邻会话。按需连接要等引用它的业务释放后才能空闲断开。
    if (n > 0)
        m_net.hold(s->path[n - 1], s->id);
    if (n + 1 < s->path.size())
        m_net.hold(s->path[n + 1], s->id);
    // 只有终端按业务单项索引流。中继收到后续帧只需按流号 sid 转发。
    if (s->tls || s->direct)
        m_items[key(n == 0 ? s->path.last() : s->path.first(), s->item)] = s->id;
}
void Router::close(const Session &s, const QString &reason, const QString &skip, const QString &failedEdge) {
    // 先从活动表摘除。一条流从两侧同时关闭时，后到的通知直接返回。
    if (!s || !m_active.remove(s->id))
        return;
    QString edge = failedEdge;
    if (edge.isEmpty() && !skip.isEmpty()) {
        int i = s->path.indexOf(skip);
        if (i >= 0 && qAbs(i - s->pos) == 1)
            edge = s->path[qMin(i, s->pos)] + "/" + s->path[qMax(i, s->pos)];
    }
    const auto target = s->pos == 0 ? s->path.last() : s->path.first();
    auto k = key(target, s->item);
    // 原单项也许已经建立替代流，只在索引仍指向旧流时清除。
    if (m_items.value(k) == s->id)
        m_items.remove(k);
    for (const auto &n : { s->path.value(s->pos - 1), s->path.value(s->pos + 1) }) {
        if (n.isEmpty())
            continue;
        // 向另一侧传播关闭原因，不把 CLOSE 原路回送给通知者。
        if (n != skip)
            m_net.send(n,
                QCborMap { { "layer", "route" }, { "op", "CLOSE" }, { "sid", s->id }, { "why", reason },
                    { "edge", edge } });
        // 不论是否需要发 CLOSE，两侧邻居的按需连接占用都要释放。
        m_net.release(n, s->id);
    }
    if (s->pos == 0 && !reason.isEmpty()) {
        // 发件方把出错的有向边冷却六秒，让同一任务有机会选到备用路径。
        if (!edge.isEmpty())
            m_failed[edge] = m_clock.elapsed() + 6000;
        m_transfer.routeStatus(s->item, target, reason, s->path.join(" → "));
    }
}
void Router::send(const QString &target, const QCborMap &frame) {
    sendFrame(target, frame, -1);
}
void Router::sendFrame(const QString &target, const QCborMap &frame, qint64 dataBytes) {
    // 外部提交的帧没有传输层读到的块长，按帧内字节串计数。缺失字段和非字节串均为零。
    // 经旧式双参数信号送入的 DATA 也在此取实际长度，控制帧通常没有 data 字段。
    if (dataBytes < 0 || (dataBytes == 0 && frame.contains(QStringLiteral("data"))))
        dataBytes = frame.value(QStringLiteral("data")).toByteArray().size();
    const auto item = frame.value(QStringLiteral("item")).toString();
    const auto op = frame.value(QStringLiteral("op")).toString();
    // 已强删消息只在有可用通道时同步终态，离线时不因已隐藏的旧任务反复拨号。
    const bool syncWhenOnline = op == "STOP_MESSAGE" || (op == "CANCEL" && frame.value("terminal").toBool());
    const auto k = key(target, item);
    auto s = m_active.value(m_items.value(k));
    // 正向操作只能复用本机发起的流，反向回执则走收到单项时建立的流。
    if (s && s->pos != 0 && forward(op))
        s.clear();
    if (s) {
        if (s->waiting.size() < 6) {
            s->waiting.enqueue({ frame, dataBytes });
            pump(s);
        }
        return;
    }
    // 流已关闭时丢弃这次反向帧。发件方重试后，收件端会根据已保存的记录重新生成回执。
    if (!forward(op))
        return;
    if (!trusted(target)) {
        m_transfer.routeStatus(item, target, QStringLiteral("等待核对终端身份卡"), { });
        return;
    }
    auto kind = frame.value(QStringLiteral("kind")).toString();
    auto bytes = frame.value(QStringLiteral("size")).toInteger(-1);
    const auto rule = m_rules.value(target).toMap();
    QSet<QString> failed;
    for (auto it = m_failed.begin(); it != m_failed.end(); ++it)
        if (it.value() > m_clock.elapsed())
            failed.insert(it.key());
    // 用完整单项的类型、大小和该目标的规则选路，同时跳过尚在冷却期的边。
    auto selection = Routes::select(m_graph, m_self, target, kind, bytes, rule, failed);
    while (selection.path.size() > 1 && !m_net.isOnline(selection.path[1])) {
        const auto next = selection.path[1];
        // 先请求连接离线首跳，再暂时排除它，本次循环继续寻找已经在线的路线。
        if (!syncWhenOnline)
            m_net.connectPeer(next);
        failed.insert(m_self + "/" + next);
        selection = Routes::select(m_graph, m_self, target, kind, bytes, rule, failed);
    }
    if (selection.path.isEmpty()) {
        if (syncWhenOnline)
            return;
        // 仅向本地配置的可拨邻居请求会话；从远端快照学到的地址不进入拨号队列。
        const auto required = rule.value("required").toStringList();
        const auto neighbors = m_net.neighbors();
        for (const auto &n : neighbors) {
            if (rule.value("directOnly").toBool() && n != target)
                continue;
            // 指定必经中继时只拨链上的第一台设备，保留原任务等待该路径。
            if (!required.isEmpty() && required.first() != n)
                continue;
            if (!m_net.isOnline(n))
                m_net.connectPeer(n);
        }
        m_transfer.routeStatus(item, target, selection.reason, { });
        return;
    }
    s = Session::create();
    // 每次建路使用新的 sid，业务单项 ID 继续沿用，以便接收端续传或重放回执。
    s->id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    s->item = item;
    s->kind = kind;
    s->activity = m_clock.elapsed();
    s->bytes = bytes;
    s->path = selection.path;
    s->reason = selection.reason;
    // 不限速的直连复用邻居 TLS。限速直连和多跳都走内层 TLS，便于按链路额度切分密文字节流。
    s->direct = s->path.size() == 2
        && !Routes::permission(
            localLink(m_graph, m_self, target), localLink(m_graph, target, m_self), kind, bytes)
                .rate;
    QString why;
    if (!s->direct) {
        s->tls = std::make_unique<TlsTunnel>();
        // 内层 TLS 客户端固定最终收件人的证书，沿途每一跳各自还有邻居 TLS。
        if (!s->tls->start(m_net.identity(), m_net.trustedCertificate(target), true, &why)) {
            m_transfer.routeStatus(item, target, why, { });
            return;
        }
    }
    // 签名正文写明范围、完整路径、单项类型、大小和截止时间，接入节点据此复核。
    // 单跳（包括限速隧道）按接收方的时钟签名。跨中继时各跳核验同一份 UTC 声明。
    const auto clock = s->path.size() == 2 ? m_net.outgoingClock(target)
                                           : ProtocolClock::Reference { { }, ProtocolClock::utcMs() };
    QCborMap request { { "sid", s->id }, { "scope", m_scope }, { "direct", s->direct },
        { "path", QCborArray::fromStringList(s->path) }, { "item", item }, { "kind", kind },
        { "size", bytes }, { "expires", clock.deadline() } };
    if (!clock.id.isEmpty())
        request.insert(QStringLiteral("clockId"), clock.id);
    auto body = request.toCborValue().toCbor();
    auto open = QCborMap { { "layer", "route" }, { "op", "OPEN" }, { "body", body },
        { "cert", m_net.identity().certificateDer() }, { "sig", m_net.identity().sign(body) } };
    // 先登记流并占用首跳，再排入第一条业务帧；pump 会等直连应答或 TLS 握手。
    attach(s);
    s->waiting.enqueue({ frame, dataBytes });
    m_transfer.routeStatus(item, target, selection.reason, s->path.join(" → "));
    if (!wire(s, s->path[1], open)) {
        close(s, QStringLiteral("邻居发送队列已满"));
        return;
    }
    pump(s);
}
void Router::open(const QString &peer, const QCborMap &frame) {
    const auto body = frame.value(QStringLiteral("body")).toByteArray();
    const auto cert = frame.value(QStringLiteral("cert")).toByteArray();
    // 先限制证书和签名正文长度，再从原始 CBOR 正文解析路径。
    if (body.size() > 8192 || cert.size() > 8192)
        return;
    QCborMap request;
    if (!wire::decodeMap(body, &request))
        return;
    auto m = request.toVariantMap();
    const auto path = m.value("path").toStringList();
    auto id = m.value("sid").toString();
    const auto pos = path.indexOf(m_self);
    // 本机应在路径中且上一跳正是来帧的邻居。流号、有效期、活跃数量和无环条件也在此检查。
    if (m.value("scope") != m_scope || QUuid(id).isNull() || m_seen.contains(id) || m_active.contains(id)
        || m_active.size() >= 128 || path.size() < 2 || path.size() > 6 || pos < 1 || path[pos - 1] != peer
        || QSet<QString>(path.begin(), path.end()).size() != path.size())
        return;
    // 签名必须来自路径首节点的证书，并覆盖刚才解析的原始字节。
    if (Identity::idFromCertificate(cert) != path.first()
        || !Identity::verify(cert, body, frame.value(QStringLiteral("sig")).toByteArray()))
        return;
    // 优先使用本机留存的证书；中继没有终端卡时，用图中记录的源设备公钥指纹比对。
    const auto expected = m_net.trustedCertificate(path.first());
    const auto pin = expected.isEmpty() ? m_graph.value(path.first()).toMap().value("fingerprint").toString()
                                        : Identity::fingerprintOf(expected);
    if (pin.isEmpty() || pin != Identity::fingerprintOf(cert))
        return;
    const auto clock = path.size() == 2 ? m_net.incomingClock(peer)
                                        : ProtocolClock::Reference { { }, ProtocolClock::utcMs() };
    if (!clock.accepts(m.value("clockId").toString(), request.value(QStringLiteral("expires")).toInteger(-1))) {
        m_net.send(peer, QCborMap { { "layer", "route" }, { "op", "CLOSE" }, { "sid", id },
            { "why", QStringLiteral("建连请求已过期或时钟不匹配，请检查路径上各设备的时间") } });
        return;
    }
    auto s = Session::create();
    s->id = id;
    s->item = m.value("item").toString();
    s->kind = m.value("kind").toString();
    s->bytes = m.value("size", -1).toLongLong();
    // 单项编号、类型和完整字节数会约束后续业务帧，建路时先校验。
    if (QUuid(s->item).isNull() || s->bytes < 0
        || !QStringList { "text", "image", "audio", "video", "file" }.contains(s->kind))
        return;
    s->pos = pos;
    s->path = path;
    s->activity = m_clock.elapsed();
    // 记住已出现的流号两分钟，路径关闭后重复的 OPEN 仍会被识别。
    m_seen[id] = s->activity + 120000;
    s->direct = m.value("direct").toBool();
    if (s->direct && path.size() != 2)
        return;
    QString why;
    // 本机有转发许可才会为这条路径拨下一跳；拨号尚未建立时，本轮仍可能退回 CLOSE。
    if (pos + 1 < path.size() && !m_net.isOnline(path[pos + 1])
        && Routes::canForward(m_graph.value(m_self).toMap(), path.first(), path.last()))
        m_net.connectPeer(path[pos + 1]);
    if (!eligible(s, &why)) {
        const auto edge
            = pos + 1 < path.size() ? path[pos] + "/" + path[pos + 1] : path[pos - 1] + "/" + path[pos];
        m_net.send(peer,
            QCborMap {
                { "layer", "route" }, { "op", "CLOSE" }, { "sid", id }, { "why", why }, { "edge", edge } });
        return;
    }
    // 到达收件端时按发件人和单项找到旧流，新的建路请求接手相同的业务。
    if (pos + 1 == path.size()) {
        auto old = m_active.value(m_items.value(key(path.first(), s->item)));
        if (old)
            close(old, QStringLiteral("终端重新建立传输"));
        if (!s->direct) {
            s->tls = std::make_unique<TlsTunnel>();
            // 最终收件人用服务端角色建立内层 TLS，并核对原始发件人的证书。
            if (!s->tls->start(m_net.identity(), expected, false, &why))
                return;
        }
    }
    attach(s);
    if (s->direct) {
        s->directReady = true;
        // 直连由接收端明确回 OPENED。中继则把原签名 OPEN 交给下一跳。
        wire(s, peer, QCborMap { { "layer", "route" }, { "op", "OPENED" }, { "sid", id } });
    } else if (!s->tls && !wire(s, path[pos + 1], frame))
        close(s, QStringLiteral("下一跳繁忙"));
}
bool Router::wire(
    const Session &s, const QString &n, const QCborMap &frame, qint64 cost, qint64 bufferedBytes) {
    // 本地构造数据帧时已有实际字节数。转发未计数的帧时仍须把两个位置的字节串都计入队列额度。
    const auto length = bufferedBytes >= 0
        ? bufferedBytes
        : frame.value(QStringLiteral("data")).toByteArray().size()
            + frame.value(QStringLiteral("payload")).toMap().value(QStringLiteral("data")).toByteArray().size();
    // length 计入排队内存。cost 只给该方向应当限速的字节计费，回执和控制帧可为零。
    if (m_buffered + length > 16 * 1024 * 1024 || m_queues[n].size() > 4096)
        return false;
    qint64 rate = 0;
    if (cost) {
        const auto edge = Routes::permission(
            localLink(m_graph, m_self, n), localLink(m_graph, n, m_self), s->kind, s->bytes);
        if (!edge.allowed)
            return false;
        rate = edge.rate;
    }
    // 限速时取约四分之一秒的数据量作切片，单片控制在 1 至 48 KiB 之间。
    const auto chunk = qBound(qint64(1024), rate / 4, qint64(48 * 1024));
    if (rate && length > chunk && frame.value(QStringLiteral("op")).toString() == "BYTES") {
        // 慢通道将 TLS 字节流切小，在不同文件之间轮流分配同一方向的发送额度。
        auto data = frame.value(QStringLiteral("data")).toByteArray();
        for (qsizetype at = 0; at < data.size(); at += chunk) {
            auto piece = frame;
            auto bytes = data.mid(at, chunk);
            piece.insert(QStringLiteral("data"), bytes);
            m_queues[n].enqueue({ s->id, n, piece, bytes.size(), rate, bytes.size() });
        }
    } else
        m_queues[n].enqueue({ s->id, n, frame, cost, rate, length });
    m_buffered += length;
    drain();
    return true;
}
void Router::drain() {
    // 各文件共用下一可写时刻，允许有限突发。按纳秒累计额度，避免将高速通道截为每毫秒一包。
    auto permitted = [this](const Packet &p) {
        if (!p.rate)
            return true;
        const auto burst
            = qMax(qBound(qint64(1024), p.rate / 4, qint64(48 * 1024)), qMin(qint64(1048576), p.rate / 10));
        const auto stamp = m_clock.nsecsElapsed();
        // 比较发完这片后的记账时刻与允许的突发上界；一次判断只借用额度，实际发出才扣。
        return qMax(stamp, m_creditAt.value(p.peer)) + p.cost * 1000000000 / p.rate
            <= stamp + burst * 1000000000 / p.rate;
    };
    for (auto it = m_queues.begin(); it != m_queues.end(); ++it) {
        auto &queue = it.value();
        while (!queue.isEmpty()) {
            qsizetype next = 0;
            if (queue.size() > 1) {
                const auto last = m_lastWriter.value(it.key());
                QSet<QString> visited;
                qsizetype fallback = -1;
                next = -1;
                for (qsizetype i = 0; i < queue.size(); ++i) {
                    const auto &candidate = queue.at(i);
                    // 已关闭流的排队项也可取出，外层循环会直接回收它占用的缓冲。
                    if (!m_active.contains(candidate.stream)) {
                        next = i;
                        break;
                    }
                    if (visited.contains(candidate.stream))
                        continue;
                    visited.insert(candidate.stream); // 同一 TLS 流的字节必须保持原顺序。
                    if (!permitted(candidate))
                        continue;
                    // 能换流时优先给另一个单项发，自己是唯一可写流时可用 fallback 继续。
                    if (candidate.stream != last || !candidate.cost) {
                        next = i;
                        break;
                    }
                    if (fallback < 0)
                        fallback = i;
                }
                if (next < 0)
                    next = fallback;
                if (next < 0)
                    break;
            }
            const auto &p = queue.at(next);
            if (m_active.contains(p.stream)) {
                if (!permitted(p))
                    break;
                // 套接字写队列满时保留原帧和限速额度，等下次 writable 或计时器再试。
                if (!m_net.send(p.peer, p.frame))
                    break;
                if (p.rate)
                    // 按纳秒向上取整累加到该邻居的同方向总账，多个文件共享这个发送时刻。
                    m_creditAt[p.peer] = qMax(m_clock.nsecsElapsed(), m_creditAt.value(p.peer))
                        + (p.cost * 1000000000 + p.rate - 1) / p.rate;
                m_active.value(p.stream)->activity = m_clock.elapsed();
                m_lastWriter[p.peer] = p.stream;
            }
            m_buffered -= p.buffered;
            queue.removeAt(next);
        }
    }
    const int interval = m_buffered > 0 ? 5 : 250;
    if (m_timer.interval() != interval)
        m_timer.setInterval(interval);
}
void Router::pump(const Session &s) {
    if (s->direct) {
        // 直连快捷路径必须先收到收件方的 OPENED，之后才能发送排队的业务帧。
        if (!s->directReady)
            return;
        auto n = s->pos == 0 ? s->path.last() : s->path.first();
        while (!s->waiting.isEmpty()) {
            const auto f = s->waiting.dequeue();
            if (!wire(s, n,
                    QCborMap { { "layer", "route" }, { "op", "DIRECT" }, { "sid", s->id },
                        { "payload", f.frame } },
                    s->pos == 0 ? f.dataBytes : 0, f.dataBytes)) {
                close(s, QStringLiteral("直连繁忙或规则已变更"));
                return;
            }
        }
        return;
    }
    if (!s->tls || !m_active.contains(s->id))
        return;
    QString why;
    while (s->tls->ready() && !s->waiting.isEmpty()) {
        auto bytes = s->waiting.dequeue().frame.toCborValue().toCbor();
        // 内层 TLS 提供连续字节流，用四字节网络序长度标出每个 CBOR 业务帧。
        quint32 len = qToBigEndian(quint32(bytes.size()));
        bytes.prepend(reinterpret_cast<const char *>(&len), 4);
        if (!s->tls->write(bytes, &why)) {
            close(s, why);
            return;
        }
    }
    // 握手记录和业务密文共用 takeCiphertext 出口，上一跳或下一跳只承载 BYTES。
    auto data = s->tls->takeCiphertext();
    const auto n = s->pos == 0 ? s->path[1] : s->path[s->pos - 1];
    for (qsizetype i = 0; i < data.size(); i += 48 * 1024) {
        auto block = data.mid(i, 48 * 1024);
        if (!wire(s, n,
                QCborMap { { "layer", "route" }, { "op", "BYTES" }, { "sid", s->id }, { "data", block } },
                s->pos == 0 ? block.size() : 0, block.size())) {
            close(s, QStringLiteral("通道繁忙或规则已变更"));
            return;
        }
    }
    s->plain += s->tls->takePlaintext();
    while (s->plain.size() >= 4) {
        auto size = qFromBigEndian<quint32>(s->plain.constData());
        if (!size || size > 300 * 1024) {
            close(s, QStringLiteral("业务帧长度无效"));
            return;
        }
        // 数据可能分多块解密。还差半帧时保留 s->plain，等下一次 input 再拼接。
        if (s->plain.size() < qint64(size) + 4)
            break;
        QCborMap f;
        if (!wire::decodeMap(QByteArrayView(s->plain).sliced(4, size), &f)) {
            close(s, QStringLiteral("业务帧格式错误"));
            return;
        }
        s->plain.remove(0, 4 + size);
        deliver(s, f);
        // 交付最终回执可能同步关闭流，继续读取前先检查它仍在活动表中。
        if (!m_active.contains(s->id))
            return;
    }
}
void Router::deliver(const Session &s, const QCborMap &f) {
    auto op = f.value(QStringLiteral("op")).toString();
    // 核对单项 ID 和帧方向。正向业务还必须沿用签名 OPEN 中的类型和完整大小。
    if (f.value(QStringLiteral("item")).toString() != s->item || (s->pos == 0) == forward(op)
        || (forward(op)
            && (f.value(QStringLiteral("size")).toInteger(-1) != s->bytes
                || f.value(QStringLiteral("kind")).toString() != s->kind))) {
        close(s, QStringLiteral("业务方向或声明不一致"));
        return;
    }
    // 把真实的另一端 UUID 交给传输层。回执按收件人归档，不能记在最后一个中继名下。
    m_transfer.receive(s->pos == 0 ? s->path.last() : s->path.first(), f);
    // 发件方先让传输层处理最终回执，再释放本次路径。
    if ((op == "RECEIPT" || op == "CANCELLED" || op == "STOP_ACK") && s->pos == 0) {
        close(s, { });
        return;
    }
}
void Router::receive(const QString &peer, const QCborMap &frame) {
    if (m_top.handle(peer, frame) || frame.value(QStringLiteral("layer")).toString() != "route")
        return;
    auto op = frame.value(QStringLiteral("op")).toString();
    if (op == "OPEN") {
        open(peer, frame);
        return;
    }
    auto s = m_active.value(frame.value(QStringLiteral("sid")).toString());
    if (!s)
        return;
    // 已有 sid 还要匹配签名路径上的相邻位置，路径以外的设备不能替该流推送字节。
    bool upstream = s->pos > 0 && s->path[s->pos - 1] == peer;
    bool downstream = s->pos + 1 < s->path.size() && s->path[s->pos + 1] == peer;
    if (!upstream && !downstream)
        return;
    if (op == "CLOSE") {
        close(s, frame.value(QStringLiteral("why")).toString().left(200), peer,
            frame.value(QStringLiteral("edge")).toString());
        return;
    }
    if (s->direct) {
        QString why;
        // 即使流已经打开，后续数据仍须服从最新的本地权限和网络图。
        if (!eligible(s, &why)) {
            close(s, why);
            return;
        }
        s->activity = m_clock.elapsed();
        if (op == "OPENED" && downstream) {
            s->directReady = true;
            pump(s);
        } else if (op == "DIRECT" && s->directReady)
            deliver(s, frame.value(QStringLiteral("payload")).toMap());
        return;
    }
    if (op != "BYTES")
        return;
    QString why;
    if (!eligible(s, &why)) {
        close(s, why);
        return;
    }
    auto block = frame.value(QStringLiteral("data")).toByteArray();
    if (block.isEmpty() || block.size() > 48 * 1024)
        return;
    s->activity = m_clock.elapsed();
    // 终端持有内层 TLS 状态，可以解出业务帧；中继只把收到的密文传到另一侧。
    if (s->tls) {
        if (!s->tls->input(block, &why)) {
            close(s, why);
            return;
        }
        pump(s);
    } else {
        // 中继看不到端到端明文，因此同时约束建路声明和实际流经本次隧道的密文字节数。
        const qint64 reserved = 512 * 1024;
        // 正向预算按单项大小加协议开销，反向预算按回执流量估算，两个方向分别累计。
        auto limit = upstream ? s->bytes : s->bytes / 32;
        const auto overhead = upstream ? s->bytes / 8 : 0;
        // 先给开销和固定余量留出空间，再相加，避免极大声明值导致整数溢出。
        limit = qMin(limit, std::numeric_limits<qint64>::max() - overhead - reserved) + overhead + reserved;
        auto &used = upstream ? s->forwardWire : s->returnWire;
        if (used > limit - block.size()) {
            close(s, QStringLiteral("超过本次建路声明的流量"));
            return;
        }
        used += block.size();
        // 上一跳来帧则转给下一跳，反向同理；只有正向密文计入该方向的数据限速。
        const auto extraBytes
            = frame.value(QStringLiteral("payload")).toMap().value(QStringLiteral("data")).toByteArray().size();
        if (!wire(s, s->path[s->pos + (upstream ? 1 : -1)], frame, upstream ? block.size() : 0,
                block.size() + extraBytes))
            close(s, QStringLiteral("中继通道繁忙"));
    }
}
void Router::tick() {
    const auto time = m_clock.elapsed();
    for (auto it = m_seen.begin(); it != m_seen.end();)
        if (it.value() < time)
            it = m_seen.erase(it);
        else
            ++it;
    drain();
    for (const auto &s : m_active.values()) {
        // 握手超时从建路计时；已无数据往来的流按最后活动时刻回收。
        if (s->tls && !s->tls->ready() && time - s->opened > 8000)
            close(s, QStringLiteral("端到端握手超时"));
        else if (s->direct && !s->directReady && time - s->opened > 30000)
            close(s, QStringLiteral("未收到建连应答，请检查网络和两端时钟"));
        else if (time - s->activity > 30000)
            close(s, { });
    }
}
