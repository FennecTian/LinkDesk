#pragma once

class QFile;

// 核对已打开的 M4A 文件是否包含音轨且没有视频轨。只读取容器结构，不解码音频。
// 在收件校验线程使用，调用后文件位置会改变。
bool hasMp4AudioTracksOnly(QFile &file);
