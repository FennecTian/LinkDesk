#include "TestCredential.h"
#include "core/topology/Topology.h"
#include <QTemporaryDir>
#include <QtTest>

// 真实 TLS 信道上的应用层故障注入。中途扣留确认，再放行同轮重发的有效确认。
class TopologyTest final : public QObject {
    Q_OBJECT
    TestCredential credential;
private slots:
    void initTestCase() { QVERIFY(credential.install()); }
    void periodicProbeCanBeStopped() {
        QTemporaryDir root;
        Transport a, b;
        Topology ta(a), tb(b);
        QString error;
        QVERIFY(a.open(root.filePath("a"), &error) && a.listen("127.0.0.1", 0, &error));
        QVERIFY(b.open(root.filePath("b"), &error) && b.listen("127.0.0.1", 0, &error));
        QVERIFY(ta.open(root.filePath("a"), "default", { { "name", "A" } }, &error));
        QVERIFY(tb.open(root.filePath("b"), "default", { { "name", "B" } }, &error));
        QSet<QString> rounds;
        // 不把重连时的增量公告交给拓扑层，避免补探测影响定时触发次数。
        connect(&a, &Transport::received, &ta, [&](const QString &peer, const QCborMap &frame) {
            if (frame.value(QStringLiteral("op")).toString() != "DELTA")
                ta.handle(peer, frame);
        });
        connect(&b, &Transport::received, &tb, [&](const QString &peer, const QCborMap &frame) {
            const auto op = frame.value(QStringLiteral("op")).toString();
            if (op == "EXPLORE")
                rounds.insert(frame.value(QStringLiteral("round")).toString());
            if (op != "DELTA")
                tb.handle(peer, frame);
        });
        QVERIFY(a.importCard(b.card("B", "127.0.0.1"), true, &error));
        QVERIFY(b.importCard(a.card("A", "127.0.0.1"), true, &error));
        QTRY_VERIFY(a.isOnline(b.identity().id()) && b.isOnline(a.identity().id()));
        QVERIFY(rounds.isEmpty());
        // 直接缩短测试计时器。用户设置的最短周期由 Engine 验证。
        ta.setProbeInterval(1);
        QTRY_COMPARE_WITH_TIMEOUT(rounds.size(), 2, 6000);
        ta.setProbeInterval(0);
        QTRY_COMPARE(ta.status(), QStringLiteral("探测完成 · 2 台已确认"));
        QTest::qWait(1200);
        QCOMPARE(rounds.size(), 2);
        const auto manual = ta.probe();
        QTRY_VERIFY(rounds.contains(manual));
    }
    void signedPlatformAnnouncement() {
        const auto expectedPlatform = QSysInfo::kernelType() == "winnt" ? QStringLiteral("windows") : QSysInfo::kernelType();
        QTemporaryDir root;
        Transport local, remote;
        QString error;
        QVERIFY(local.open(root.filePath("local"), &error));
        QVERIFY(remote.open(root.filePath("remote"), &error));
        Topology topology(local);
        QVERIFY(topology.open(root.filePath("local"), "default",
            { { "name", "PC" }, { "customIcon", "file:///private-local.png" } }, &error));
        const auto own = topology.known().value(local.identity().id()).toMap();
        QCOMPARE(own.value("platform").toString(), expectedPlatform);
        QVERIFY(!own.contains("customIcon"));
        const auto peer = remote.identity().id();
        QVERIFY(local.importCard(remote.card("remote"), false, &error));
        QVariantMap body { { "id", peer }, { "version", 1 }, { "name", "remote" }, { "scope", "default" } };
        auto encode = [&] { return QCborMap::fromVariantMap(body).toCborValue().toCbor(); };
        auto announce = [&](const QByteArray &sig) {
            const QVariantMap packet { { "body", encode() }, { "sig", sig },
                { "cert", remote.identity().certificateDer() } };
            return topology.handle(peer,
                QCborMap::fromVariantMap({ { "layer", "topology" }, { "op", "DELTA" }, { "id", peer },
                    { "scope", "default" }, { "pack", packet } }));
        };
        // 旧版公告没有平台字段，仍可沿用身份。新平台由原设备签名，篡改字段会使整份公告失效。
        QVERIFY(announce(remote.identity().sign(encode())));
        QVERIFY(!topology.known().value(peer).toMap().contains("platform"));
        body["version"] = 2;
        body["platform"] = "android";
        const auto signedAndroid = remote.identity().sign(encode());
        body["platform"] = "linux";
        QVERIFY(announce(signedAndroid));
        QCOMPARE(topology.known().value(peer).toMap().value("version").toInt(), 1);
        QVERIFY(announce(remote.identity().sign(encode())));
        QCOMPARE(topology.known().value(peer).toMap().value("platform"), "linux");
        body["version"] = 3;
        body["platform"] = "android";
        QVERIFY(announce(remote.identity().sign(encode())));
        QCOMPARE(topology.known().value(peer).toMap().value("platform"), "android");
    }
    void existingNeighborSeesReconnectedLink() {
        QTemporaryDir root;
        Transport a, b, c;
        Topology ta(a), tb(b);
        QString error;
        auto open = [&](Transport &net, const QString &name) {
            return net.open(root.filePath(name), &error) && net.listen("127.0.0.1", 0, &error);
        };
        QVERIFY2(open(a, "a") && open(b, "b") && open(c, "c"), qPrintable(error));
        QVERIFY(ta.open(root.filePath("a"), "default", { { "name", "A" } }, &error));
        QVERIFY(tb.open(root.filePath("b"), "default", { { "name", "B" } }, &error));
        // 只向 A 交付增量，不让完整探测刚好覆盖缺失的重连公告。
        connect(&a, &Transport::received, &ta, [&](const QString &peer, const QCborMap &frame) {
            if (frame.value(QStringLiteral("op")).toString() == "DELTA")
                ta.handle(peer, frame);
        });
        const auto bid = b.identity().id(), cid = c.identity().id();
        QVERIFY(a.importCard(b.card("B", "127.0.0.1"), true, &error));
        QVERIFY(b.importCard(a.card("A", "127.0.0.1"), true, &error));
        QTRY_VERIFY(a.isOnline(bid) && ta.known().contains(bid));
        QVERIFY(b.importCard(c.card("C", "127.0.0.1"), true, &error));
        QVERIFY(c.importCard(b.card("B", "127.0.0.1"), true, &error));
        QTRY_VERIFY(b.isOnline(cid) && c.isOnline(bid));
        QVERIFY(c.removeChannel(bid, &error));
        auto linkAtA = [&] { return ta.known().value(bid).toMap().value("links").toMap().value(cid).toMap(); };
        QTRY_VERIFY(!b.isOnline(cid) && linkAtA().contains("online") && !linkAtA().value("online").toBool());
        const auto offlineVersion = ta.known().value(bid).toMap().value("version").toLongLong();
        QVERIFY(c.importCard(b.card("B", "127.0.0.1"), true, &error));
        QTRY_VERIFY(b.isOnline(cid) && c.isOnline(bid));
        QTRY_VERIFY_WITH_TIMEOUT(linkAtA().value("online").toBool(), 2500);
        QVERIFY(ta.known().value(bid).toMap().value("version").toLongLong() > offlineVersion);
    }
    void lostConfirmationAndRelease() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        Transport a, b;
        QString error;
        QVERIFY2(a.open(root.filePath("a"), &error), qPrintable(error));
        QVERIFY2(b.open(root.filePath("b"), &error), qPrintable(error));
        QVERIFY(a.listen("127.0.0.1", 0, &error));
        QVERIFY(b.listen("127.0.0.1", 0, &error));
        Topology graphA(a), graphB(b);
        QVERIFY(graphA.open(root.filePath("a"), "default", { { "name", "A" } }, &error));
        QVERIFY(graphB.open(root.filePath("b"), "default", { { "name", "B" } }, &error));
        bool allow = false, dropRelease = true;
        int withheld = 0;
        QCborMap original;
        connect(&a, &Transport::received, &graphA, [&](QString peer, QCborMap f) {
            if (f.value(QStringLiteral("op")).toString() == "APPLIED" && !allow) {
                original = f;
                ++withheld;
                // 独立签名绑定本轮号和摘要；上一轮或更换摘要的确认均不满足收尾条件。
                f.insert(QStringLiteral("digest"), QByteArray("different"));
            }
            if (f.value(QStringLiteral("op")).toString() == "RELEASED" && dropRelease) {
                // 只丢第一份 RELEASED，后续重发才允许根节点收到。
                dropRelease = false;
                return;
            }
            graphA.handle(peer, f);
        });
        connect(&b, &Transport::received, &graphB,
            [&](const QString &peer, const QCborMap &f) { graphB.handle(peer, f); });
        QVERIFY(a.importCard(b.card("B", "127.0.0.1"), true, &error));
        QVERIFY(b.importCard(a.card("A", "127.0.0.1"), true, &error));
        QTRY_VERIFY(a.isOnline(b.identity().id()) && b.isOnline(a.identity().id()));
        const auto round = graphA.probe();
        // 等到至少两次 APPLIED 都被扣留，再观察根仍只确认了自己。
        QTRY_VERIFY_WITH_TIMEOUT(withheld >= 2, 6500);
        QCOMPARE(graphA.status(), QStringLiteral("本轮 2 台 · 已确认 1/2"));
        auto stale = original;
        stale.insert(QStringLiteral("round"), QUuid::createUuid().toString(QUuid::WithoutBraces));
        graphA.handle(b.identity().id(), stale);
        auto bad = original;
        auto marks = bad.value(QStringLiteral("proofs")).toMap();
        marks.insert(b.identity().id(), QByteArray("invalid"));
        bad.insert(QStringLiteral("proofs"), marks);
        graphA.handle(b.identity().id(), bad);
        QVERIFY(!graphA.status().contains("完成"));
        // 此时才放行 B 的有效签名，既有轮次应能自行收尾。
        allow = true;
        QTRY_COMPARE_WITH_TIMEOUT(graphA.status(), QStringLiteral("探测完成 · 2 台已确认"), 7500);
        QVERIFY(!dropRelease);
        QCOMPARE(original.value(QStringLiteral("round")).toString(), round);
        QVERIFY(a.isOnline(b.identity().id())); // 常连仍占用同一信道。
    }

    void indirectTrustOverAuthenticatedNeighbors() {
        QTemporaryDir root;
        Transport a, b, c, d;
        Topology ta(a), tb(b), tc(c), td(d);
        QString error;
        QVariantMap ca { { "name", "A" } }, cc { { "name", "C" } }, cd { { "name", "D" } };
        QCborMap savedOffer;
        bool rejectInvalidSignature = false;
        int dropFinalApproval = 0, dropAutoOffers = 0, dropAutoResult = 0;
        QSet<QString> retriedAutoOffers;
        auto node = [&](Transport &net, Topology &top, const QVariantMap &config) {
            const auto dir = root.filePath(config.value("name").toString());
            if (!net.open(dir, &error) || !net.listen("127.0.0.1", 0, &error)
                || !top.open(dir, "default", config, &error))
                return false;
            connect(&net, &Transport::received, &top,
                [&, receiver = &top](const QString &neighbor, const QCborMap &frame) {
                    if (frame.value(QStringLiteral("layer")).toString() == "indirectTrust") {
                        const auto raw = frame.value(QStringLiteral("body")).toByteArray();
                        const auto body = QCborValue::fromCbor(raw).toMap().toVariantMap();
                        if (receiver == &ta && dropFinalApproval && body.value("phase") == "result"
                            && body.value("pinned").toBool()) {
                            --dropFinalApproval;
                            return;
                        }
                        if (!body.value("manual").toBool() && receiver == &td && dropAutoOffers
                            && body.value("phase") == "offer") {
                            --dropAutoOffers;
                            retriedAutoOffers.insert(body.value("id").toString());
                            return;
                        }
                        if (!body.value("manual").toBool() && receiver == &tc && dropAutoResult
                            && body.value("phase") == "result") {
                            --dropAutoResult;
                            return;
                        }
                        if (receiver == &tc && body.value("phase") == "offer") {
                            savedOffer = frame;
                            if (rejectInvalidSignature) {
                                auto bad = frame;
                                bad.insert(QStringLiteral("sig"), QByteArray("invalid"));
                                receiver->handle(neighbor, bad);
                                return;
                            }
                        }
                    }
                    receiver->handle(neighbor, frame);
                });
            return true;
        };
        QVERIFY2(node(a, ta, ca) && node(b, tb, { { "name", "B" } }) && node(c, tc, cc) && node(d, td, cd),
            qPrintable(error));
        auto link = [&](Transport &x, Transport &y) {
            return x.importCard(y.card("peer", "127.0.0.1"), true, &error)
                && y.importCard(x.card("peer", "127.0.0.1"), true, &error);
        };
        QVERIFY(link(a, b) && link(b, c) && link(b, d));
        const auto aid = a.identity().id(), bid = b.identity().id(), cid = c.identity().id(),
                   did = d.identity().id();
        QTRY_VERIFY(a.isOnline(bid) && b.isOnline(cid) && b.isOnline(did));
        ta.probe();
        QTRY_VERIFY_WITH_TIMEOUT(
            ta.graph().size() == 4 && tc.graph().size() == 4 && td.graph().size() == 4, 12000);
        auto code = [](const Topology &top, const QString &id) {
            return top.indirectTrustStatus().value(id).toMap().value("code").toString();
        };
        QVERIFY(a.trustedCertificate(cid).isEmpty() && a.trustedCertificate(did).isEmpty());
        QVERIFY(!ta.requestIndirectTrust(bid, &error));
        rejectInvalidSignature = true;
        QVERIFY2(ta.requestIndirectTrust(cid, &error), qPrintable(error));
        QTRY_VERIFY(!savedOffer.isEmpty());
        QVERIFY(tc.indirectTrustRequests().isEmpty());
        QVERIFY(c.trustedCertificate(aid).isEmpty());
        rejectInvalidSignature = false;
        tc.handle(bid, savedOffer);
        QTRY_COMPARE(tc.indirectTrustRequests().size(), 1);
        const auto req = tc.indirectTrustRequests().first().toMap();
        QCOMPARE(req.value("peerId"), aid);
        QCOMPARE(req.value("fingerprint"), a.identity().fingerprint());
        QCOMPARE(req.value("localFingerprint"), c.identity().fingerprint());
        QVERIFY(a.trustedCertificate(cid).isEmpty() && c.trustedCertificate(aid).isEmpty());
        dropFinalApproval = 1;
        QVERIFY(tc.answerIndirectTrust(req.value("requestId").toString(), true, &error));
        QTRY_COMPARE_WITH_TIMEOUT(code(ta, cid), "mutual", 18000);
        QCOMPARE(dropFinalApproval, 0);
        QTRY_COMPARE(code(tc, aid), "mutual");
        QCOMPARE(a.trustedCertificate(cid), c.identity().certificateDer());
        QCOMPARE(c.trustedCertificate(aid), a.identity().certificateDer());
        QVERIFY(!a.isDirect(cid) && !c.isDirect(aid) && a.trustedCertificate(did).isEmpty()
            && d.trustedCertificate(aid).isEmpty());
        tc.handle(bid, savedOffer);
        QVERIFY(tc.indirectTrustRequests().isEmpty());

        // 只开启提供卡：A 自动得到 D 的卡，D 等本机用户选择是否也信任 A。
        cd["allowIndirectTrust"] = true;
        td.configure(cd);
        QTRY_VERIFY(ta.graph().value(did).toMap().value("allowIndirectTrust").toBool());
        QVERIFY(ta.requestIndirectTrust(did, &error));
        QTRY_COMPARE(code(ta, did), "trusted");
        QVERIFY(!a.trustedCertificate(did).isEmpty() && d.trustedCertificate(aid).isEmpty());
        QTRY_COMPARE(td.indirectTrustRequests().size(), 1);
        const auto pending = td.indirectTrustRequests().first().toMap().value("requestId").toString();
        QVERIFY(td.answerIndirectTrust(pending, true, &error));
        QTRY_COMPARE(code(ta, did), "mutual");
        QTRY_COMPARE(code(td, aid), "mutual");

        // C 仅开启信任已验证的间接设备。已有的 D 会被处理，C 的卡仍未授给 D。
        cc["trustAllIndirect"] = true;
        // 连续丢四份 offer，再丢首次 result。每次补发沿用同一槽位，临时丢包不必等五分钟过期。
        dropAutoOffers = 4;
        dropAutoResult = 1;
        tc.configure(cc);
        QTRY_COMPARE_WITH_TIMEOUT(c.trustedCertificate(did), d.identity().certificateDer(), 65000);
        QCOMPARE(dropAutoOffers, 0);
        QCOMPARE(dropAutoResult, 0);
        QCOMPARE(retriedAutoOffers.size(), 1);
        QVERIFY(d.trustedCertificate(cid).isEmpty() && td.indirectTrustRequests().isEmpty());

        // E 在策略开启后才上线。公开卡可由 C 获取，而 E 不会获得、固定 C 的卡。
        Transport later;
        Topology te(later);
        QVERIFY(node(later, te, { { "name", "E" }, { "allowIndirectTrust", true } }));
        QVERIFY(link(b, later));
        QTRY_VERIFY(b.isOnline(later.identity().id()));
        tb.probe();
        QTRY_COMPARE_WITH_TIMEOUT(
            c.trustedCertificate(later.identity().id()), later.identity().certificateDer(), 12000);
        QVERIFY(later.trustedCertificate(cid).isEmpty() && !c.isDirect(later.identity().id()));
        QVERIFY(c.removeDevice(aid, &error));
        ca["allowIndirectTrust"] = true;
        ta.configure(ca);
        tc.handle(bid, savedOffer);
        QVERIFY(c.isForgotten(aid) && c.trustedCertificate(aid).isEmpty());
        QVERIFY(!tc.requestIndirectTrust(aid, &error));
        c.setAllowlist(true, { bid });
        QVERIFY(!tc.requestIndirectTrust(did, &error));
        QVERIFY(!c.isDirect(did) && !d.isDirect(cid));
    }
};
QTEST_GUILESS_MAIN(TopologyTest)
#include "TopologyTest.moc"
