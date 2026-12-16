// 将一条 TLS 字节流拆成独立帧。套接字一次读取可能只有半个帧头，也可能带回连续数帧。
#include "wire.h"
#include <QBuffer>
#include <QCborStreamWriter>
#include <QtEndian>

namespace {
// 入站 CBOR 先按字节遍历：无界长度、过深嵌套、异常容器项数在分配对象前终止。
bool checkItem(QByteArrayView payload, qsizetype &at, int depth, int &count) {
    // at 是整段载荷中的字节偏移，count 由所有递归分支共用，限制整棵 CBOR 树的项数。
    if (depth > 16 || ++count > 8192 || at >= payload.size())
        return false;
    const quint8 lead = quint8(payload[at++]);
    // 首字节高三位选择类型，低五位给出小整数或后续长度字段的编码。
    const quint8 type = lead >> 5;
    const quint8 arg = lead & 31;
    // 本协议只接受定长项，且没有带语义标签的 CBOR 字段。
    if (arg >= 28 || type == 6)
        return false;
    quint64 length = arg;
    if (arg >= 24) {
        // 附加值 24 至 27 分别要求再读 1、2、4、8 个字节。
        const int bytes = 1 << (arg - 24);
        if (payload.size() - at < bytes)
            return false;
        length = 0;
        for (int i = 0; i < bytes; ++i)
            length = (length << 8) | quint8(payload[at++]);
    }
    if (type == 2 || type == 3) {
        // 长度必须落在现有缓冲内，确认后才能跳过文本或二进制内容。
        if (length > quint64(payload.size() - at))
            return false;
        at += qsizetype(length);
    } else if (type == 4 || type == 5) {
        if (length > 4096)
            return false;
        // 数组逐元素检查，映射每个条目还要分别检查键和值。
        const quint64 children = length * (type == 5 ? 2 : 1);
        for (quint64 i = 0; i < children; ++i)
            if (!checkItem(payload, at, depth + 1, count))
                return false;
    }
    return true;
}
}

QByteArray wire::encode(FrameClass type, quint32 stream, const QCborMap &map) {
    // 先留出帧头，再把 CBOR 直接追加到同一个缓冲区，省去整帧载荷的中间副本。
    QByteArray out(10, Qt::Uninitialized);
    QBuffer destination(&out);
    destination.open(QIODevice::WriteOnly | QIODevice::Append);
    QCborStreamWriter writer(&destination);
    QCborValue(map).toCbor(writer);
    const auto payloadSize = out.size() - 10;
    if (payloadSize > (type == FrameClass::Application ? maxPayload : maxControl))
        return { };
    // length 从类型字节算起，含后续六字节头部和 CBOR 载荷，排除长度字段自身。
    qToBigEndian(quint32(6 + payloadSize), out.data());
    out[4] = char(type);
    out[5] = 0;
    qToBigEndian(stream, out.data() + 6);
    return out;
}

bool wire::decodeMap(QByteArrayView payload, QCborMap *out) {
    qsizetype offset = 0;
    int count = 0;
    // 只接收一个完整映射。游标还没到末尾就说明帧内夹带了其他值或多余字节。
    if (payload.isEmpty() || payload.size() > maxPayload || (quint8(payload[0]) >> 5) != 5
        || !checkItem(payload, offset, 0, count) || offset != payload.size())
        return false;
    QCborParserError error;
    // 解码器在调用期间借用载荷，解析后的映射拥有自己的字段。套接字可以立即复用输入缓冲区。
    const auto bytes = QByteArray::fromRawData(payload.data(), payload.size());
    const auto value = QCborValue::fromCbor(bytes, &error);
    if (error.error != QCborError::NoError || !value.isMap())
        return false;
    // 检查通过才写调用方的输出对象。
    *out = value.toMap();
    return true;
}

wire::Decode wire::next(QByteArray &buffer, Frame *frame) {
    // 即使套接字已可读，也要等齐四字节才能解释长度。
    if (buffer.size() < 4)
        return Decode::NeedBytes;
    const quint32 length = qFromBigEndian<quint32>(buffer.constData());
    // 声明长度至少容得下六字节固定头和一个 CBOR 字节，超界立即判坏帧。
    if (length < 7 || length > maxPayload + 6)
        return Decode::Invalid;
    if (buffer.size() < 10)
        return Decode::NeedBytes;
    const quint8 type = quint8(buffer[4]);
    const auto stream = qFromBigEndian<quint32>(buffer.constData() + 6);
    // 保留标志必须为零。业务帧使用非零流号，控制帧使用零号流并适用较小上限。
    if (type < quint8(FrameClass::Hello) || type > quint8(FrameClass::Bandwidth) || buffer[5]
        || ((type == quint8(FrameClass::Application)) != (stream != 0))
        || (type != quint8(FrameClass::Application) && length > maxControl + 6))
        return Decode::Invalid;
    // 头部合法但载荷还没到齐时保留所有字节，等下一次 readyRead 继续。
    if (buffer.size() < length + 4)
        return Decode::NeedBytes;
    const QByteArrayView payload(buffer.constData() + 10, length - 6);
    QCborMap value;
    if (!decodeMap(payload, &value))
        return Decode::Invalid;
    *frame = { FrameClass(type), stream, value };
    // 只移走解出的第一帧，后面若有完整帧，调用方可立即再调 next。
    buffer.remove(0, length + 4);
    return Decode::Complete;
}
