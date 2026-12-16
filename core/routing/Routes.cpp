// 在 Topology 提供的设备图上选路。图中包括本轮成员和当前直邻，指定路线和自动选路都要核对每条边的两份声明。
#include "Routes.h"
#include <QQueue>
#include <limits>

namespace {
// 0 表示不限。只要一端给了正数就保留该上限，两端都给上限时取较小值。
qint64 smallerLimit(qint64 a, qint64 b) { return a && b ? qMin(a, b) : qMax(a, b); }

qint64 units(const QVariantMap &p, const QString &key, qint64 scale, const QString &kind = { }) {
    auto value = p.value(key, 0);
    if (!kind.isEmpty()) {
        // 例如 sendLimitMiB 对应 sendLimitByKindMiB，图片和文件可以有不同的单项上限。
        auto overrides = p.value(QString(key).replace("MiB", "ByKindMiB")).toMap();
        const auto typeLimit = overrides.value(kind, 0).toLongLong();
        if (typeLimit < 0)
            return -1;
        // 同一端的分类上限与通用上限同时生效。
        value = smallerLimit(value.toLongLong(), typeLimit);
    }
    bool ok = false;
    auto n = value.toLongLong(&ok);
    // 先检查乘法能否装入 qint64，再把配置值换算为字节或字节/秒。-1 交给调用方报错。
    return ok && n >= 0 && n <= std::numeric_limits<qint64>::max() / scale ? n * scale : -1;
}

QVariantMap link(const QVariantMap &graph, const QString &a, const QString &b) {
    return graph.value(a).toMap().value("links").toMap().value(b).toMap();
}
}

Routes::Edge Routes::permission(
    const QVariantMap &out, const QVariantMap &in, const QString &kind, qint64 bytes) {
    Edge e;
    // 缺任一端的声明就等待同步。空表与一份明确允许且不限速的规则含义不同。
    if (out.isEmpty() || in.isEmpty()) {
        e.reason = QStringLiteral("等待对端同步规则");
        return e;
    }
    // 本次数据从 out 所在设备流向 in 所在设备，两端分别检查发送和接收开关。
    if (!out.value("allowSend", true).toBool() || !in.value("allowReceive", true).toBool()) {
        e.reason = QStringLiteral("通道方向禁止发送");
        return e;
    }
    // 配置用 KiB/s 表示方向限速，调度器按字节/秒扣额度。
    const auto sendRate = units(out, "sendRateKiB", 1024), recvRate = units(in, "receiveRateKiB", 1024);
    // 单项大小限制按 MiB 配置，匹配完整文件大小，即使这次只需续发最后一块。
    const auto sendMax = units(out, "sendLimitMiB", 1048576, kind),
               recvMax = units(in, "receiveLimitMiB", 1048576, kind);
    if (qMin(qMin(sendRate, recvRate), qMin(sendMax, recvMax)) < 0 || bytes < 0) {
        e.reason = QStringLiteral("无效的通道限额");
        return e;
    }
    e.rate = smallerLimit(sendRate, recvRate);
    e.limit = smallerLimit(sendMax, recvMax);
    // 等于上限仍可传输。超出时把限制来自哪一端带回任务详情。
    if (e.limit && bytes > e.limit) {
        e.reason = QStringLiteral("%1通道单项上限 %2 MiB")
                       .arg(e.limit == recvMax ? "接收端" : "发送端")
                       .arg(e.limit / 1048576);
        return e;
    }
    e.allowed = true;
    return e;
}

bool Routes::canForward(const QVariantMap &snapshot, const QString &from, const QString &to) {
    if (!snapshot.value("relay").toBool())
        return false;
    if (snapshot.value("forwardAny").toBool())
        return !from.isEmpty() && !to.isEmpty() && from != to;
    // 授权记录中的 from、to 是原始发件人和最终收件人，反向发送需另一条授权。
    for (const auto &entry : snapshot.value("forwardAllow").toList()) {
        const auto rule = entry.toMap();
        if (rule.value("from") == from && rule.value("to") == to)
            return true;
    }
    return false;
}

Routes::Choice Routes::select(const QVariantMap &graph, const QString &from, const QString &to,
    const QString &kind, qint64 bytes, const QVariantMap &rule, const QSet<QString> &unavailable) {
    QString failure = QStringLiteral("等待可用的授权通道");
    auto allowed = [&](const QString &a, const QString &b, bool unlimited) {
        // 故障边按 a → b 排除，另一方向仍单独检查。
        if (unavailable.contains(a + "/" + b))
            return false;
        // a 自己声明对 b 的发送许可，b 自己声明从 a 接收的许可。
        const auto edge = permission(link(graph, a, b), link(graph, b, a), kind, bytes);
        if (!edge.allowed) {
            failure = edge.reason;
            return false;
        }
        // 只搜无限制路径时，这一跳的速率和单项大小都须为 0。
        return !unlimited || (!edge.rate && !edge.limit);
    };
    auto exact = [&](const QStringList &via, const QString &reason) -> Choice {
        // 规则只保存中间节点；补上两端后才能检查整条路径。
        QStringList path { from };
        path.append(via);
        path.append(to);
        // 两端加起来最多六台，UUID 重复说明路径会绕回同一节点。
        if (path.size() > 6 || QSet<QString>(path.begin(), path.end()).size() != path.size())
            return { { }, failure };
        for (int i = 0; i + 1 < path.size(); ++i) {
            // 起点自己发件，从第二台开始才检查它能否代这对端点转发。
            if (i && !canForward(graph.value(path[i]).toMap(), from, to))
                return { { }, QStringLiteral("中继未授权") };
            // 即使用户点名了这条路线，每一跳仍须获准传这个类型和大小的单项。
            if (!allowed(path[i], path[i + 1], false))
                return { { }, failure };
        }
        return { path, reason };
    };
    // 仅直连和必经链都是硬条件。校验失败时直接返回空路径，让任务等待。
    if (rule.value("directOnly").toBool())
        return exact({ }, QStringLiteral("仅直连"));
    if (!rule.value("required").toStringList().isEmpty())
        return exact(rule.value("required").toStringList(), QStringLiteral("指定中继链"));
    // 偏好可以回退。按用户保存的先后次序尝试，一条可用即返回。
    for (const auto &v : rule.value("preferred").toList()) {
        auto choice = exact(v.toStringList(), QStringLiteral("按目标偏好"));
        if (!choice.path.isEmpty())
            return choice;
    }
    // 同档逐层遍历。QVariantMap 的 UUID 键有序，第一次到达目标即为稳定最短路。
    for (bool unlimited : { true, false }) {
        // 第一轮只走不限速、不限单项大小的边。第二轮也可走有限额的边，文件大小仍要符合限额。
        QQueue<QStringList> queue;
        queue.enqueue({ from });
        QSet<QString> visited { from };
        while (!queue.isEmpty()) {
            const auto path = queue.dequeue();
            // 再加一个节点就超出路径上限时，停止扩展当前分支。
            if (path.size() >= 6)
                continue;
            const auto links = graph.value(path.last()).toMap().value("links").toMap();
            for (auto it = links.begin(); it != links.end(); ++it) {
                const QString b = it.key();
                if (visited.contains(b) || !allowed(path.last(), b, unlimited))
                    continue;
                QStringList next = path;
                next.append(b);
                // 目的设备只需有权接收，抵达它时无需检查中继授权。
                if (b == to)
                    return { next,
                        unlimited ? QStringLiteral("自动选择 · 全程无限制")
                                  : QStringLiteral("自动选择 · 受限通道") };
                // 还能代这对端点转发的设备才进入下一层搜索。
                if (canForward(graph.value(b).toMap(), from, to)) {
                    visited.insert(b);
                    queue.enqueue(next);
                }
            }
        }
    }
    return { { }, failure };
}
