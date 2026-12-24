// 在可重复的小图上验证同一投递的路径次序。边的限制写在各设备自己的邻居表里。
#include "core/routing/Routes.h"
#include "core/protocol/ProtocolClock.h"
#include <QtTest>
class RouteTest final : public QObject {
    Q_OBJECT
private slots:
    void deadlineWindow() {
        const ProtocolClock::Reference receiver { "channel-A", 9876543 };
        const ProtocolClock::Reference legacy { { }, 1798116583000LL };
        for (const auto &ref : { receiver, legacy }) {
            QCOMPARE(ref.deadline() - ref.ms, 60000);
            QVERIFY(ref.accepts(ref.id, ref.ms));
            QVERIFY(ref.accepts(ref.id, ref.ms + 120000));
            QVERIFY(!ref.accepts(ref.id, ref.ms - 1));
            QVERIFY(!ref.accepts(ref.id, ref.ms + 120001));
            QVERIFY(!ref.accepts("other", ref.deadline()));
        }
        QVERIFY(!receiver.accepts({ }, receiver.deadline()));
        QVERIFY(!legacy.accepts({ }, legacy.deadline() - 3153000));
        QVERIFY(!legacy.accepts({ }, legacy.deadline() + 3153000));
    }

    void forwardInAnyDirection() {
        QVariantMap snapshot { { "relay", true }, { "forwardAny", true } };
        QVERIFY(Routes::canForward(snapshot, "A", "C"));
        QVERIFY(Routes::canForward(snapshot, "C", "A"));
        snapshot["relay"] = false;
        QVERIFY(!Routes::canForward(snapshot, "A", "C"));
        snapshot["relay"] = true;
        snapshot["forwardAny"] = false;
        snapshot["forwardAllow"] = QVariantList { QVariantMap { { "from", "A" }, { "to", "C" } } };
        QVERIFY(Routes::canForward(snapshot, "A", "C"));
        QVERIFY(!Routes::canForward(snapshot, "C", "A"));
    }
    void preferencesAndLimits() {
        QVariantMap graph;
        auto vertex = [&](QString id, QVariantMap adj) {
            graph[id] = QVariantMap { { "links", adj }, { "relay", true },
                { "forwardAllow", QVariantList { QVariantMap { { "from", "A" }, { "to", "C" } } } } };
        };
        QVariantMap free { { "allowSend", true }, { "allowReceive", true } };
        QVariantMap limited = free;
        limited["sendRateKiB"] = 5;
        vertex("A", { { "B", free }, { "C", limited }, { "D", free } });
        vertex("B", { { "A", free }, { "C", limited } });
        vertex("C", { { "A", free }, { "B", free }, { "D", free } });
        vertex("D", { { "A", free }, { "C", free } });
        auto select = [&](QVariantMap rule = { }, QSet<QString> failed = { }) {
            return Routes::select(graph, "A", "C", "video", 120LL << 20, rule, failed).path;
        };
        // 直连 A → C 受限，自动选路应先走全程不限速的 A → D → C。
        QCOMPARE(select(), QStringList({ "A", "D", "C" }));
        QVariantMap prefs { { "preferred", QVariantList { QStringList { "B" }, QStringList { "D" } } } };
        QCOMPARE(select(prefs), QStringList({ "A", "B", "C" }));
        // B → C 暂时不可用时，有序偏好可退到 D；同一段若是必经链，就要等 B 恢复。
        QCOMPARE(select(prefs, { "B/C" }), QStringList({ "A", "D", "C" }));
        QCOMPARE(select({ { "required", QStringList { "B" } } }, { "B/C" }), QStringList());
        QCOMPARE(select({ { "directOnly", true } }), QStringList({ "A", "C" }));
        // 按整项声明检查，即使其余字节能放入上限也不可续发正文。
        free["receiveLimitByKindMiB"] = QVariantMap { { "video", 512 } };
        QVERIFY(!Routes::permission(limited, free, "video", 600LL << 20).allowed);
        QVERIFY(Routes::permission(limited, free, "file", 600LL << 20).allowed);
        free["receiveLimitMiB"] = 128;
        QVERIFY(!Routes::permission(limited, free, "video", 129LL << 20).allowed);
        QVERIFY(!Routes::permission({ }, free, "file", 1).allowed);
    }
};
QTEST_GUILESS_MAIN(RouteTest)
#include "RouteTest.moc"
