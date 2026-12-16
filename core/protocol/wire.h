#pragma once
#include <QCborMap>

// Transport 用这些函数封装和拆解邻居帧，Router 与 Topology 也复用受限的 CBOR 映射解码。
namespace wire {
// 网络序帧头 length:u32, class:u8, flags:u8, stream:u32。控制信令走 0 号流，
// 发起侧的业务流为奇数、接入侧为偶数。上层 QCborMap 自带具体任务和轮次编号。
constexpr qsizetype maxControl = 256 * 1024;
constexpr qsizetype maxPayload = maxControl + 1024;
enum class FrameClass : quint8 { Hello = 1, Heartbeat = 2, Application = 3, Lease = 4, Pair = 5, Bandwidth = 6 };
struct Frame {
    FrameClass type;
    quint32 stream;
    QCborMap map;
};
enum class Decode { NeedBytes, Complete, Invalid };
// 按网络字节序编码一帧；载荷超过该类别的字节上限时返回空数组。
QByteArray encode(FrameClass type, quint32 stream, const QCborMap &map);
// 每次最多消费一帧。NeedBytes 时保留原缓冲供下次追加，Invalid 交由连接层处理。
Decode next(QByteArray &buffer, Frame *frame);
// 内外层使用同一组 CBOR 深度、容器个数和总长度限制。
// 输入必须恰好是一份映射。成功才改写 out，调用方继续持有输入缓冲。
bool decodeMap(QByteArrayView bytes, QCborMap *out);
}
