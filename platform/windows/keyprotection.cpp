// 用 Windows DPAPI 保存设备资料。这里处理操作系统分配的内存，身份文件的格式和提交时机由 Identity 决定。
#include "../keyprotection.h"
#include <windows.h>

#include <wincrypt.h>

namespace {
QByteArray transform(const QByteArray &input, bool encrypt, QString *error) {
    // DATA_BLOB 借用 QByteArray 的地址和明确的字节数，数据中包含零字节时也能完整传给 Windows。
    DATA_BLOB source { static_cast<DWORD>(input.size()),
        reinterpret_cast<BYTE *>(const_cast<char *>(input.constData())) };
    DATA_BLOB output { };
    // 省略机器范围标志后使用当前用户的保护上下文。
    // CRYPTPROTECT_UI_FORBIDDEN 要求 DPAPI 在需要用户交互时直接返回失败。
    const BOOL ok = encrypt
        ? CryptProtectData(
              &source, L"Sync device identity", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)
        : CryptUnprotectData(&source, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output);
    // 调用者可根据原始 Win32 错误码区分解封失败与其他设备资料错误。
    if (!ok) {
        if (error)
            *error = QStringLiteral("Windows 无法保护或读取设备密钥（错误 %1）").arg(GetLastError());
        return { };
    }
    // 拷贝到 Qt 自有缓冲区后擦除并释放 DPAPI 返回的区域。返回的副本交给调用者。
    QByteArray bytes(reinterpret_cast<const char *>(output.pbData), output.cbData);
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return bytes;
}
}

QByteArray keyProtection::protect(const QByteArray &cleartext, QString *error) {
    return transform(cleartext, true, error);
}

QByteArray keyProtection::unprotect(const QByteArray &ciphertext, QString *error) {
    return transform(ciphertext, false, error);
}
