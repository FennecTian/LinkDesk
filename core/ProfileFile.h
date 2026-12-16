#pragma once
#include <QDir>
#include <QFileDevice>

namespace ProfileFile {
inline QString readError(const QFileDevice &file) {
    return QStringLiteral("无法读取文件：") + QDir::toNativeSeparators(file.fileName()) + '\n' + file.errorString();
}
inline QString writeError(const QFileDevice &file) {
    return QStringLiteral("无法写入文件：") + QDir::toNativeSeparators(file.fileName()) + '\n' + file.errorString();
}
}
