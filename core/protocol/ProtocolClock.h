#pragma once
#include <QString>

namespace ProtocolClock {
// 旧协议和多跳转发共用 UTC。仅在显式配置过的 Linux 主机上使用校时文件。
qint64 utcMs();

// 单条已认证连接的时间坐标。新端用收件方的单调时钟和本次连接的随机编号。
struct Reference {
    QString id;
    qint64 ms;
    qint64 deadline() const { return ms + 60000; }
    bool accepts(const QString &clockId, qint64 expires) const {
        return clockId == id && expires >= ms && expires <= ms + 120000;
    }
};
}
