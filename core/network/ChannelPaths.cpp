#include "ChannelPaths.h"
#include <QHostAddress>
#include <QUuid>
#include <cmath>
#include <limits>

namespace {
bool fail(QString *error, const QString &message) {
    if (error)
        *error = message;
    return false;
}
bool integer(const QVariant &value, int from, int to) {
    bool ok = false;
    const auto d = value.toDouble(&ok);
    return ok && std::isfinite(d) && d >= from && d <= to && std::floor(d) == d;
}
bool validIp(const QString &host, bool local) {
    const QHostAddress ip(host);
    return !ip.isNull() && !ip.isMulticast() && ip != QHostAddress::Broadcast
        && (local || (ip != QHostAddress::Any && ip != QHostAddress::AnyIPv4 && ip != QHostAddress::AnyIPv6));
}
void lockDirections(QVariantMap &policy) {
    policy["dial"] = false;
    policy["acceptDial"] = true;
}
void clearMeasurement(QVariantMap &path) {
    path["speedStatus"] = "untested";
    path.remove("speedBps");
    path.remove("measuredAt");
    path.remove("speedError");
}
}

bool ChannelPaths::incomingOnly(const QVariantMap &path) {
    return !path.value("remotePort").toInt();
}

QVariantMap ChannelPaths::make(const QString &host, int port, const QVariantMap &policy) {
    return { { "channelId", QUuid::createUuid().toString(QUuid::WithoutBraces) }, { "name", QString() },
        { "localHost", QString() }, { "localPort", 0 }, { "remoteHost", port ? host : QString() },
        { "remotePort", port }, { "useSystemProxy", false }, { "policy", policy }, { "speedStatus", "untested" } };
}
int ChannelPaths::index(const QVariantList &paths, const QString &id) {
    for (int i = 0; i < paths.size(); ++i)
        if (paths[i].toMap().value("channelId") == id)
            return i;
    return -1;
}
QVariantMap ChannelPaths::selected(const QVariantMap &peer) {
    const auto paths = peer.value("paths").toList();
    return paths.value(index(paths, peer.value("selectedPath").toString())).toMap();
}
void ChannelPaths::project(QVariantMap &peer, const QVariantList &paths, const QString &id) {
    peer["direct"] = !paths.isEmpty();
    peer["selectedPath"] = id;
    QVariantList endpoints, rows;
    for (const auto &value : paths) {
        auto p = value.toMap();
        if (incomingOnly(p)) {
            // 配对、迁移和旧版 saveChannel 接口也要遵循方向约束。
            auto policy = p.value("policy").toMap();
            lockDirections(policy);
            p["policy"] = policy;
            p["remoteHost"] = QString();
        } else {
            QVariantMap ep { { "host", p.value("remoteHost") }, { "port", p.value("remotePort") } };
            if (!endpoints.contains(ep))
                endpoints.append(ep);
        }
        if (p.value("channelId") == id)
            peer["policy"] = p.value("policy");
        rows.append(p);
    }
    peer["paths"] = rows;
    peer["endpoints"] = endpoints;
}
bool ChannelPaths::migrate(QVariantMap &peer) {
    if (!peer.value("direct").toBool())
        return false;
    auto paths = peer.value("paths").toList();
    auto current = peer.value("selectedPath").toString();
    bool changed = !peer.contains("paths");
    if (changed) {
        const auto policy = peer.value("policy").toMap();
        for (const auto &ep : peer.value("endpoints").toList()) {
            const auto e = ep.toMap();
            paths.append(make(e.value("host").toString(), e.value("port").toInt(), policy));
        }
        if (paths.isEmpty())
            paths.append(make({ }, 0, policy));
        current = paths.first().toMap().value("channelId").toString();
    }
    for (auto &v : paths) {
        auto path = v.toMap();
        if (!incomingOnly(path))
            continue;
        auto policy = path.value("policy").toMap();
        // 旧版无拨号地址又明确拒绝连入，相当于停用。升级不能自行开放这条通道。
        if (!policy.value("acceptDial", true).toBool()) {
            policy["paused"] = true;
            path["policy"] = policy;
            v = path;
        }
        if (policy.value("dial", true).toBool() || !policy.value("acceptDial").toBool()
            || !path.value("remoteHost").toString().isEmpty())
            changed = true;
    }
    if (changed)
        project(peer, paths, current);
    return changed;
}
bool ChannelPaths::importEndpoint(QVariantMap &peer, const QString &host, int port,
    const QVariantMap &defaults, bool prefer, QString *error) {
    auto paths = peer.value("paths").toList();
    QString selectedId = peer.value("selectedPath").toString();
    if (!paths.isEmpty() && (!port || host.isEmpty()))
        return true;
    for (auto &value : paths) {
        auto p = value.toMap();
        if (p.value("remoteHost") == host && p.value("remotePort").toInt() == port) {
            if (prefer)
                project(peer, paths, p.value("channelId").toString());
            return true;
        }
    }
    if (paths.size() >= 32)
        return fail(error, QStringLiteral("每台设备最多保存 32 条通道"));
    auto path = make(host, host.isEmpty() ? 0 : port, defaults);
    // 地址配对产生、尚未手动配置的占位路径可以补全。保留用户指定的仅连入路径。
    if (paths.size() == 1 && incomingOnly(paths[0].toMap()) && !peer.value("pinSelection").toBool() && port) {
        path = paths[0].toMap();
        path["remoteHost"] = host;
        path["remotePort"] = port;
        auto policy = path.value("policy").toMap();
        for (const auto key : {"dial", "acceptDial"})
            policy[key] = defaults.value(key, true);
        path["policy"] = policy;
        clearMeasurement(path);
        paths[0] = path;
    } else {
        paths.append(path);
    }
    if (selectedId.isEmpty() || prefer)
        selectedId = path.value("channelId").toString();
    project(peer, paths, selectedId);
    return true;
}
bool ChannelPaths::update(QVariantMap &path, const QVariantMap &changes, QString *error, bool creating) {
    auto next = path;
    const bool wasIncoming = !creating && incomingOnly(path);
    const bool incoming = changes.value("incomingOnly", wasIncoming).toBool();
    auto policy = next.value("policy").toMap();
    // 代理仅属于本地通道，不能放进会向邻居公告的收发策略。
    if (changes.contains("useSystemProxy") && changes.value("useSystemProxy").typeId() != QMetaType::Bool)
        return fail(error, QStringLiteral("使用系统代理必须为布尔值"));
    next["useSystemProxy"] = changes.value("useSystemProxy", path.value("useSystemProxy", false)).toBool();
    for (const auto key : { "name", "localHost" })
        if (changes.contains(key))
            next[key] = changes.value(key).toString().trimmed();
    if (!incoming && changes.contains("localPort")) {
        if (!integer(changes.value("localPort"), 0, 65535))
            return fail(error, QStringLiteral("通道端口应为 0–65535 的整数"));
        next["localPort"] = changes.value("localPort").toInt();
    }
    if (incoming) {
        // 只记住上次验证并保存的地址，不采纳本次请求中可能残留的输入框内容。
        if (!creating && !wasIncoming)
            next["savedEndpoint"] = QVariantMap { { "remoteHost", path.value("remoteHost") },
                { "remotePort", path.value("remotePort") }, { "dial", policy.value("dial", true) },
                { "acceptDial", policy.value("acceptDial", true) } };
        next["remoteHost"] = QString();
        next["remotePort"] = 0;
    } else {
        const auto saved = next.take("savedEndpoint").toMap();
        if (wasIncoming) {
            next["remoteHost"] = saved.value("remoteHost");
            next["remotePort"] = saved.value("remotePort");
            policy["dial"] = saved.value("dial", true);
            policy["acceptDial"] = saved.value("acceptDial", true);
        }
        const auto previous = next.value("remoteHost").toString();
        const auto remote = changes.value("remoteHost", previous).toString().trimmed();
        const auto port = changes.value("remotePort", next.value("remotePort"));
        // 迁移的旧版主机名继续可用。新录入或更改的端点必须是 IP 地址。
        if (remote.isEmpty() || (remote != previous && !validIp(remote, false)) || !integer(port, 1, 65535))
            return fail(error, QStringLiteral("请检查通道名称、本机绑定地址及对端 IP 和端口"));
        next["remoteHost"] = remote;
        next["remotePort"] = port.toInt();
    }
    const auto local = next.value("localHost").toString();
    if (next.value("name").toString().size() > 96 || (!local.isEmpty() && !validIp(local, true)))
        return fail(error, QStringLiteral("请检查通道名称、本机绑定地址及对端 IP 和端口"));
    const auto edit = changes.value("policy").toMap();
    for (auto it = edit.begin(); it != edit.end(); ++it)
        if (it.key() != "autoAccept")
            policy[it.key()] = it.value();
    if (incoming)
        lockDirections(policy);
    if (!QStringList { "keep", "poll", "demand" }.contains(policy.value("strategy", "keep").toString())
        || !integer(policy.value("pollSeconds", 300), 1, 604800))
        return fail(error, QStringLiteral("请检查通道建连策略和轮询间隔"));
    for (const auto key : { "sendRateKiB", "receiveRateKiB", "sendLimitMiB", "receiveLimitMiB" })
        if (!integer(policy.value(key, 0), 0, std::numeric_limits<int>::max()))
            return fail(error, QStringLiteral("通道限额应为非负整数"));
    for (const auto key : { "sendLimitByKindMiB", "receiveLimitByKindMiB" })
        for (auto &limit : policy.value(key).toMap())
            if (!integer(limit, 0, std::numeric_limits<int>::max()))
                return fail(error, QStringLiteral("分类限额应为非负整数"));
    if (!incoming && next.value("useSystemProxy").toBool() != path.value("useSystemProxy").toBool())
        clearMeasurement(next);
    for (const auto key : { "localHost", "localPort", "remoteHost", "remotePort" })
        if (next.value(key) != path.value(key)) {
            clearMeasurement(next);
            break;
        }
    next["policy"] = policy;
    path = next;
    return true;
}
bool ChannelPaths::unrestricted(const QVariantMap &p) {
    for (const auto key : { "allowSend", "allowReceive" })
        if (!p.value(key, true).toBool())
            return false;
    for (const auto key : { "sendRateKiB", "receiveRateKiB", "sendLimitMiB", "receiveLimitMiB" })
        if (p.value(key).toLongLong())
            return false;
    for (const auto key : { "sendLimitByKindMiB", "receiveLimitByKindMiB" })
        for (auto &v : p.value(key).toMap())
            if (v.toLongLong())
                return false;
    return !p.value("paused").toBool();
}
QString ChannelPaths::fastest(const QVariantMap &peer) {
    auto best = selected(peer);
    bool found = best.value("speedStatus") == "success";
    for (const auto &v : peer.value("paths").toList()) {
        const auto p = v.toMap();
        if (p.value("speedStatus") != "success")
            continue;
        const auto speed = p.value("speedBps").toLongLong(), previous = best.value("speedBps").toLongLong();
        if (!found || speed > previous
            || (speed == previous && unrestricted(p.value("policy").toMap())
                && !unrestricted(best.value("policy").toMap()))) {
            found = true;
            best = p;
        }
    }
    return best.value("channelId").toString();
}
