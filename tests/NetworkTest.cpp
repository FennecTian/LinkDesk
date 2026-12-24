#include "TestCredential.h"
#include "core/network/tlstunnel.h"
#include "core/network/transport.h"
#include "core/protocol/wire.h"
#include "platform/keyprotection.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QHostInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkInterface>
#include <QNetworkProxy>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QtEndian>
#include <functional>

using namespace Qt::StringLiterals;

namespace {
bool until(const std::function<bool()> &predicate, int timeoutMs = 10000) {
    QElapsedTimer clock;
    clock.start();
    while (!predicate() && clock.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 15);
        QThread::msleep(2);
    }
    return predicate();
}

#define VERIFY(expr)                                                                                         \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            qCritical() << __LINE__ << #expr << error;                                                       \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QString error;
    const auto args = app.arguments();
    if (args.size() == 3 && args[1] == u"--identity") {
        Identity id;
        VERIFY(id.open(args[2], &error));
        QFile out;
        VERIFY(out.open(stdout, QIODevice::WriteOnly));
        out.write(id.fingerprint().toLatin1());
        return 0;
    }
    QTemporaryDir root;
    VERIFY(root.isValid());
    TestCredential credential;
    VERIFY(credential.install());
    // 共用设备资料的两个范围同时首次启动时，都必须读到同一把私钥。
    QProcess firstProfile, secondProfile;
    const QStringList shared { u"--identity"_s, root.filePath(u"shared"_s) };
    firstProfile.start(app.applicationFilePath(), shared);
    secondProfile.start(app.applicationFilePath(), shared);
    VERIFY(firstProfile.waitForFinished() && secondProfile.waitForFinished());
    VERIFY(firstProfile.exitCode() == 0 && secondProfile.exitCode() == 0);
    auto firstPin = firstProfile.readAllStandardOutput();
    VERIFY(firstPin.size() == 64 && firstPin == secondProfile.readAllStandardOutput());

    // Qt 自动让 localhost 和回环 IP 绕过应用代理。优先使用本机网卡的 IPv4，只有回环时用本机主机名拨号。
    QHostAddress bindAddress = QHostAddress::LocalHost;
    for (const auto &address : QNetworkInterface::allAddresses()) {
        if (address.protocol() == QAbstractSocket::IPv4Protocol && !address.isLoopback()) {
            bindAddress = address;
            break;
        }
    }
    const auto peerHost = bindAddress.isLoopback() ? QHostInfo::localHostName() : bindAddress.toString();
    QTcpServer proxyServer;
    proxyServer.setProxy(QNetworkProxy::NoProxy);
    VERIFY(proxyServer.listen(QHostAddress::LocalHost, 0));
    const QNetworkProxy proxy(QNetworkProxy::HttpProxy, u"127.0.0.1"_s, proxyServer.serverPort());
    QNetworkProxy::setApplicationProxy(proxy);
    // 用普通套接字证明该地址确实走代理。收到 CONNECT 后结束对照，后续邻居拨号和首次配对均应绕过它。
    QTcpSocket control;
    control.connectToHost(peerHost, proxyServer.serverPort());
    VERIFY(until([&] { return proxyServer.hasPendingConnections(); }));
    auto *proxyClient = proxyServer.nextPendingConnection();
    VERIFY(until([&] { return proxyClient->canReadLine(); }));
    const auto connectLine = proxyClient->readLine().trimmed();
    VERIFY(connectLine.startsWith("CONNECT " + peerHost.toLatin1() + ':'));
    qInfo() << "Default Qt socket reached the test HTTP proxy:" << connectLine;
    control.abort();
    proxyClient->deleteLater();

    Transport a, b, c;
    VERIFY(a.open(root.filePath(u"a"_s), &error));
    VERIFY(b.open(root.filePath(u"b"_s), &error));
    VERIFY(c.open(root.filePath(u"c"_s), &error));
    VERIFY(a.listen(bindAddress.toString(), 0, &error));
    VERIFY(b.listen(bindAddress.toString(), 0, &error));
    VERIFY(c.listen(bindAddress.toString(), 0, &error));
    Identity same;
    VERIFY(same.open(root.filePath(u"a"_s), &error));
    VERIFY(a.identity().id() == same.id());
    VERIFY(a.identity().fingerprint() == same.fingerprint());
    QFile privateFile(QDir(root.filePath(u"a"_s)).filePath(QLatin1String(keyProtection::fileName)));
    VERIFY(privateFile.open(QIODevice::ReadOnly));
    const auto protectedIdentity = privateFile.readAll();
    VERIFY(!protectedIdentity.contains("PRIVATE KEY"));
#ifdef Q_OS_LINUX
    // 错口令、被修改的认证标签、过宽权限都要报错。再用 systemd 的文件名读取同一份身份。
    const auto credentialPath = qgetenv("LINKDESK_PASSPHRASE_FILE");
    TestCredential wrongCredential;
    VERIFY(wrongCredential.install());
    Identity retry;
    VERIFY(!retry.open(root.filePath(u"a"_s), &error));
    VERIFY(privateFile.seek(0) && privateFile.readAll() == protectedIdentity);
    qunsetenv("LINKDESK_PASSPHRASE_FILE");
    const auto path = QFile::decodeName(credentialPath);
    VERIFY(qputenv("CREDENTIALS_DIRECTORY", QFile::encodeName(QFileInfo(path).absolutePath())));
    VERIFY(retry.open(root.filePath(u"a"_s), &error) && retry.id() == same.id());
    auto damaged = protectedIdentity;
    damaged[damaged.size() - 1] = char(damaged.back() ^ 1);
    VERIFY(keyProtection::unprotect(damaged, &error).isEmpty());
    VERIFY(QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ReadOther));
    VERIFY(!retry.open(root.filePath(u"a"_s), &error));
    VERIFY(QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner));
    VERIFY(qputenv("LINKDESK_PASSPHRASE_FILE", credentialPath));
    error.clear();
#endif
    const auto der = a.identity().certificateDer();
    const auto signature = a.identity().sign("route");
    VERIFY(Identity::verify(der, "route", signature));
    VERIFY(!Identity::verify(der, "other", signature));

    const auto aCard = a.card(u"甲"_s, peerHost);
    const auto bCard = b.card(u"乙"_s, peerHost);
    const auto aId = a.identity().id();
    const auto bId = b.identity().id();
    const auto cId = c.identity().id();
    VERIFY(Transport::inspectCard(aCard, &error).value(u"id"_s) == aId);
    auto bad = QJsonDocument::fromJson(aCard.toUtf8()).object();
    bad[u"fingerprint"_s] = QString(64, u'0');
    VERIFY(!b.importCard(QString::fromUtf8(QJsonDocument(bad).toJson()), true, &error));
    VERIFY(b.neighbors().isEmpty());

    VERIFY(a.importCard(bCard, true, &error));
    VERIFY(b.importCard(aCard, true, &error));
    QObject::connect(&a, &Transport::diagnostic, [](const QString &, const QString &why) { qInfo() << why; });
    QObject::connect(&b, &Transport::diagnostic, [](const QString &, const QString &why) { qInfo() << why; });
    VERIFY(until([&] { return a.isOnline(bId) && b.isOnline(aId); }));
    VERIFY(!proxyServer.hasPendingConnections());
    // 两端同时拨号和反拨，稳定后用同一 TLS 信道分别向对端写入。
    VERIFY(until([&] {
        const auto p = a.peers().first().toMap();
        return p.contains(u"inbound"_s) && p.contains(u"outbound"_s);
    }));
    QCborMap frame { { u"message"_s, u"测试"_s } };
    int delivered = 0;
    QObject::connect(&b, &Transport::received, [&](const QString &id, const QCborMap &value) {
        if (id == aId && value == frame)
            ++delivered;
    });
    QObject::connect(&a, &Transport::received, [&](const QString &id, const QCborMap &value) {
        if (id == bId && value == frame)
            ++delivered;
    });
    VERIFY(a.send(bId, frame) && b.send(aId, frame));
    VERIFY(until([&] { return delivered == 2; }));
    // 同一条连接的两个方向各自使用收件方时钟。断开重连会更换时钟编号。
    const auto firstClock = a.outgoingClock(bId);
    VERIFY(!firstClock.id.isEmpty() && firstClock.id != b.outgoingClock(aId).id);
    VERIFY(b.incomingClock(aId).accepts(firstClock.id, firstClock.deadline()));
    VERIFY(a.incomingClock(bId).accepts(b.outgoingClock(aId).id, b.outgoingClock(aId).deadline()));
    VERIFY(a.importCard(c.card(u"丙"_s), false, &error));
    VERIFY(!a.neighbors().contains(cId) && !a.trustedCertificate(cId).isEmpty());
    VERIFY(b.removeChannel(aId, &error));
    VERIFY(!b.trustedCertificate(aId).isEmpty());
    VERIFY(until([&] { return !a.isOnline(bId) && !b.isOnline(aId); }));
    VERIFY(!b.neighbors().contains(aId));
    VERIFY(b.setBlocked(aId, true, &error));
    VERIFY(b.trustedCertificate(aId).isEmpty());
    VERIFY(b.setBlocked(aId, false, &error));
    VERIFY(b.importCard(aCard, true, &error));
    VERIFY(until([&] { return a.isOnline(bId) && b.isOnline(aId); }));
    VERIFY(!b.incomingClock(aId).accepts(firstClock.id, firstClock.deadline()));
    VERIFY(b.incomingClock(aId).accepts(a.outgoingClock(bId).id, a.outgoingClock(bId).deadline()));

    TlsTunnel client, server;
    VERIFY(client.start(a.identity(), b.identity().certificateDer(), true, &error));
    VERIFY(server.start(b.identity(), a.identity().certificateDer(), false, &error));
    for (int i = 0; i < 5 && (!client.ready() || !server.ready()); ++i) {
        VERIFY(server.input(client.takeCiphertext(), &error));
        VERIFY(client.input(server.takeCiphertext(), &error));
    }
    VERIFY(client.ready() && server.ready());
    const QByteArray message("content known only to sender and recipient");
    VERIFY(client.write(message, &error));
    const auto ciphertext = client.takeCiphertext();
    VERIFY(!ciphertext.contains(message));
    VERIFY(server.input(ciphertext, &error));
    VERIFY(server.takePlaintext() == message);
    TlsTunnel wrongClient, otherServer;
    VERIFY(wrongClient.start(a.identity(), c.identity().certificateDer(), true, &error));
    VERIFY(otherServer.start(b.identity(), a.identity().certificateDer(), false, &error));
    VERIFY(otherServer.input(wrongClient.takeCiphertext(), &error));
    VERIFY(!wrongClient.input(otherServer.takeCiphertext(), &error));
    VERIFY(!wrongClient.ready());

    // 全新邻居用五分钟邀请申请。未批准时只有配对控制流，不能写业务记录。
    auto invite = c.createInvite(u"丙"_s, peerHost, &error);
    VERIFY(!invite.isEmpty() && a.requestPair(invite, u"甲"_s, &error));
    VERIFY(until([&] { return c.pairRequests().size() == 1; }));
    VERIFY(!proxyServer.hasPendingConnections());
    VERIFY(!c.isOnline(aId) && !c.neighbors().contains(aId));
    auto request = c.pairRequests().first().toMap();
    VERIFY(request.value(u"fingerprint"_s) == a.identity().fingerprint());
    VERIFY(c.answerPair(request.value(u"requestId"_s).toString(), false, &error));
    VERIFY(until([&] { return c.pairRequests().isEmpty(); }));
    VERIFY(!c.neighbors().contains(aId));
    VERIFY(b.requestPair(invite, u"乙"_s, &error));
    VERIFY(until([&] { return c.pairRequests().size() == 1; }));
    request = c.pairRequests().first().toMap();
    VERIFY(c.answerPair(request.value(u"requestId"_s).toString(), true, &error));
    VERIFY(until([&] { return c.isOnline(bId) && b.isOnline(cId); }));
    int refusals = 0;
    QObject::connect(&a, &Transport::diagnostic, [&](const QString &id, const QString &) {
        if (id == cId)
            ++refusals;
    });
    VERIFY(a.requestPair(invite, u"甲"_s, &error));
    VERIFY(until([&] { return refusals > 0; }));
    VERIFY(c.pairRequests().isEmpty() && !c.neighbors().contains(aId));
    auto expired = QJsonDocument::fromJson(invite.toUtf8()).object();
    expired[u"expires"_s] = 0;
    VERIFY(!a.requestPair(QString::fromUtf8(QJsonDocument(expired).toJson()), u"甲"_s, &error));
    const auto originalPort = a.port();
    VERIFY(!a.listen(bindAddress.toString(), c.port(), &error) && a.port() == originalPort);
    Transport outboundOnly;
    VERIFY(outboundOnly.open(root.filePath(u"outbound-only"_s), &error));
    VERIFY(a.importCard(outboundOnly.card(u"不监听"_s, u"127.0.0.1"_s), true, &error));
    VERIFY(outboundOnly.importCard(aCard, true, &error));
    const auto onlyId = outboundOnly.identity().id();
    VERIFY(until([&] { return a.isOnline(onlyId) && outboundOnly.isOnline(aId); }));
    VERIFY(a.setPolicy(onlyId, { { u"strategy"_s, u"demand"_s }, { u"dial"_s, false } }, &error));
    VERIFY(a.setPolicy(bId, { { u"strategy"_s, u"poll"_s }, { u"pollSeconds"_s, 30 } }, &error));
    VERIFY(!a.policy(onlyId).value(u"dial"_s).toBool() && a.policy(bId).value(u"dial"_s).toBool());
    Transport otherScope;
    otherScope.setScope(u"another"_s);
    VERIFY(otherScope.open(root.filePath(u"another"_s), &error, root.filePath(u"a"_s)));
    VERIFY(otherScope.identity().id() == aId && otherScope.neighbors().isEmpty());
    VERIFY(!otherScope.importCard(aCard, true, &error));
    // 开启空白名单断开已建立的信道，同时保留配对资料。之后只放行明确勾选的设备。
    a.setAllowlist(true, { });
    VERIFY(!a.isOnline(bId) && !a.neighbors().contains(bId) && a.trustedCertificate(bId).isEmpty());
    VERIFY(!a.importCard(bCard, true, &error));
    a.setAllowlist(true, { bId });
    a.connectPeer(bId);
    VERIFY(until([&] { return a.isOnline(bId); }));
    VERIFY(a.trustedCertificate(onlyId).isEmpty());
    VERIFY(a.setBlocked(bId, true, &error));
    VERIFY(!a.isOnline(bId) && a.trustedCertificate(bId).isEmpty());
    a.setAllowlist(false, { });
    VERIFY(a.trustedCertificate(bId).isEmpty() && !a.trustedCertificate(onlyId).isEmpty());

    // 两份全新资料只互知一端的地址。发起方无需预先导入身份卡，接收端批准前不能写入直邻。
    const auto loop = u"127.0.0.1"_s;
    Transport caller, receiver, natClient;
    VERIFY(caller.open(root.filePath(u"address-caller"_s), &error));
    VERIFY(receiver.open(root.filePath(u"address-receiver"_s), &error));
    VERIFY(natClient.open(root.filePath(u"address-nat"_s), &error));
    VERIFY(caller.listen(loop, 0, &error) && receiver.listen(loop, 0, &error));
    caller.setPairingPolicy(u"prompt"_s, u"发起端"_s);
    receiver.setPairingPolicy(u"prompt"_s, u"接收端"_s);
    const auto callerId = caller.identity().id(), receiverId = receiver.identity().id();
    VERIFY(!caller.pairAddress(u"0.0.0.0"_s, receiver.port(), &error));
    VERIFY(caller.pairAddress(loop, receiver.port(), &error));
    VERIFY(until([&] { return !receiver.pairRequests().isEmpty(); }));
    auto pendingAddress = receiver.pairRequests().first().toMap();
    VERIFY(pendingAddress.value(u"method"_s).toString() == u"address" && pendingAddress.value(u"fingerprint"_s) == caller.identity().fingerprint());
    VERIFY(caller.neighbors().isEmpty() && receiver.neighbors().isEmpty());
    VERIFY(receiver.answerPair(pendingAddress.value(u"requestId"_s).toString(), false, &error));
    VERIFY(until([&] { return caller.pairStatus().contains(u"拒绝"); }));
    VERIFY(caller.neighbors().isEmpty() && receiver.neighbors().isEmpty());
    VERIFY(caller.pairAddress(loop, receiver.port(), &error));
    VERIFY(until([&] { return !receiver.pairRequests().isEmpty(); }));
    VERIFY(receiver.answerPair(receiver.pairRequests().first().toMap().value(u"requestId"_s).toString(), true, &error));
    VERIFY(until([&] { return caller.isOnline(receiverId) && receiver.isOnline(callerId); }));
    VERIFY(caller.pairStatus().contains(u"两个方向") && receiver.pairStatus().contains(u"两个方向"));
    // 已建立信道上的出站检测再做一次实际握手，同时保留正在使用的主会话。
    auto dirTime = [&] {
        return caller.peers().first().toMap().value(u"outbound"_s).toMap().value(u"time"_s).toString();
    };
    const auto beforeTest = dirTime();
    int dropped = 0;
    QObject::connect(&caller, &Transport::lost, &caller, [&](const QString &id) { if (id == receiverId) ++dropped; });
    VERIFY(caller.testConnection(receiverId, &error));
    VERIFY(until([&] { return dirTime() != beforeTest; }));
    VERIFY(!dropped && caller.isOnline(receiverId));

    // 客户端在本机监听，但公告端口没有转发服务。反拨会实际失败，随后由客户端重连并双向收发。
    VERIFY(natClient.listen(loop, 0, &error));
    QTcpServer unused;
    unused.setProxy(QNetworkProxy::NoProxy);
    VERIFY(unused.listen(QHostAddress::LocalHost, 0));
    const auto closedPort = unused.serverPort();
    unused.close();
    natClient.setAdvertisedEndpoint(loop, closedPort);
    receiver.setPairingPolicy(u"manual"_s, u"接收端"_s);
    natClient.setPairingPolicy(u"prompt"_s, u"内网设备"_s);
    VERIFY(natClient.pairAddress(loop, receiver.port(), &error));
    VERIFY(until([&] { return natClient.pairStatus() != u"正在连接对方地址" && natClient.pairStatus() != u"已连接，等待对方批准配对"; }));
    VERIFY(receiver.pairRequests().isEmpty() && !receiver.neighbors().contains(natClient.identity().id()));
    receiver.setPairingPolicy(u"auto"_s, u"接收端"_s);
    VERIFY(natClient.pairAddress(loop, receiver.port(), &error));
    VERIFY(until([&] { return natClient.isOnline(receiverId) && receiver.isOnline(natClient.identity().id()); }));
    VERIFY(natClient.pairStatus().contains(u"通过发起方") && receiver.pairRequests().isEmpty());
    const auto oneWay = natClient.peers().first().toMap();
    VERIFY(oneWay.value(u"outbound"_s).toMap().value(u"success"_s).toBool());
    VERIFY(!oneWay.value(u"inbound"_s).toMap().value(u"success"_s).toBool());
    VERIFY(natClient.trustedCertificate(receiverId) == receiver.identity().certificateDer());
    VERIFY(receiver.trustedCertificate(natClient.identity().id()) == natClient.identity().certificateDer());
    bool foundOneWay = false;
    for (const auto &record : receiver.peers()) {
        const auto p = record.toMap();
        if (p.value(u"id"_s) != natClient.identity().id())
            continue;
        const auto reverse = p.value(u"outbound"_s).toMap();
        VERIFY(!reverse.value(u"success"_s).toBool());
        VERIFY(reverse.value(u"endpoint"_s).toString() == u"%1:%2"_s.arg(loop).arg(closedPort));
        VERIFY(p.value(u"endpoints"_s).toList().isEmpty());
        foundOneWay = true;
    }
    VERIFY(foundOneWay && !receiver.testConnection(natClient.identity().id(), &error));
    int natDelivered = 0;
    QObject::connect(&receiver, &Transport::received, &receiver, [&](const QString &id, const QCborMap &value) {
        if (id == natClient.identity().id() && value == frame) ++natDelivered;
    });
    QObject::connect(&natClient, &Transport::received, &natClient, [&](const QString &id, const QCborMap &value) {
        if (id == receiverId && value == frame) ++natDelivered;
    });
    VERIFY(natClient.send(receiverId, frame) && receiver.send(natClient.identity().id(), frame));
    VERIFY(until([&] { return natDelivered == 2; }));

    // 反拨失败只决定初值。后来地址可达时，同一通道可以改由接收方拨号，再切回接受连入。
    const auto natId = natClient.identity().id();
    auto natPath = [&]() -> QVariantMap {
        for (const auto &entry : receiver.peers()) {
            const auto record = entry.toMap();
            if (record.value("id") == natId)
                return record.value("paths").toList().value(0).toMap();
        }
        return {};
    };
    const auto pathId = natPath().value("channelId").toString();
    VERIFY(!pathId.isEmpty() && natPath().value("incomingOnly").toBool() && natPath().value("canMeasure").toBool());
    VERIFY(receiver.testSpeed(natId, pathId, &error));
    VERIFY(until([&] { return natPath().value("speedStatus") == "success"; }));
    VERIFY(!receiver.policy(natId).value("dial").toBool() && receiver.policy(natId).value("acceptDial").toBool());
    VERIFY(natClient.setPolicy(receiverId, {{"dial", false}}, &error));
    VERIFY(receiver.savePath(natId, pathId, {{"incomingOnly", false}, {"remoteHost", loop},
        {"remotePort", natClient.port()}, {"policy", QVariantMap{{"dial", true}, {"acceptDial", false}}}}, &error));
    VERIFY(until([&] { return receiver.isOnline(natId) && natPath().value("actualRemotePort").toInt() == natClient.port(); }));
    VERIFY(!natPath().value("incomingOnly").toBool() && !receiver.policy(natId).value("acceptDial").toBool());
    VERIFY(receiver.savePath(natId, pathId, {{"incomingOnly", true}}, &error));
    VERIFY(!receiver.isOnline(natId) && !receiver.testConnection(natId, &error));
    VERIFY(natClient.setPolicy(receiverId, {{"dial", true}}, &error));
    VERIFY(until([&] { return natPath().value("online").toBool() && natClient.isOnline(receiverId); }));
    VERIFY(natPath().value("channelId") == pathId && natPath().value("incomingOnly").toBool());
    VERIFY(natClient.send(receiverId, frame) && receiver.send(natId, frame));
    VERIFY(until([&] { return natDelivered == 4; }));

    auto data = wire::encode(wire::FrameClass::Application, 1, frame);
    auto part = data.first(7);
    wire::Frame decoded;
    VERIFY(wire::next(part, &decoded) == wire::Decode::NeedBytes);
    part.append(data.mid(7));
    VERIFY(wire::next(part, &decoded) == wire::Decode::Complete && decoded.map == frame && part.isEmpty());
    qToBigEndian(quint32(0xffffffff), data.data());
    VERIFY(wire::next(data, &decoded) == wire::Decode::Invalid);
    VERIFY(QNetworkProxy::applicationProxy() == proxy && !proxyServer.hasPendingConnections());
    qInfo() << "Identity, pin rejection, mTLS, bidirectional frames, re-pair, TLS tunnel, framing passed";
    return 0;
}
