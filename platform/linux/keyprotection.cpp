// Linux 的两种封存格式由文件头区分。桌面把私钥交给 Secret Service，资料文件只记钥匙串条目编号。
// 服务实例从 systemd 凭据或受限口令文件派生加密密钥，启动时无需图形会话。
#include "../keyprotection.h"
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QUuid>
#include <array>
#include <fcntl.h>
#include <memory>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
const QByteArray keyringHeader("LinkDesk-SecretService-1\n");
const QByteArray passwordHeader("LinkDesk-PBKDF2-GCM-1\n");
constexpr int saltBytes = 16;
constexpr int nonceBytes = 12;
constexpr int tagBytes = 16;
constexpr int iterations = 600000;
constexpr int maxCredentialBytes = 4096;

QByteArray fail(QString *error, const QString &message) {
    if (error)
        *error = message;
    return { };
}

QString credentialPath() {
    if (qEnvironmentVariableIsSet("LINKDESK_PASSPHRASE_FILE"))
        return qEnvironmentVariable("LINKDESK_PASSPHRASE_FILE");
    const auto directory = qEnvironmentVariable("CREDENTIALS_DIRECTORY");
    return directory.isEmpty() ? QString() : QDir(directory).filePath(QStringLiteral("linkdesk-passphrase"));
}

QByteArray readCredential(const QString &path, QString *error) {
    if (!QDir::isAbsolutePath(path))
        return fail(error,
            QStringLiteral("请将 LINKDESK_PASSPHRASE_FILE 指向绝对路径的私有口令文件，"
                           "或由 systemd 提供 linkdesk-passphrase 凭据"));
    // 直接检查已打开的文件描述符；O_NONBLOCK 让误选管道时也能及时返回。
    const int fd
        = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0)
        return fail(error, QStringLiteral("无法打开设备身份口令文件，请检查路径和读取权限"));
    QFile file;
    if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        ::close(fd);
        return fail(error, QStringLiteral("无法读取设备身份口令文件"));
    }
    struct stat info { };
    if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || (info.st_mode & 0077) != 0
        || (info.st_uid != ::geteuid() && info.st_uid != 0))
        return fail(error, QStringLiteral("口令文件应为当前用户或 root 所有的普通文件，权限为 0600 或 0400"));
    auto bytes = file.read(maxCredentialBytes + 1);
    if (file.error() != QFileDevice::NoError || bytes.size() > maxCredentialBytes)
        return fail(error, QStringLiteral("无法读取口令或口令文件超过 4096 字节"));
    // 只移除文本文件末尾的一组换行，口令本身的空格参与派生。
    if (bytes.endsWith('\n')) {
        bytes.chop(1);
        if (bytes.endsWith('\r'))
            bytes.chop(1);
    }
    if (bytes.isEmpty())
        return fail(error, QStringLiteral("设备身份口令不能为空"));
    return bytes;
}

// 密钥环记录的是唯一条目的随机编号，不依赖资料目录的绝对路径，移动目录后仍可使用。
// secret-tool 是 libsecret 自带的 Secret Service 客户端，秘密只经过匿名管道。
QByteArray keyring(const QByteArray &id, const QByteArray &toStore, QString *error) {
    const auto tool = QStandardPaths::findExecutable(QStringLiteral("secret-tool"));
    const bool store = !toStore.isEmpty();
    const auto unavailable = store
        ? QStringLiteral("无法使用桌面密钥环。请安装 secret-tool 并解锁 Secret Service，"
                         "或将 LINKDESK_PASSPHRASE_FILE 指向权限为 0600 的私有口令文件后重试")
        : QStringLiteral("无法从 Secret Service 读取原设备身份，请安装 secret-tool 并解锁创建身份时的密钥环");
    if (tool.isEmpty())
        return fail(error, unavailable);
    QStringList args;
    if (store)
        args << QStringLiteral("store") << QStringLiteral("--label=LinkDesk device identity");
    else
        args << QStringLiteral("lookup");
    args << QStringLiteral("application") << QStringLiteral("LinkDesk") << QStringLiteral("identity")
         << QString::fromLatin1(id);
    QProcess proc;
    proc.start(tool, args);
    if (!proc.waitForStarted())
        return fail(error, unavailable);
    if (store)
        proc.write(toStore.toBase64());
    proc.closeWriteChannel();
    if (!proc.waitForFinished(120000)) {
        proc.kill();
        proc.waitForFinished();
        return fail(error, unavailable);
    }
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0)
        return fail(error, unavailable);
    if (store)
        return keyringHeader + id;
    const auto stored = QByteArray::fromBase64(
        proc.readAllStandardOutput().trimmed(), QByteArray::AbortOnBase64DecodingErrors);
    return stored.isEmpty() ? fail(error, unavailable) : stored;
}

struct DerivedKey {
    std::array<unsigned char, 32> bytes { };
    ~DerivedKey() { OPENSSL_cleanse(bytes.data(), bytes.size()); }
};

// v1 封装的固定顺序为文件头、盐、GCM nonce、密文、认证标签。每次建档都重新生成盐和 nonce。
// 只有在 EVP_CipherFinal_ex 验证标签成功后，解密结果才会交给 Identity 检查证书与私钥。
QByteArray passwordEnvelope(const QByteArray &input, bool encrypt, const QString &path, QString *error) {
    auto password = readCredential(path, error);
    if (password.isEmpty())
        return { };
    const auto headerBytes = passwordHeader.size() + saltBytes + nonceBytes;
    QByteArray salt(saltBytes, Qt::Uninitialized), nonce(nonceBytes, Qt::Uninitialized);
    if (encrypt) {
        if (RAND_bytes(reinterpret_cast<unsigned char *>(salt.data()), saltBytes) != 1
            || RAND_bytes(reinterpret_cast<unsigned char *>(nonce.data()), nonceBytes) != 1)
            return fail(error, QStringLiteral("OpenSSL 无法生成设备密钥文件随机数"));
    } else {
        if (input.size() <= headerBytes + tagBytes)
            return fail(error, QStringLiteral("设备密钥文件不完整"));
        salt = input.mid(passwordHeader.size(), saltBytes);
        nonce = input.mid(passwordHeader.size() + saltBytes, nonceBytes);
    }
    DerivedKey key;
    const bool derived = PKCS5_PBKDF2_HMAC(password.constData(), int(password.size()),
                             reinterpret_cast<const unsigned char *>(salt.constData()), saltBytes, iterations,
                             EVP_sha256(), int(key.bytes.size()), key.bytes.data())
        == 1;
    OPENSSL_cleanse(password.data(), size_t(password.size()));
    std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> cipher(
        EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    if (!derived || !cipher
        || EVP_CipherInit_ex(cipher.get(), EVP_aes_256_gcm(), nullptr, key.bytes.data(),
               reinterpret_cast<const unsigned char *>(nonce.constData()), encrypt)
            != 1)
        return fail(error, QStringLiteral("OpenSSL 无法初始化设备密钥保护"));
    const QByteArrayView body = encrypt
        ? QByteArrayView(input)
        : QByteArrayView(input).sliced(headerBytes, input.size() - headerBytes - tagBytes);
    QByteArray result(body.size() + EVP_MAX_BLOCK_LENGTH, Qt::Uninitialized);
    auto *out = reinterpret_cast<unsigned char *>(result.data());
    int written = 0, finalBytes = 0;
    auto tag = encrypt ? QByteArray(tagBytes, Qt::Uninitialized) : input.right(tagBytes);
    if ((!encrypt && EVP_CIPHER_CTX_ctrl(cipher.get(), EVP_CTRL_GCM_SET_TAG, tagBytes, tag.data()) != 1)
        || EVP_CipherUpdate(cipher.get(), out, &written, reinterpret_cast<const unsigned char *>(body.data()),
               int(body.size()))
            != 1
        || EVP_CipherFinal_ex(cipher.get(), out + written, &finalBytes) != 1) {
        OPENSSL_cleanse(result.data(), size_t(result.size()));
        return fail(error, QStringLiteral("设备身份口令不匹配或密钥文件损坏"));
    }
    result.resize(written + finalBytes);
    if (!encrypt)
        return result;
    if (EVP_CIPHER_CTX_ctrl(cipher.get(), EVP_CTRL_GCM_GET_TAG, tagBytes, tag.data()) != 1)
        return fail(error, QStringLiteral("OpenSSL 无法封存设备身份"));
    return passwordHeader + salt + nonce + result + tag;
}
}

QByteArray keyProtection::protect(const QByteArray &cleartext, QString *error) {
    const auto path = credentialPath();
    if (!path.isNull() || qEnvironmentVariableIsSet("LINKDESK_PASSPHRASE_FILE"))
        return passwordEnvelope(cleartext, true, path, error);
    return keyring(QUuid::createUuid().toByteArray(QUuid::WithoutBraces), cleartext, error);
}

QByteArray keyProtection::unprotect(const QByteArray &ciphertext, QString *error) {
    if (ciphertext.startsWith(passwordHeader))
        return passwordEnvelope(ciphertext, false, credentialPath(), error);
    if (ciphertext.startsWith(keyringHeader)) {
        const auto id = ciphertext.mid(keyringHeader.size());
        const auto uuid = QUuid::fromString(QString::fromLatin1(id));
        if (!uuid.isNull() && id == uuid.toByteArray(QUuid::WithoutBraces))
            return keyring(id, { }, error);
    }
    return fail(error, QStringLiteral("无法识别 Linux 设备密钥文件格式"));
}
