// 设备身份接口。Transport 用它配置邻居 TLS，Router 和 Topology 用同一身份签名和验签。
// 共享身份目录的网络范围沿用同一个 UUID 和公钥，各自的邻居权限仍由 Transport 管理。
#pragma once

#include <QByteArray>
#include <QSslCertificate>
#include <QSslKey>
#include <QString>

// 每份设备资料持有独立身份。签名与认证只在拥有 Identity 的引擎线程调用。
class Identity {
public:
    // 资料初次打开时生成 P-256 密钥、UUID 与自签证书，使用当前平台的凭据保护后原子落盘。
    // directory 指向设备身份目录。已有文件解封失败时保留原件，false 的原因经 error 返回。
    bool open(const QString &directory, QString *error);
    // UUID 用来关联设备记录，fingerprint() 给配对界面显示完整的公钥 SHA-256。
    QString id() const;
    QString fingerprint() const;
    // DER 是可传给对端的二进制证书。下面两个 Qt 对象供本机 QSslConfiguration 装入证书和私钥。
    QByteArray certificateDer() const;
    QSslCertificate certificate() const;
    QSslKey privateKey() const;
    // 签名覆盖调用者提供的全部字节。失败时返回空数组，Topology 会在保存新快照前检查签名。
    QByteArray sign(const QByteArray &bytes) const;
    // 用 der 内的公钥核验签名。信任哪张证书由握手或拓扑层依据已保存的指纹决定。
    static bool verify(const QByteArray &der, const QByteArray &bytes, const QByteArray &signature);
    // 身份编号取自自签证书 CN，指纹取自 SubjectPublicKeyInfo 的 SHA-256。
    static QString idFromCertificate(const QByteArray &der);
    static QString fingerprintOf(const QByteArray &der);

private:
    // 内存中分别保存证书 DER、解封后的私钥 PEM。两者作为同一份身份一起封存。
    QByteArray m_certificate;
    QByteArray m_pem;
};
