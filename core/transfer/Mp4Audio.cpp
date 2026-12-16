// M4A 与视频可以使用相同的 MP4 品牌。沿 moov/trak/mdia/hdlr 读取每条轨道的处理类型。
// 只进入这条固定层级，不搜索载荷内的字符串。mdat 可能很大，也可能排在 moov 前面。
#include "Mp4Audio.h"
#include <QFile>
#include <QtEndian>

namespace {
enum class Level { File, Movie, Track, Media };

struct AudioProbe {
    QFile &file;
    int remaining = 16384; // 限制畸形小块导致的随机读取次数，各层共用。
    bool hasType = false, hasData = false, hasSound = false;

    bool handler(qint64 length) {
        // hdlr 的完整固定字段占 24 字节，版本、标志和预定义字段之后才是 handler_type。
        char fields[24];
        if (length < 24 || file.read(fields, 24) != 24 || fields[0] != 0)
            return false;
        const QByteArrayView type(fields + 8, 4);
        if (type == "soun") {
            hasSound = true;
            return true;
        }
        // 录音可附带章节、时间码、字幕或元数据。视频、图像和未知轨道不能按音频放行。
        return type == "text" || type == "tmcd" || type == "sbtl" || type == "subt" || type == "meta";
    }

    bool scan(Level level, qint64 position, qint64 end) {
        bool found = false;
        while (position < end) {
            char header[16];
            if (--remaining < 0 || end - position < 8 || !file.seek(position) || file.read(header, 8) != 8)
                return false;
            const QByteArrayView type(header + 4, 4);
            quint64 size = qFromBigEndian<quint32>(header);
            int prefix = 8;
            if (size == 1) {
                if (end - position < 16 || file.read(header + 8, 8) != 8)
                    return false;
                size = qFromBigEndian<quint64>(header + 8);
                prefix = 16;
            } else if (size == 0) {
                // 零长度字段表示一直延伸到文件末尾，不能越过父块边界。
                size = quint64(file.size() - position);
            }
            if (size < quint64(prefix) || size > quint64(end - position))
                return false;
            const qint64 payload = position + prefix;
            position += qint64(size);
            const qint64 length = position - payload;
            if (level == Level::File && type == "ftyp") {
                if (hasType || length < 8 || length % 4 != 0)
                    return false;
                hasType = true;
            } else if (level == Level::File && type == "mdat") {
                hasData |= length > 0;
            } else if (level == Level::File && type == "moov") {
                if (found || !scan(Level::Movie, payload, position))
                    return false;
                found = true;
            } else if (level == Level::Movie && type == "trak") {
                if (!scan(Level::Track, payload, position))
                    return false;
                found = true;
            } else if (level == Level::Track && type == "mdia") {
                if (found || !scan(Level::Media, payload, position))
                    return false;
                found = true;
            } else if (level == Level::Media && type == "hdlr") {
                if (found || !handler(length))
                    return false;
                found = true;
            }
        }
        return found;
    }
};
}

bool hasMp4AudioTracksOnly(QFile &file) {
    AudioProbe probe { file };
    return probe.scan(Level::File, 0, file.size()) && probe.hasType && probe.hasData && probe.hasSound;
}
