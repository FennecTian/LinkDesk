#pragma once
#include <QSet>
#include <QStringList>
#include <QVariantMap>

// 图按 UUID 索引。每份已验证的来源快照含本机的 links、转发开关及明确授权。
namespace Routes {
// 一条有向边的合并结果，只适用于本次传输的类别和完整大小。
struct Edge {
    bool allowed = false;
    qint64 rate = 0; // 每秒字节数；0 表示双方明确不限速。
    qint64 limit = 0; // 本类完整单项的字节数。
    QString reason;
};
struct Choice {
    // 成功时按发件端到收件端列出 UUID，失败时留空并用 reason 记录原因。
    QStringList path;
    QString reason;
};
// sender、receiver 是同一条边两端的声明。bytes 为完整单项字节数，返回值包含能否通过及有效限额。
Edge permission(const QVariantMap &sender, const QVariantMap &receiver, const QString &kind, qint64 bytes);
// 检查该中继是否允许原始端点 from 向最终端点 to 转发；规则具有方向性。
bool canForward(const QVariantMap &snapshot, const QString &from, const QString &to);
// 在传入快照上选路，不发起连接。unavailable 中的 a/b 表示本次暂时跳过的有向边。
Choice select(const QVariantMap &graph, const QString &from, const QString &to, const QString &kind,
    qint64 bytes, const QVariantMap &rule, const QSet<QString> &unavailable = { });
}
