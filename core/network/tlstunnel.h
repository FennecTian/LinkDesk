// 终端之间的 TLS 会话。Router 把下一跳转交的密文字节交给 input()，再把应答密文沿原路径送回。
#pragma once
#include "identity.h"
#include <memory>

// 在中继传来的字节流之上构建 TLS 1.3。一个 TlsTunnel 属于一条从源到目标的路由。
class TlsTunnel {
public:
    TlsTunnel();
    ~TlsTunnel();
    // client=true 的一方首先产生 ClientHello。两端须已独立固定对方证书公钥。
    // start() 会丢弃上一次会话状态。成功表示已开始握手，ready() 才表示可以提交业务明文。
    bool start(const Identity &self, const QByteArray &peerCertificate, bool client, QString *error);
    // ciphertext 可为一段握手记录或应用记录的片段。返回 false 时上层可用 error 判断失败原因。
    bool input(const QByteArray &ciphertext, QString *error);
    // 把明文交给本端 TLS 加密。成功后用 takeCiphertext() 取出本次产生的记录。
    bool write(const QByteArray &plaintext, QString *error);
    // 取走待发的握手或业务密文。空数组表示本轮无需向对端写入。
    QByteArray takeCiphertext();
    // 取走已认证并解密的字节。业务帧可能跨多次输入，由 Router 继续拼接。
    QByteArray takePlaintext();
    bool ready() const;

private:
    struct State;
    std::unique_ptr<State> d;
};
