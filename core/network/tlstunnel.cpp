// 内层 TLS 的读写过程。两端运行 OpenSSL，中继沿已批准路径转交 TLS 字节。Router 负责把它们分装成逐跳帧。
#include "tlstunnel.h"
#include <array>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>

namespace {
// 每级路由逐包驱动内存 BIO，限制单次输入和等待上层取走的输出。
constexpr qsizetype bufferLimit = 2 * 1024 * 1024;
bool fail(QString *error, const QString &reason) {
    if (error)
        *error = reason;
    return false;
}
}

struct TlsTunnel::State {
    // ctx 保存证书和验证方式，tls 代表这一条连接的实际握手与加解密状态。
    SSL_CTX *ctx = nullptr;
    SSL *tls = nullptr;
    QString peerId;
    QString fingerprint;
    // clear 累积已解密的字节，等 Router 取走后才继续拼业务帧。
    QByteArray clear;
    bool failed = false;
    ~State() {
        SSL_free(tls); // SSL_set_bio 已把两个 BIO 的所有权转交给 SSL。
        SSL_CTX_free(ctx);
    }

    static int checkPeer(X509_STORE_CTX *store, void *userdata) {
        // userdata 指回 start() 时注册的会话状态，其中保存这次目的终端的 UUID 和指纹。
        const auto &self = *static_cast<State *>(userdata);
        X509 *cert = X509_STORE_CTX_get0_cert(store);
        // 先问 OpenSSL 证书的编码长度，超过 8 KiB 的证书直接拒绝，与 Identity 的证书长度限制一致。
        const int size = cert ? i2d_X509(cert, nullptr) : 0;
        if (size <= 0 || size > 8192)
            return 0;
        QByteArray der(size, Qt::Uninitialized);
        auto *out = reinterpret_cast<unsigned char *>(der.data());
        i2d_X509(cert, &out);
        // 中继只转发 TLS 记录。握手仅认可用户独立核验过的目标公钥与编号。
        return Identity::idFromCertificate(der) == self.peerId
            && Identity::fingerprintOf(der) == self.fingerprint;
    }

    bool result(int ret, QString *error) {
        if (ret > 0)
            return true;
        // WANT_READ 或 WANT_WRITE 表示 TLS 还在等待输入或输出。保留当前状态，上层可以再次驱动握手或读写。
        const int code = SSL_get_error(tls, ret);
        if (code == SSL_ERROR_WANT_READ || code == SSL_ERROR_WANT_WRITE)
            return true;
        failed = true;
        return fail(error,
            QStringLiteral("端到端 TLS 握手或数据核验失败（%1）")
                .arg(QString::fromLatin1(ERR_reason_error_string(ERR_peek_last_error()))));
    }

    bool pump(QString *error) {
        // 清除本线程上一轮留下的 OpenSSL 错误，以便 result() 读取这次 SSL 调用的错误。
        ERR_clear_error();
        if (!SSL_is_init_finished(tls) && !result(SSL_do_handshake(tls), error))
            return false;
        // 一轮握手可能只发出了应答。上层取走应答后，等对端继续握手才会得到明文。
        if (!SSL_is_init_finished(tls))
            return true;
        std::array<char, 16384> block;
        for (;;) {
            ERR_clear_error();
            // 按 16 KiB 读取目前能解密的字节，直至 OpenSSL 需要更多密文。
            const int n = SSL_read(tls, block.data(), int(block.size()));
            if (n <= 0)
                return result(n, error);
            // 2 MiB 是本地待取明文的上限。每次检查把将要追加的字节也算进去。
            if (clear.size() + n > bufferLimit) {
                failed = true;
                return fail(error, QStringLiteral("端到端明文接收队列已满"));
            }
            clear.append(block.data(), n);
        }
    }
};

TlsTunnel::TlsTunnel()
    : d(std::make_unique<State>()) { }
TlsTunnel::~TlsTunnel() = default;

bool TlsTunnel::start(const Identity &self, const QByteArray &peer, bool client, QString *error) {
    // 创建新 State 会释放旧 SSL 对象及其 BIO。本次路由重新核验指定终端。
    d = std::make_unique<State>();
    d->peerId = Identity::idFromCertificate(peer);
    d->fingerprint = Identity::fingerprintOf(peer);
    if (d->peerId.isEmpty() || d->fingerprint.isEmpty())
        return fail(error, QStringLiteral("请先核对并导入终端身份"));
    // 把最低、最高协议版本都设为 TLS 1.3，使两端只按此版本协商。
    d->ctx = SSL_CTX_new(TLS_method());
    if (!d->ctx || !SSL_CTX_set_min_proto_version(d->ctx, TLS1_3_VERSION)
        || !SSL_CTX_set_max_proto_version(d->ctx, TLS1_3_VERSION))
        return fail(error, QStringLiteral("无法创建 TLS 1.3 隧道"));
    // 从本机身份中恢复证书和私钥，据此配置 OpenSSL。握手会向对端出示证书并用本机私钥签名。
    const auto der = self.certificateDer();
    const auto *p = reinterpret_cast<const unsigned char *>(der.constData());
    std::unique_ptr<X509, decltype(&X509_free)> cert(d2i_X509(nullptr, &p, der.size()), X509_free);
    const auto pem = self.privateKey().toPem();
    std::unique_ptr<BIO, decltype(&BIO_free)> pemBio(
        BIO_new_mem_buf(pem.constData(), int(pem.size())), BIO_free);
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
        pemBio ? PEM_read_bio_PrivateKey(pemBio.get(), nullptr, nullptr, nullptr) : nullptr, EVP_PKEY_free);
    if (!cert || !key || SSL_CTX_use_certificate(d->ctx, cert.get()) != 1
        || SSL_CTX_use_PrivateKey(d->ctx, key.get()) != 1)
        return fail(error, QStringLiteral("无法装入端到端 TLS 证书或密钥"));
    // 两端都要出示证书。checkPeer() 负责把握手收到的证书与该路由的终端身份比对。
    SSL_CTX_set_verify(d->ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, nullptr);
    SSL_CTX_set_cert_verify_callback(d->ctx, State::checkPeer, d.get());
    SSL_CTX_set_num_tickets(d->ctx, 0);
    d->tls = SSL_new(d->ctx);
    // 输入 BIO 接收转发来的密文。输出 BIO 暂存待转发的握手应答或加密记录。
    auto *in = BIO_new(BIO_s_mem());
    auto *out = BIO_new(BIO_s_mem());
    if (!d->tls || !in || !out) {
        BIO_free(in);
        BIO_free(out);
        return fail(error, QStringLiteral("无法分配 TLS 记录队列"));
    }
    // 绑定成功后由 SSL_free() 释放两个 BIO。绑定前的分配失败才由上面的分支分别释放。
    SSL_set_bio(d->tls, in, out);
    // 发送者发起握手，目标等待 ClientHello。两种角色都由 pump() 推进一步。
    if (client)
        SSL_set_connect_state(d->tls);
    else
        SSL_set_accept_state(d->tls);
    return d->pump(error);
}

bool TlsTunnel::ready() const { return d->tls && !d->failed && SSL_is_init_finished(d->tls); }

bool TlsTunnel::input(const QByteArray &bytes, QString *error) {
    // 将已有但尚未消费的密文与本次输入合计，控制输入 BIO 的占用。
    if (!d->tls || d->failed || bytes.size() > bufferLimit
        || qsizetype(BIO_ctrl_pending(SSL_get_rbio(d->tls))) + bytes.size() > bufferLimit)
        return fail(error, QStringLiteral("端到端密文输入无效"));
    if (!bytes.isEmpty()
        && BIO_write(SSL_get_rbio(d->tls), bytes.constData(), int(bytes.size())) != bytes.size())
        return fail(error, QStringLiteral("写入 TLS 记录失败"));
    // 新字节可能补全一次握手，也可能补全业务记录。两种情况都沿 pump() 处理。
    return d->pump(error);
}

bool TlsTunnel::write(const QByteArray &bytes, QString *error) {
    // 握手完成且待发空间足够时才接受本次写入，失败原因通过 error 返回给 Router。
    if (!ready() || qsizetype(BIO_ctrl_pending(SSL_get_wbio(d->tls))) + bytes.size() > bufferLimit)
        return fail(error, QStringLiteral("端到端发送队列忙或握手未完成"));
    if (bytes.isEmpty())
        return true;
    ERR_clear_error();
    const int written = SSL_write(d->tls, bytes.constData(), int(bytes.size()));
    if (written == bytes.size())
        return true;
    if (written <= 0 && !d->result(written, error))
        return false;
    return fail(error, QStringLiteral("端到端 TLS 等待底层转发"));
}

QByteArray TlsTunnel::takeCiphertext() {
    if (!d->tls)
        return { };
    // 握手和加密结果均在写 BIO 中。按实际可读长度取走，由调用者送给下一跳。
    auto *bio = SSL_get_wbio(d->tls);
    const size_t size = BIO_ctrl_pending(bio);
    if (size == 0)
        return { };
    QByteArray data(qsizetype(size), Qt::Uninitialized);
    const int n = BIO_read(bio, data.data(), int(size));
    data.resize(qMax(0, n));
    return data;
}

// 交换为空数组会清空本地待取明文，同一段已解密字节只会交给上层一次。
QByteArray TlsTunnel::takePlaintext() { return std::exchange(d->clear, { }); }
