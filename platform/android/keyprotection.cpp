// 引擎线程通过 JNI 使用 Android Keystore。身份文件保存加密后的证书和私钥，设备密钥留在系统中。
#include "../keyprotection.h"
#include <QJniArray>
#include <QJniObject>

namespace {
QByteArray transform(const char *method, const QByteArray &input, QString *error) {
    auto data = QJniObject::callStaticMethod<QByteArray>("org/linkdesk/app/IdentityVault", method, input);
    if (data.isEmpty() && error)
        *error = QStringLiteral("Android Keystore 无法保护或读取设备身份，请检查此应用的数据与系统密钥是否匹配");
    return data;
}
}

QByteArray keyProtection::protect(const QByteArray &cleartext, QString *error) {
    return transform("seal", cleartext, error);
}

QByteArray keyProtection::unprotect(const QByteArray &ciphertext, QString *error) {
    return transform("open", ciphertext, error);
}
