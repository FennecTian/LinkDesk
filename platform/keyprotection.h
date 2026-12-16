// Identity 调用平台层封存设备证书和私钥。失败时返回空数组，并向 error 写入原因。
#pragma once
#include <QByteArray>
#include <QString>

namespace keyProtection {
#ifdef Q_OS_WIN
inline constexpr auto fileName = "identity.dpapi";
#elif defined(Q_OS_ANDROID)
inline constexpr auto fileName = "identity.android";
#else
inline constexpr auto fileName = "identity.linux";
#endif
inline constexpr const char *identityFiles[] = { "identity.dpapi", "identity.linux", "identity.android" };
QByteArray protect(const QByteArray &cleartext, QString *error);
QByteArray unprotect(const QByteArray &ciphertext, QString *error);
}
