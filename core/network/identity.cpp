// 设备身份的生成、保存和核验。初次启动从 generate() 读起，
// 重启时 Identity::open() 从平台身份文件读取原有密钥。
#include "identity.h"
#include "../ProfileFile.h"
#include "../../platform/keyprotection.h"
#include <QCborArray>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QLockFile>
#include <QSaveFile>
#include <QUuid>
#include <memory>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/x509.h>

namespace {
// OpenSSL 对象各有释放函数。把函数放进智能指针，函数提前返回时也会释放已经分配的对象。
template <typename T, auto Free> using Handle = std::unique_ptr<T, decltype(Free)>;

Handle<X509, X509_free> parseCertificate(const QByteArray &der) {
    const auto *cursor = reinterpret_cast<const unsigned char *>(der.constData());
    // d2i_X509 成功时将 cursor 推进到已解析证书的末尾。
    auto *cert = d2i_X509(nullptr, &cursor, der.size());
    // 身份卡必须恰好包含一张 DER 证书。尾随字节会让这里拒绝整段输入。
    if (cert && cursor != reinterpret_cast<const unsigned char *>(der.constData()) + der.size()) {
        X509_free(cert);
        cert = nullptr;
    }
    return { cert, X509_free };
}

bool fail(QString *error, const QString &message) {
    if (error)
        *error = message;
    return false;
}

Handle<EVP_PKEY, EVP_PKEY_free> parsePrivate(const QByteArray &pem) {
    // 内存 BIO 将 QByteArray 交给 OpenSSL 的 PEM 读取器，解析出的密钥另由返回的 Handle 管理。
    Handle<BIO, BIO_free> bio(BIO_new_mem_buf(pem.constData(), int(pem.size())), BIO_free);
    return { bio ? PEM_read_bio_PrivateKey(bio.get(), nullptr, nullptr, nullptr) : nullptr, EVP_PKEY_free };
}

bool generate(QByteArray &der, QByteArray &pem) {
    // prime256v1 即 P-256。私钥留在本机，证书中只写公钥。
    Handle<EVP_PKEY, EVP_PKEY_free> key(
        EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "prime256v1"), EVP_PKEY_free);
    Handle<X509, X509_free> cert(X509_new(), X509_free);
    if (!key || !cert)
        return false;
    // UUID 写入证书主体的 CN，作为设备编号。证书序列号另取随机值。
    const auto uuid = QUuid::createUuid().toString(QUuid::WithoutBraces).toLatin1();
    auto serial = QUuid::createUuid().toRfc4122();
    // 把首字节限制在 1 到 126，保证证书序列号是正数。
    serial[0] = char(1 + (uchar(serial[0]) % 126));
    Handle<BIGNUM, BN_free> bn(
        BN_bin2bn(reinterpret_cast<const unsigned char *>(serial.constData()), int(serial.size()), nullptr),
        BN_free);
    Handle<X509_NAME, X509_NAME_free> name(X509_NAME_new(), X509_NAME_free);
    // 版本字段 2 表示 X.509 v3。起始日回退一天，截止日从当前时间向后取 15 × 365 天。
    if (!bn || !name || !BN_to_ASN1_INTEGER(bn.get(), X509_get_serialNumber(cert.get()))
        || X509_set_version(cert.get(), 2) != 1 || !X509_gmtime_adj(X509_getm_notBefore(cert.get()), -86400)
        || !X509_gmtime_adj(X509_getm_notAfter(cert.get()), 86400L * 365L * 15L)
        || X509_NAME_add_entry_by_txt(name.get(), "CN", MBSTRING_ASC,
               reinterpret_cast<const unsigned char *>(uuid.constData()), int(uuid.size()), -1, 0)
            != 1
        // 签发者取本机证书主体，再用刚生成的私钥对证书签名。配对时另行核对公钥指纹。
        || X509_set_subject_name(cert.get(), name.get()) != 1 || X509_set_issuer_name(cert.get(), name.get()) != 1
        || X509_set_pubkey(cert.get(), key.get()) != 1
        || X509_sign(cert.get(), key.get(), EVP_sha256()) <= 0)
        return false;
    // 第一次编码查询 DER 长度，分配后再把证书编码到输出缓冲区。
    const auto size = i2d_X509(cert.get(), nullptr);
    if (size <= 0)
        return false;
    der.resize(size);
    auto *out = reinterpret_cast<unsigned char *>(der.data());
    if (i2d_X509(cert.get(), &out) != size)
        return false;
    // 内存 BIO 生成私钥 PEM。缓冲区中的字节要在 BIO 离开作用域前复制出来。
    Handle<BIO, BIO_free> bio(BIO_new(BIO_s_mem()), BIO_free);
    if (!bio || PEM_write_bio_PrivateKey(bio.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr) != 1)
        return false;
    const char *buf = nullptr;
    const long length = BIO_get_mem_data(bio.get(), &buf);
    pem = QByteArray(buf, length);
    return !pem.isEmpty();
}
}

bool Identity::open(const QString &directory, QString *error) {
    if (!QDir().mkpath(directory))
        return fail(error, QStringLiteral("无法建立设备资料目录"));
    // 两个范围首次同时启动时，由先持锁的进程写入身份；后一个进程读取同一已提交密钥。
    QLockFile lock(QDir(directory).filePath(QStringLiteral("identity-init.lock")));
    if (!lock.tryLock(5000))
        return fail(error, QStringLiteral("正在初始化设备身份或目录无法写入，请稍后重试"));
    const auto path = QDir(directory).filePath(QLatin1String(keyProtection::fileName));
    // 只要旧文件存在，就按旧身份读取。账户不匹配或资料损坏时返回错误，供用户恢复原身份。
    if (QFile::exists(path)) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return fail(error, ProfileFile::readError(file));
        if (file.size() > 65536)
            return fail(error, QStringLiteral("无法读取设备密钥文件"));
        auto clear = keyProtection::unprotect(file.readAll(), error);
        if (clear.isEmpty())
            return false;
        // 各平台解封后的 CBOR 数组按固定顺序存放证书、私钥。
        const auto pair = QCborValue::fromCbor(clear).toArray();
        if (pair.size() != 2)
            return fail(error, QStringLiteral("设备密钥文件格式错误"));
        m_certificate = pair.at(0).toByteArray();
        m_pem = pair.at(1).toByteArray();
        const auto cert = parseCertificate(m_certificate);
        const auto key = parsePrivate(m_pem);
        // 核对证书内的设备编号及其公钥与私钥的配对关系，避免加载两份不同设备的资料。
        if (!cert || !key || id().isEmpty() || X509_check_private_key(cert.get(), key.get()) != 1)
            return fail(error, QStringLiteral("设备资料的证书与密钥不匹配"));
        return true;
    }
    for (const char *name : keyProtection::identityFiles)
        if (QFile::exists(QDir(directory).filePath(QLatin1String(name))))
            return fail(error, QStringLiteral("此目录含有另一操作系统保护的设备身份，请选择独立的资料目录"));
    if (!generate(m_certificate, m_pem))
        return fail(error, QStringLiteral("OpenSSL 无法生成 P-256 设备身份"));
    // 证书和私钥装进同一个受保护的数据块，一次提交，避免下次启动时两者版本不一致。
    const auto blob = keyProtection::protect(QCborValue(QCborArray { m_certificate, m_pem }).toCbor(), error);
    if (blob.isEmpty())
        return false;
    // QSaveFile 先写临时文件，完整提交后其他范围才读得到。
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return fail(error, ProfileFile::writeError(file));
#ifdef Q_OS_LINUX
    if (!file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner))
        return fail(error, QStringLiteral("无法将设备密钥文件权限设置为 0600"));
#endif
    if (file.write(blob) != blob.size() || !file.commit())
        return fail(error, ProfileFile::writeError(file));
    return true;
}

QString Identity::id() const { return idFromCertificate(m_certificate); }
QString Identity::fingerprint() const { return fingerprintOf(m_certificate); }
QByteArray Identity::certificateDer() const { return m_certificate; }
QSslCertificate Identity::certificate() const { return QSslCertificate(m_certificate, QSsl::Der); }
QSslKey Identity::privateKey() const { return QSslKey(m_pem, QSsl::Ec, QSsl::Pem, QSsl::PrivateKey); }

QString Identity::idFromCertificate(const QByteArray &der) {
    if (der.isEmpty() || der.size() > 8192)
        return { };
    const auto cert = parseCertificate(der);
    // 自签证书的主体与签发者必须相同，再用证书公钥验证自签名并检查生效、失效时间。
    if (!cert || X509_NAME_cmp(X509_get_subject_name(cert.get()), X509_get_issuer_name(cert.get())) != 0
        || X509_verify(cert.get(), X509_get0_pubkey(cert.get())) != 1
        || X509_cmp_current_time(X509_get0_notBefore(cert.get())) >= 0
        || X509_cmp_current_time(X509_get0_notAfter(cert.get())) <= 0)
        return { };
    // 从 CN 读取标准 36 字符 UUID。空值、长度错误和无效编号均不作为身份使用。
    char cn[128] { };
    const int size
        = X509_NAME_get_text_by_NID(X509_get_subject_name(cert.get()), NID_commonName, cn, sizeof(cn));
    const auto uuid = QUuid::fromString(QString::fromLatin1(cn, qMax(size, 0)));
    return uuid.isNull() || size != 36 ? QString() : uuid.toString(QUuid::WithoutBraces);
}

QString Identity::fingerprintOf(const QByteArray &der) {
    const auto cert = parseCertificate(der);
    if (!cert)
        return { };
    // SPKI 包含公钥算法和公钥值。证书序列号或有效期变化不会影响配对指纹。
    auto *spki = X509_get_X509_PUBKEY(cert.get());
    const int size = i2d_X509_PUBKEY(spki, nullptr);
    if (size <= 0)
        return { };
    QByteArray encoded(size, Qt::Uninitialized);
    auto *out = reinterpret_cast<unsigned char *>(encoded.data());
    i2d_X509_PUBKEY(spki, &out);
    // 对 SPKI 的 DER 字节取 SHA-256，以大写十六进制供身份卡展示及逐字比较。
    return QString::fromLatin1(
        QCryptographicHash::hash(encoded, QCryptographicHash::Sha256).toHex().toUpper());
}

QByteArray Identity::sign(const QByteArray &bytes) const {
    auto key = parsePrivate(m_pem);
    Handle<EVP_MD_CTX, EVP_MD_CTX_free> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    size_t size = 0;
    // 输出指针传空可以查询签名所需的缓冲区上限，下一次调用才把签名写入缓冲区。
    if (!ctx || !key || EVP_DigestSignInit(ctx.get(), nullptr, EVP_sha256(), nullptr, key.get()) != 1
        || EVP_DigestSign(ctx.get(), nullptr, &size,
               reinterpret_cast<const unsigned char *>(bytes.constData()), bytes.size())
            != 1)
        return { };
    QByteArray signature(qsizetype(size), Qt::Uninitialized);
    if (EVP_DigestSign(ctx.get(), reinterpret_cast<unsigned char *>(signature.data()), &size,
            reinterpret_cast<const unsigned char *>(bytes.constData()), bytes.size())
        != 1)
        return { };
    // ECDSA 的 DER 签名长度可变，返回前按本次写入长度裁剪。
    signature.resize(qsizetype(size));
    return signature;
}

bool Identity::verify(const QByteArray &der, const QByteArray &bytes, const QByteArray &signature) {
    const auto cert = parseCertificate(der);
    Handle<EVP_MD_CTX, EVP_MD_CTX_free> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    // 验签必须使用原始字节。拓扑接收端因此保留发送方编码好的 body，再解析其中的字段。
    return cert && ctx && !signature.isEmpty()
        && EVP_DigestVerifyInit(ctx.get(), nullptr, EVP_sha256(), nullptr, X509_get0_pubkey(cert.get())) == 1
        && EVP_DigestVerify(ctx.get(), reinterpret_cast<const unsigned char *>(signature.constData()),
               signature.size(), reinterpret_cast<const unsigned char *>(bytes.constData()), bytes.size())
        == 1;
}
