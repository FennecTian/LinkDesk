#pragma once
#include <QString>
#include <QVariantMap>

namespace DisplayText {
// 归一化资料中保存的 BCP 47 语言标识，也接受旧资料中的下划线写法。
QString languageTag(QString requested);
// 只翻译引擎生成的提示，不修改用户输入、设备名、文件名或协议字段。
QString message(const QString &source);
QVariantMap snapshot(QVariantMap state);
}
