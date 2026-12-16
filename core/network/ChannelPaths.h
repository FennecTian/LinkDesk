#pragma once
#include <QVariantMap>

// peers.json 中同一已固定公钥下的本地通道。selectedPath 对应实际拨号路径，policy/endpoints
// 是旧版拓扑及旧 API 的兼容视图；每次修改在同一次原子保存前一起投影。
namespace ChannelPaths {
QVariantMap make(const QString &host, int port, const QVariantMap &policy);
// 沿用旧版空远端端点表示仅连入。savedEndpoint 只为关闭开关时恢复草稿，不可用于拨号。
bool incomingOnly(const QVariantMap &path);
int index(const QVariantList &paths, const QString &channelId);
QVariantMap selected(const QVariantMap &peer);
void project(QVariantMap &peer, const QVariantList &paths, const QString &channelId);
bool migrate(QVariantMap &peer);
bool importEndpoint(QVariantMap &peer, const QString &host, int port, const QVariantMap &defaults,
    bool prefer, QString *error);
bool update(QVariantMap &path, const QVariantMap &changes, QString *error, bool creating = false);
bool unrestricted(const QVariantMap &policy);
QString fastest(const QVariantMap &peer);
}
