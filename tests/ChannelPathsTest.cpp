#include "core/network/ChannelPaths.h"
#include "TestCredential.h"
#include "core/network/transport.h"
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QtTest>
#include <atomic>

class ChannelPathsTest : public QObject {
    Q_OBJECT
    TestCredential credential;
private slots:
    void initTestCase() { QVERIFY(credential.install()); }

    void migrateLegacyFileOnOpen() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        Transport peer;
        QString error;
        QVERIFY2(peer.open(dir.filePath("peer"), &error), qPrintable(error));
        const auto id = peer.identity().id();
        const QVariantMap policy { { "sendRateKiB", 19 }, { "strategy", "demand" } };
        const QVariantList endpoints { QVariantMap { { "host", "127.0.0.1" }, { "port", 12345 } },
            QVariantMap { { "host", "::1" }, { "port", 12346 } } };
        const QVariantMap legacy { { "id", id }, { "direct", true }, { "endpoints", endpoints }, { "policy", policy },
            { "certificate", QString::fromLatin1(peer.identity().certificateDer().toBase64()) },
            { "fingerprint", peer.identity().fingerprint() } };
        QFile file(dir.filePath("peers.json"));
        const auto original = QJsonDocument::fromVariant(QVariantMap { { id, legacy } }).toJson();
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(original), original.size());
        file.close();
#ifdef Q_OS_WIN
        // 模拟另一个进程持有不共享删除的读句柄，迁移失败要保留原文件并指出具体路径。
        QVERIFY(file.open(QIODevice::ReadOnly));
        {
            Transport locked;
            QVERIFY(!locked.open(dir.path(), &error));
            QVERIFY2(error.contains(QDir::toNativeSeparators(file.fileName())), qPrintable(error));
        }
        QCOMPARE(file.readAll(), original);
        file.close();
#endif
        QString selected;
        for (int start = 0; start < 2; ++start) {
            Transport net;
            QVERIFY2(net.open(dir.path(), &error), qPrintable(error));
            QCOMPARE(net.trustedCertificate(id), peer.identity().certificateDer());
            const auto record = net.peers().first().toMap();
            const auto paths = record.value("paths").toList();
            QCOMPARE(paths.size(), endpoints.size());
            for (int i = 0; i < endpoints.size(); ++i) {
                QCOMPARE(paths[i].toMap().value("remoteHost"), endpoints[i].toMap().value("host"));
                QCOMPARE(paths[i].toMap().value("remotePort"), endpoints[i].toMap().value("port"));
                QCOMPARE(paths[i].toMap().value("policy").toMap(), policy);
                QCOMPARE(paths[i].toMap().value("useSystemProxy"), false);
            }
            const auto current = record.value("selectedPath").toString();
            QVERIFY(!current.isEmpty());
            if (start)
                QCOMPARE(current, selected);
            selected = current;
        }
    }

    void migrationAndRanking() {
        const QVariantMap policy { { "sendRateKiB", 19 }, { "strategy", "keep" } };
        QVariantMap legacy { { "direct", true }, { "id", "peer" }, { "policy", policy },
            { "endpoints",
                QVariantList { QVariantMap { { "host", "127.0.0.1" }, { "port", 12345 } },
                    QVariantMap { { "host", "::1" }, { "port", 12346 } } } } };
        QVERIFY(ChannelPaths::migrate(legacy));
        const auto first = ChannelPaths::selected(legacy);
        QCOMPARE(first.value("remoteHost").toString(), QString("127.0.0.1"));
        QCOMPARE(first.value("policy").toMap(), policy);
        auto paths = legacy.value("paths").toList();
        QCOMPARE(paths.size(), 2);
        QVERIFY(!ChannelPaths::migrate(legacy));
        auto a = first, b = paths[1].toMap();
        a["speedStatus"] = "success";
        a["speedBps"] = 42;
        b["speedStatus"] = "success";
        b["speedBps"] = 42;
        b["policy"] = QVariantMap { };
        paths = { a, b };
        ChannelPaths::project(legacy, paths, a["channelId"].toString());
        QCOMPARE(ChannelPaths::fastest(legacy), b["channelId"].toString());
        a["speedBps"] = 43;
        paths[0] = a;
        legacy["paths"] = paths;
        QCOMPARE(ChannelPaths::fastest(legacy), a["channelId"].toString());
        a["speedStatus"] = "failed";
        b["speedStatus"] = "failed";
        legacy["paths"] = QVariantList { a, b };
        QCOMPARE(ChannelPaths::fastest(legacy), a["channelId"].toString());
    }

    void incomingModePersists() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        Transport peer;
        QString error;
        QVERIFY(peer.open(root.filePath("peer"), &error));
        const auto id = peer.identity().id();
        const auto dir = root.filePath("listener");
        QString key;
        {
            Transport net;
            QVERIFY(net.open(dir, &error));
            QVERIFY(net.importCard(peer.card("client"), true, &error));
            auto selected = [&] { return ChannelPaths::selected(net.peers().first().toMap()); };
            key = selected().value("channelId").toString();
            QVERIFY(selected().value("incomingOnly").toBool());
            QVERIFY(!selected().value("canMeasure").toBool());
            QVERIFY(!net.savePath(id, key, {{"incomingOnly", false}}, &error));
            QVERIFY(net.savePath(id, key, {{"incomingOnly", false}, {"remoteHost", "127.0.0.2"},
                {"remotePort", 48321}, {"policy", QVariantMap{{"strategy", "demand"},
                    {"acceptDial", false}, {"sendRateKiB", 72}}}}, &error));
            QVERIFY(net.policy(id).value("dial").toBool());
            QVERIFY(!net.policy(id).value("acceptDial").toBool());
            QVERIFY(net.savePath(id, key, {{"incomingOnly", true}, {"remoteHost", "invalid"},
                {"remotePort", -1}, {"policy", QVariantMap{{"dial", true}, {"acceptDial", false}}}}, &error));
            QVERIFY(net.setPolicy(id, {{"dial", true}, {"acceptDial", false}}, &error));
            QVERIFY(net.savePath(id, key, {{"remoteHost", "127.0.0.1"}, {"remotePort", 9999}}, &error));
            QVERIFY(!net.policy(id).value("dial").toBool());
            QVERIFY(net.policy(id).value("acceptDial").toBool());
            QVERIFY(net.peers().first().toMap().value("endpoints").toList().isEmpty());
            QVERIFY(selected().value("remoteHost").toString().isEmpty());
            QCOMPARE(selected().value("remotePort").toInt(), 0);
            QVERIFY(!net.testConnection(id, &error));
            QVERIFY(!net.testSpeed(id, key, &error));
            QVERIFY(error.contains("连接后才能测速"));
            QVERIFY(!net.testSpeed({}, {}, &error));
            QVERIFY(!net.savePath(id, {}, {{"incomingOnly", true}}, &error));
        }
        Transport net;
        QVERIFY(net.open(dir, &error));
        auto selected = [&] { return ChannelPaths::selected(net.peers().first().toMap()); };
        QCOMPARE(selected().value("channelId").toString(), key);
        QVERIFY(selected().value("incomingOnly").toBool());
        QVERIFY(peer.listen("127.0.0.1", 0, &error));
        QVERIFY(net.importCard(peer.card("client", "127.0.0.1"), true, &error));
        QVERIFY(selected().value("incomingOnly").toBool());
        QCOMPARE(net.peers().first().toMap().value("paths").toList().size(), 2);
        QVERIFY(!net.testConnection(id, &error));
        QVERIFY(net.savePath(id, key, {{"incomingOnly", false}}, &error));
        QCOMPARE(selected().value("remoteHost").toString(), QString("127.0.0.2"));
        QCOMPARE(selected().value("remotePort").toInt(), 48321);
        QVERIFY(!selected().contains("savedEndpoint"));
        QVERIFY(net.policy(id).value("dial").toBool());
        QVERIFY(!net.policy(id).value("acceptDial").toBool());
        QCOMPARE(net.policy(id).value("sendRateKiB").toInt(), 72);
        QVERIFY(net.savePath(id, {}, {{"incomingOnly", true}}, &error));
        QVERIFY(!net.savePath(id, {}, {}, &error));
    }

    void migrateDisabledIncoming() {
        const auto path = ChannelPaths::make({}, 0, {{"acceptDial", false}, {"sendRateKiB", 22}});
        QVariantMap old {{"direct", true}, {"paths", QVariantList{path}}, {"selectedPath", path.value("channelId")}};
        QVERIFY(ChannelPaths::migrate(old));
        const auto policy = ChannelPaths::selected(old).value("policy").toMap();
        QVERIFY(policy.value("paused").toBool());
        QVERIFY(policy.value("acceptDial").toBool());
        QVERIFY(!policy.value("dial").toBool());
        QCOMPARE(policy.value("sendRateKiB").toInt(), 22);
        QCOMPARE(old.value("policy").toMap(), policy);
        QVERIFY(!ChannelPaths::migrate(old));
    }

    void liveIncomingBandwidth() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        Transport listener, client;
        QString error;
        QVERIFY(listener.open(root.filePath("listener"), &error));
        QVERIFY(client.open(root.filePath("client"), &error));
        QVERIFY(listener.listen("127.0.0.1", 0, &error));
        QVERIFY(client.listen("127.0.0.1", 0, &error));
        const auto id = client.identity().id();
        listener.setChannelDefaults({{"dial", false}, {"acceptDial", false}});
        QVERIFY(listener.importCard(client.card("client", "127.0.0.2"), true, &error));
        auto selected = [&] { return ChannelPaths::selected(listener.peers().first().toMap()); };
        const auto key = selected().value("channelId").toString();
        // 旧地址和拨号源端口均与真实入站连接不符，来访方凭原来的证书从另一地址连入。
        QVERIFY(listener.savePath(id, key, {{"localPort", 12345}}, &error));
        QVERIFY(listener.savePath(id, key, {{"incomingOnly", true}}, &error));
        QCOMPARE(selected().value("localPort").toInt(), 12345);
        QVERIFY(client.importCard(listener.card("listener", "127.0.0.1"), true, &error));
        QTRY_VERIFY_WITH_TIMEOUT(selected().value("canMeasure").toBool(), 8000);
        QSignalSpy lost(&listener, &Transport::lost);
        const auto port = selected().value("actualRemotePort");
        for (const auto &path : {key, QString()}) {
            QVERIFY2(listener.testSpeed(id, path, &error), qPrintable(error));
            QTRY_COMPARE_WITH_TIMEOUT(selected().value("speedStatus").toString(), QString("success"), 10000);
            QVERIFY(selected().value("speedBps").toLongLong() > 0);
            QCOMPARE(selected().value("actualRemotePort"), port);
            QCOMPARE(lost.size(), 0);
        }
        const auto last = selected().value("measuredAt");
        QVERIFY(listener.setPolicy(id, {{"paused", true}}, &error));
        QVERIFY(!selected().value("canMeasure").toBool());
        QVERIFY(!listener.testSpeed(id, key, &error));
        QCOMPARE(selected().value("measuredAt"), last);
        // 批量测试应跳过暂时不可用的仅连入通道，并保留其上一次有效的测量结果。
        QVERIFY(listener.savePath(id, {}, {{"remoteHost", "127.0.0.1"}, {"remotePort", client.port()}}, &error));
        QVERIFY(listener.testSpeed(id, {}, &error));
        QTRY_VERIFY_WITH_TIMEOUT(selected().value("channelId").toString() != key, 10000);
        QCOMPARE(selected().value("speedStatus").toString(), QString("success"));
        const auto previous = listener.peers().first().toMap().value("paths").toList().first().toMap();
        QCOMPARE(previous.value("measuredAt"), last);
        QCOMPARE(previous.value("speedStatus").toString(), QString("success"));
    }

    void proxyTunnelAndDeferredSwitch() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QTcpServer proxy;
        QVERIFY(proxy.listen(QHostAddress::LocalHost));
        Transport b;
        QString error;
        QVERIFY(b.open(root.filePath("b"), &error));
        QVERIFY(b.listen("127.0.0.1", 0, &error));
        const QString target = "192.0.2.10";
        const auto dest = b.port(), port = proxy.serverPort();
        Transport a(nullptr, [=](const QNetworkProxyQuery &query) -> QList<QNetworkProxy> {
            if (query.queryType() != QNetworkProxyQuery::TcpSocket || query.peerHostName() != target || query.peerPort() != dest)
                return {};
            return {QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", port), QNetworkProxy::NoProxy};
        });
        QVERIFY(a.open(root.filePath("a"), &error));
        a.setChannelDefaults({{"strategy", "demand"}, {"acceptDial", false}});
        QVERIFY(b.importCard(a.card("A"), true, &error));
        QVERIFY(a.importCard(b.card("B", target), true, &error));
        auto selected = [&] { return ChannelPaths::selected(a.peers().first().toMap()); };
        const auto id = b.identity().id(), key = selected().value("channelId").toString();
        QVERIFY(!a.savePath(id, key, {{"useSystemProxy", "false"}}, &error));
        QVERIFY(a.savePath(id, key, {{"useSystemProxy", true}}, &error));
        const QVariantMap direct{{"remoteHost", target}, {"remotePort", dest}};
        QVERIFY(a.savePath(id, {}, direct, &error));
        QVERIFY(!a.savePath(id, {}, direct, &error));
        const auto other = a.peers().first().toMap().value("paths").toList().last().toMap();
        QVERIFY(!other.value("useSystemProxy").toBool());
        QVERIFY(a.removePath(id, other.value("channelId").toString(), &error));
        // 在局部回环代理上接收 CONNECT，隧道内跑实际的双向身份验证和带宽采样。
        a.connectPeer(id);
        QTRY_VERIFY(proxy.hasPendingConnections());
        auto *client = proxy.nextPendingConnection();
        QTRY_VERIFY(client->peek(4096).contains("\r\n\r\n"));
        QVERIFY(client->readAll().startsWith("CONNECT " + target.toUtf8() + ":" + QByteArray::number(dest) + " "));
        QTcpSocket upstream;
        upstream.connectToHost(QHostAddress::LocalHost, dest);
        QTRY_COMPARE(upstream.state(), QAbstractSocket::ConnectedState);
        connect(client, &QTcpSocket::readyRead, &upstream, [&] { upstream.write(client->readAll()); });
        connect(&upstream, &QTcpSocket::readyRead, client, [&] { client->write(upstream.readAll()); });
        client->write("HTTP/1.1 200 Connection Established\r\n\r\n");
        QTRY_VERIFY(a.isOnline(id));
        QCOMPARE(selected().value("connectionMode"), "http");
        QCOMPARE(selected().value("proxyPort").toUInt(), port);
        QVERIFY(a.testSpeed(id, key, &error));
        QTRY_COMPARE_WITH_TIMEOUT(selected().value("speedStatus").toString(), QString("success"), 10000);
        a.hold(id, "transfer");
        QVERIFY(a.savePath(id, key, {{"useSystemProxy", false}}, &error));
        QVERIFY(a.savePath(id, key, {{"policy", QVariantMap{{"dial", true}, {"paused", false}}}}, &error));
        QVERIFY(selected().value("pendingReconnect").toBool());
        QCOMPARE(selected().value("speedStatus"), "untested");
        QVERIFY(!a.testSpeed(id, key, &error));
        QVERIFY(a.isOnline(id));
        a.release(id, "transfer");
        QTRY_VERIFY(!a.isOnline(id));
    }

    void proxyBindingAndBypass() {
        QTemporaryDir root;
        Transport b;
        QString error;
        QVERIFY(b.open(root.filePath("b"), &error));
        QVERIFY(b.listen("127.0.0.1", 0, &error));
        const auto id = b.identity().id();
        auto bypass = std::make_shared<std::atomic_bool>(false);
        const auto dir = root.filePath("a");
        QString key;
        {
            Transport net;
            QVERIFY(net.open(dir, &error));
            net.setChannelDefaults({{"strategy", "demand"}});
            QVERIFY(net.importCard(b.card("B", "127.0.0.1"), true, &error));
            QVERIFY(b.importCard(net.card("A"), true, &error));
            key = ChannelPaths::selected(net.peers().first().toMap()).value("channelId").toString();
            QVERIFY(net.savePath(id, key, {{"localHost", "127.0.0.1"}, {"useSystemProxy", true}}, &error));
            QVERIFY(net.savePath(id, key, {{"incomingOnly", true}}, &error));
            QVERIFY(net.savePath(id, key, {{"incomingOnly", false}}, &error));
        }
        Transport a(nullptr, [bypass](const QNetworkProxyQuery &) -> QList<QNetworkProxy> {
            if (bypass->load())
                return {QNetworkProxy::NoProxy};
            return {QNetworkProxy(QNetworkProxy::Socks5Proxy, "127.0.0.1", 1080), QNetworkProxy::NoProxy};
        });
        QVERIFY(a.open(dir, &error));
        auto row = [&] { return ChannelPaths::selected(a.peers().first().toMap()); };
        QVERIFY(row().value("useSystemProxy").toBool());
        QVERIFY(a.testSpeed(id, key, &error));
        QTRY_COMPARE(row().value("speedStatus").toString(), QString("failed"));
        QVERIFY(row().value("speedError").toString().contains("源端口"));
        bypass->store(true);
        a.connectPeer(id);
        QTRY_VERIFY(a.isOnline(id));
        QCOMPARE(row().value("connectionMode"), "direct");
        QVERIFY(!row().contains("proxyHost"));
    }

    void selectedSocketAndBandwidth() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        Transport a, b;
        QString error;
        QVERIFY2(a.open(root.filePath("a"), &error), qPrintable(error));
        QVERIFY2(b.open(root.filePath("b"), &error), qPrintable(error));
        QVERIFY(a.listen("127.0.0.1", 0, &error));
        QVERIFY(b.listen("127.0.0.1", 0, &error));
        const auto aid = a.identity().id(), bid = b.identity().id();
        QVERIFY(a.importCard(b.card("B", "127.0.0.1"), true, &error));
        QVERIFY(b.importCard(a.card("A", "127.0.0.1"), true, &error));
        QTRY_VERIFY_WITH_TIMEOUT(a.isOnline(bid) && b.isOnline(aid), 8000);
        auto rows = [&] { return a.peers().first().toMap().value("paths").toList(); };
        QTcpServer vacant;
        QVERIFY(vacant.listen(QHostAddress::LocalHost, 0));
        const auto sourcePort = vacant.serverPort();
        vacant.close();
        QVariantMap settings { { "name", "bound" }, { "localHost", "127.0.0.1" }, { "localPort", sourcePort },
            { "remoteHost", "127.0.0.1" }, { "remotePort", b.port() },
            { "policy", QVariantMap { { "sendRateKiB", 1 }, { "allowSend", false } } } };
        QVERIFY2(a.savePath(bid, { }, settings, &error), qPrintable(error));
        QVERIFY(!a.savePath(bid, { }, settings, &error));
        QCOMPARE(rows().size(), 2);
        const auto bound = rows()[1].toMap().value("channelId").toString();
        QVERIFY2(a.selectPath(bid, bound, &error), qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(rows()[1].toMap().value("online").toBool(), 10000);
        QCOMPARE(rows()[1].toMap().value("actualLocalPort").toUInt(), sourcePort);
        QCOMPARE(rows()[1].toMap().value("actualRemotePort").toUInt(), b.port());
        QCOMPARE(a.policy(bid).value("sendRateKiB").toInt(), 1);
        // 在调用者首次看到成功的状态通知里立即复测，确保结果与按钮可用状态同步。
        bool requestedAgain = false, accepted = false;
        auto changed = connect(&a, &Transport::changed, &a, [&] {
            if (!requestedAgain && rows()[1].toMap().value("speedStatus") == "success") {
                requestedAgain = true;
                accepted = a.testSpeed(bid, bound, &error);
            }
        });
        QVERIFY2(a.testSpeed(bid, bound, &error), qPrintable(error));
        QVERIFY(!a.testSpeed(bid, bound, &error));
        QTRY_VERIFY_WITH_TIMEOUT(requestedAgain, 10000);
        disconnect(changed);
        QVERIFY2(accepted, qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(
            rows()[1].toMap().value("speedStatus").toString(), QString("success"), 10000);
        QVERIFY(rows()[1].toMap().value("speedBps").toLongLong() > 1024);

        // 即使两头暂停业务，经过公钥与范围核验的专用测速会话仍然可以用。
        QVERIFY(b.setPolicy(aid, { { "paused", true } }, &error));
        QVERIFY(a.setPolicy(bid, { { "paused", true } }, &error));
        QTRY_VERIFY(!a.isOnline(bid));
        QVERIFY2(a.testSpeed(bid, rows()[0].toMap().value("channelId").toString(), &error), qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(
            rows()[0].toMap().value("speedStatus").toString(), QString("success"), 10000);
        QVERIFY(!a.isOnline(bid));
        QVERIFY(b.setPolicy(aid, { { "paused", false } }, &error));
        QVERIFY(a.setPolicy(bid, { { "paused", false } }, &error));
        QVERIFY(vacant.listen(QHostAddress::LocalHost, 0));
        const auto unused = vacant.serverPort();
        vacant.close();
        QVERIFY(a.savePath(bid, { }, { { "remoteHost", "127.0.0.1" }, { "remotePort", unused } }, &error));
        QVERIFY2(a.testSpeed(bid, { }, &error), qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(
            rows()[2].toMap().value("speedStatus").toString(), QString("failed"), 20000);
        QTRY_COMPARE_WITH_TIMEOUT(ChannelPaths::selected(a.peers()[0].toMap()).value("channelId").toString(),
            ChannelPaths::fastest(a.peers()[0].toMap()), 6000);
        const auto keep = rows()[0].toMap().value("channelId").toString();
        QVERIFY(a.removePath(bid, bound, &error));
        QCOMPARE(rows().size(), 2);
        QVERIFY(a.removePath(bid, rows()[1].toMap().value("channelId").toString(), &error));
        QVERIFY(a.removePath(bid, keep, &error));
        QVERIFY(!a.neighbors().contains(bid));
        QCOMPARE(a.trustedCertificate(bid), b.identity().certificateDer());
    }
};
QTEST_GUILESS_MAIN(ChannelPathsTest)
#include "ChannelPathsTest.moc"
