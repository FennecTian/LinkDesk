// 从 GUI 同样使用的 Engine 命令入口验证范围隔离和并发限速。每个引擎在临时目录中保存数据。
#include "TestCredential.h"
#include "app/Engine.h"
#include <QBuffer>
#include <QDataStream>
#include <QImage>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QtTest>

namespace {
QVariantMap local(const Engine &e) { return e.state().value("local").toMap(); }
QVariantMap device(const Engine &engine, const QString &id, const QString &list = QStringLiteral("devices")) {
    for (const auto &entry : engine.state().value(list).toList()) {
        const auto row = entry.toMap();
        if (row.value("id") == id)
            return row;
    }
    return { };
}
QVariantMap firstDelivery(const Engine &e) {
    auto messages = e.state().value("messages").toList();
    if (messages.isEmpty())
        return { };
    auto rows = messages.last().toMap().value("deliveries").toList();
    return rows.isEmpty() ? QVariantMap { } : rows.first().toMap();
}
}
class EngineTest : public QObject {
    Q_OBJECT
    TestCredential credential;
private slots:
    void initTestCase() { QVERIFY(credential.install()); }
    void refreshIntervalsAreLocalAndLive() {
        QTemporaryDir dir;
        QString error;
        const QVariantMap options { { "host", "127.0.0.1" }, { "port", 0 } };
        {
            Engine engine;
            QVERIFY2(engine.open(dir.path(), options, &error), qPrintable(error));
            const auto before = local(engine);
            QCOMPARE(before["statusRefreshMs"].toInt(), 200);
            QCOMPARE(before["inboxScanSeconds"].toInt(), 10);
            QCOMPARE(before["topologyRefreshSeconds"].toInt(), 0);
            QSignalSpy updates(&engine, &Engine::updated);
            QElapsedTimer elapsed;
            elapsed.start();
            QVERIFY(engine.command("saveLocal", { { "statusRefreshMs", 500 }, { "inboxScanSeconds", 0 },
                { "topologyRefreshSeconds", 30 } }, &error).toBool());
            QVERIFY(engine.command("saveLocal", { { "inboxScanSeconds", 27 } }, &error).toBool());
            // 两次保存的变化合并成一次通知，应用新间隔，不重绑监听端口。
            QTRY_COMPARE_WITH_TIMEOUT(updates.size(), 1, 2500);
            QVERIFY(elapsed.elapsed() >= 400);
            const auto shown = updates.first().first().toMap()["local"].toMap();
            QCOMPARE(shown["inboxScanSeconds"].toInt(), 27);
            QCOMPARE(shown["actualPort"], before["actualPort"]);
            for (const auto &invalid : QVariantList { QVariantMap { { "statusRefreshMs", 99 } },
                     QVariantMap { { "statusRefreshMs", 2001 } }, QVariantMap { { "inboxScanSeconds", -1 } },
                     QVariantMap { { "inboxScanSeconds", 3601 } }, QVariantMap { { "inboxScanSeconds", true } },
                     QVariantMap { { "topologyRefreshSeconds", 29 } }, QVariantMap { { "topologyRefreshSeconds", 86401 } },
                     QVariantMap { { "statusRefreshMs", 100 }, { "topologyRefreshSeconds", 60.5 } } }) {
                error.clear();
                QVERIFY(!engine.command("saveLocal", invalid.toMap(), &error).toBool());
                QVERIFY(!error.isEmpty());
            }
        }
        Engine restored;
        QVERIFY2(restored.open(dir.path(), options, &error), qPrintable(error));
        QCOMPARE(local(restored)["statusRefreshMs"].toInt(), 500);
        QCOMPARE(local(restored)["inboxScanSeconds"].toInt(), 27);
        QCOMPARE(local(restored)["topologyRefreshSeconds"].toInt(), 30);
        Engine other;
        QVERIFY2(other.open(dir.path(), { { "scope", "other" }, { "host", "127.0.0.1" }, { "port", 0 } }, &error),
            qPrintable(error));
        QCOMPARE(local(other)["statusRefreshMs"].toInt(), 200);
        QCOMPARE(local(other)["inboxScanSeconds"].toInt(), 10);
        QCOMPARE(local(other)["topologyRefreshSeconds"].toInt(), 0);
    }
    void conflictingListenerDoesNotBlockOtherSettings() {
        QTemporaryDir dir;
        QTcpServer occupied;
        QVERIFY(occupied.listen(QHostAddress::LocalHost, 0));
        const auto busy = occupied.serverPort();
        QString error;
        Engine engine;
        QVERIFY2(engine.open(dir.path(), {{ "host", "127.0.0.1" }, { "port", busy }}, &error), qPrintable(error));
        QCOMPARE(local(engine)["actualPort"].toInt(), 0);
        QVERIFY(engine.command("saveLocal", {{ "name", "Renamed" }}, &error).toBool());
        QCOMPARE(local(engine)["name"].toString(), "Renamed");
        QVERIFY(engine.command("saveLocal", {{ "port", 0 }}, &error).toBool());
        const auto listening = local(engine);
        QVERIFY(listening["actualPort"].toInt() > 0);
        QVERIFY(!engine.command("saveLocal", {{ "port", busy }}, &error).toBool());
        QVERIFY(!error.isEmpty());
        QCOMPARE(local(engine)["listenStatus"], listening["listenStatus"]);
        QCOMPARE(local(engine)["actualPort"], listening["actualPort"]);
        QCOMPARE(local(engine)["port"].toInt(), 0);
    }
    void unchangedStartupKeepsSettingsFile() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QVariantMap options { { "host", "127.0.0.1" }, { "port", 0 } };
        QString error;
        {
            Engine first;
            QVERIFY2(first.open(dir.path(), options, &error), qPrintable(error));
        }
        QFile settings(dir.filePath("settings.json"));
        QVERIFY(settings.open(QIODevice::ReadWrite));
        QVERIFY(settings.setFileTime(QDateTime::fromSecsSinceEpoch(946684800), QFileDevice::FileModificationTime));
        settings.close();
        const auto before = QFileInfo(settings).lastModified();
        Engine next;
        QVERIFY2(next.open(dir.path(), options, &error), qPrintable(error));
        QCOMPARE(QFileInfo(settings).lastModified(), before);
    }
    void savedEndpointChoices() {
        QTemporaryDir dir;
        QString error;
        {
            Engine engine;
            QVERIFY(engine.open(dir.path(), { { "host", "127.0.0.1" }, { "port", 0 } }, &error));
            for (const auto &address : { "192.0.2.8", "2001:db8::8", "192.0.2.8" }) {
                QVERIFY(engine.command("saveLocal", { { "networkHost", address }, { "networkPort", 43210 } }, &error).toBool());
                const auto invite = engine.command("createInvite", {}, &error).toString();
                const auto value = QJsonDocument::fromJson(invite.toUtf8()).toVariant().toMap();
                QCOMPARE(value["host"].toString(), QString(address));
                QCOMPARE(value["port"].toInt(), 43210);
            }
        }
        Engine engine;
        QVERIFY(engine.open(dir.path(), {}, &error));
        auto choices = [&] { return local(engine)["endpointHistory"].toMap()["networkHost"].toStringList(); };
        QCOMPARE(choices().size(), 2);
        auto remove = [&](const QString &value) {
            return engine.command("removeEndpointChoice", { { "field", "networkHost" }, { "value", value } }, &error).toBool();
        };
        QVERIFY(remove("2001:db8::8"));
        QCOMPARE(local(engine)["networkHost"].toString(), QString("192.0.2.8"));
        QVERIFY(!engine.command("saveLocal", { { "networkHost", "invalid host" } }, &error).toBool());
        QVERIFY(remove("192.0.2.8"));
        QVERIFY(choices().isEmpty());
        QVERIFY(local(engine)["networkHost"].toString().isEmpty());
        QVERIFY(!remove("192.0.2.8"));
    }
    void multiResolutionIcon_data() {
        QTest::addColumn<int>("largest");
        QTest::newRow("32-pixel") << 32;
        QTest::newRow("256-pixel") << 256;
    }
    void multiResolutionIcon() {
        QFETCH(int, largest);
        QTemporaryDir dir;
        const auto path = dir.filePath("multi.ico");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QDataStream header(&file);
        header.setByteOrder(QDataStream::LittleEndian);
        const QList<int> sizes { 16, largest, 24 };
        header << quint16(0) << quint16(1) << quint16(sizes.size());
        QByteArray pixels;
        for (const int size : sizes) {
            QImage image(size, size, QImage::Format_ARGB32);
            image.fill(QColor(size - 1, 0, 0));
            QBuffer png;
            QVERIFY(png.open(QIODevice::WriteOnly) && image.save(&png, "PNG"));
            // ICO 的 6 字节文件头后是每项 16 字节的目录，三项指向尺寸及像素颜色均不同的 PNG。
            const auto offset = 6 + 16 * sizes.size() + pixels.size();
            header << quint8(size) << quint8(size) << quint8(0) << quint8(0) << quint16(1) << quint16(32)
                   << quint32(png.data().size()) << quint32(offset);
            pixels.append(png.data());
        }
        QCOMPARE(file.write(pixels), pixels.size());
        file.close();
        Engine engine;
        QString error;
        QVERIFY(engine.open(dir.filePath("pc"), { { "host", "127.0.0.1" }, { "port", 0 } }, &error));
        const auto id = local(engine).value("id").toString();
        QVERIFY2(engine.command("setDeviceIcon", { { "id", id }, { "source", path } }, &error).toBool(), qPrintable(error));
        const QImage saved(QUrl(device(engine, id).value("customIcon").toString()).toLocalFile());
        QCOMPARE(saved.size(), QSize(largest, largest));
        QCOMPARE(saved.pixelColor(15, 15), QColor(largest - 1, 0, 0));
    }
    void privateDeviceIcons() {
        const auto expectedPlatform = QSysInfo::kernelType() == "winnt" ? QStringLiteral("windows") : QSysInfo::kernelType();
        QTemporaryDir dir;
        const QVariantMap loop { { "host", "127.0.0.1" }, { "port", 0 } };
        const auto source = dir.filePath("图标 #1.png");
        QImage image(640, 480, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        image.setText("private-note", "local metadata");
        QVERIFY(image.save(source));
        QString error, id, other, url;
        Engine peer;
        QVERIFY(peer.open(dir.filePath("other"), loop, &error));
        other = local(peer).value("id").toString();
        {
            Engine viewer;
            QVERIFY(viewer.open(dir.filePath("pc"), loop, &error));
            id = local(viewer).value("id").toString();
            QCOMPARE(device(viewer, id).value("platform"), expectedPlatform);
            const auto imported = local(peer).value("identityCard");
            QVERIFY(
                viewer.command("addChannel", { { "card", imported }, { "direct", false } }, &error).toBool());
            QCOMPARE(device(viewer, other).value("platform"), "unknown");
            const auto sourceUrl = QUrl::fromLocalFile(source).toString(QUrl::FullyEncoded);
            // Windows 安装包支持的图片读取插件应能把不同格式统一转成独立 PNG。
            for (const auto &format : { "bmp", "jpeg", "ico" }) {
                const auto file = dir.filePath(QString("icon.%1").arg(format));
                QVERIFY(image.scaled(32, 32).save(file, format));
                QVERIFY2(
                    viewer.command("setDeviceIcon", { { "id", id }, { "source", file } }, &error).toBool(),
                    qPrintable(error));
            }
            for (const auto &target : { id, other })
                QVERIFY2(
                    viewer.command("setDeviceIcon", { { "id", target }, { "source", sourceUrl } }, &error)
                        .toBool(),
                    qPrintable(error));
            url = device(viewer, other).value("customIcon").toString();
            const auto oldPath = QUrl(url).toLocalFile();
            QImage saved(oldPath);
            QCOMPARE(saved.size(), QSize(256, 192));
            QCOMPARE(saved.pixelColor(0, 0).alpha(), 0);
            QVERIFY(saved.text("private-note").isEmpty());
            QVERIFY(
                !viewer.command("setDeviceIcon", { { "id", "../escape" }, { "source", sourceUrl } }, &error)
                    .toBool());
            QFile fake(dir.filePath("broken.png"));
            QVERIFY(fake.open(QIODevice::WriteOnly));
            fake.write("invalid");
            fake.close();
            QVERIFY(
                !viewer.command("setDeviceIcon", { { "id", other }, { "source", fake.fileName() } }, &error)
                    .toBool());
            QVERIFY(
                !viewer.command("setDeviceIcon", { { "id", other }, { "source", QVariantMap { } } }, &error)
                    .toBool());
            QCOMPARE(device(viewer, other).value("customIcon"), url);
            image = QImage(1, 4096, QImage::Format_ARGB32);
            image.fill(Qt::red);
            QVERIFY(image.save(source));
            QVERIFY(
                viewer.command("setDeviceIcon", { { "id", other }, { "source", source } }, &error).toBool());
            url = device(viewer, other).value("customIcon").toString();
            QVERIFY(QUrl(url).toLocalFile() != oldPath && !QFileInfo::exists(oldPath));
            QVERIFY(QFile::remove(source));
            Engine office;
            auto options = loop;
            options["scope"] = "office";
            QVERIFY(office.open(dir.filePath("pc"), options, &error));
            QVERIFY(device(office, id).value("customIcon").toString().isEmpty());
            // 对端收到的是签署的平台代码，本机为自己或为对端选的图标均不随通道同步。
            QVERIFY(peer.command("addChannel", { { "card", local(viewer).value("identityCard") } }, &error)
                    .toBool());
            QVERIFY(viewer.command("addChannel", { { "card", imported } }, &error).toBool());
            QTRY_COMPARE(device(peer, id).value("platform").toString(), expectedPlatform);
            QTRY_COMPARE(device(viewer, other).value("platform").toString(), expectedPlatform);
            // 会话从 devices 取收件人，通道管理从 channels 取卡片。两处均应采用这台设备的同一个图标。
            QCOMPARE(device(viewer, other, "channels").value("platform"), expectedPlatform);
            QCOMPARE(device(viewer, other, "channels").value("customIcon"), url);
            QVERIFY(device(peer, id).value("customIcon").toString().isEmpty());
            QVERIFY(device(peer, other).value("customIcon").toString().isEmpty());
        }
        Engine restored;
        QVERIFY(restored.open(dir.filePath("pc"), loop, &error));
        QCOMPARE(device(restored, other).value("customIcon").toString(), url);
        QCOMPARE(device(restored, other, "channels").value("customIcon"), url);
        const auto path = QUrl(url).toLocalFile();
        const QImage thin(path);
        QCOMPARE(thin.size(), QSize(1, 256));
        QCOMPARE(thin.pixelColor(0, 10), QColor(Qt::red));
        QVERIFY(restored.command("setDeviceIcon", { { "id", other }, { "source", "" } }, &error).toBool());
        QVERIFY(!QFileInfo::exists(path));
        QVERIFY(device(restored, other).value("customIcon").toString().isEmpty());
        const auto restoredChannel = device(restored, other, "channels");
        QCOMPARE(restoredChannel.value("platform"), expectedPlatform);
        QVERIFY(restoredChannel.contains("customIcon") && restoredChannel.value("customIcon").toString().isEmpty());
        QVERIFY(!device(restored, id).value("customIcon").toString().isEmpty());
    }
    void advertisedEndpointAndClosePreference() {
        QTemporaryDir dir;
        QString error;
        {
            Engine device;
            QVERIFY2(device.open(dir.path(), { { "host", "127.0.0.1" }, { "port", 0 } }, &error), qPrintable(error));
            const auto listenPort = local(device)["actualPort"].toInt();
            QVERIFY(listenPort > 0);
            auto checkCard = [&](const QString &address, int port) {
                for (const auto &encoded : { local(device)["identityCard"], device.command("createInvite", {}, &error) }) {
                    const auto card = Transport::inspectCard(encoded.toString(), &error);
                    QCOMPARE(card.value("host").toString(), address);
                    QCOMPARE(card.value("port").toInt(), port);
                }
            };
            checkCard("127.0.0.1", listenPort);
            QVERIFY(device.command("saveLocal", { { "networkHost", "203.0.113.42" },
                { "networkPort", 52525 }, { "closeAction", "tray" } }, &error).toBool());
            checkCard("203.0.113.42", 52525);
            QCOMPARE(local(device)["actualPort"].toInt(), listenPort);
            QVERIFY(!device.command("saveLocal", { { "networkHost", "0.0.0.0" } }, &error).toBool());
            QVERIFY(!device.command("saveLocal", { { "networkPort", 65536 } }, &error).toBool());
            QVERIFY(!device.command("saveLocal", { { "closeAction", "invalid" } }, &error).toBool());
            checkCard("203.0.113.42", 52525);
        }
        Engine restored;
        QVERIFY(restored.open(dir.path(), {}, &error));
        auto saved = local(restored);
        QCOMPARE(saved["host"].toString(), "127.0.0.1");
        QCOMPARE(saved["networkHost"].toString(), "203.0.113.42");
        QCOMPARE(saved["networkPort"].toInt(), 52525);
        QCOMPARE(saved["closeAction"].toString(), "tray");
        QVERIFY(restored.command("saveLocal", { { "host", "0.0.0.0" }, { "networkHost", "" }, { "networkPort", 0 } }, &error).toBool());
        const auto card = Transport::inspectCard(local(restored)["identityCard"].toString(), &error);
        QVERIFY(!card["host"].toString().isEmpty() && card["host"] != "0.0.0.0");
        QCOMPARE(card["port"], local(restored)["actualPort"]);
    }
    void appearanceSurvivesRestart() {
        QTemporaryDir dir;
        const auto options = QVariantMap { { "host", "127.0.0.1" }, { "port", 0 } };
        const auto imagePath = dir.filePath("壁纸 #1.png");
        QImage image(8, 8, QImage::Format_RGB32);
        image.fill(Qt::blue);
        QVERIFY(image.save(imagePath));
        const auto url = QUrl::fromLocalFile(imagePath).toString(QUrl::FullyEncoded);
        QString error;
        {
            Engine engine;
            QVERIFY(engine.open(dir.path(), options, &error));
        }
        // 用旧版持久化格式启动，验证升级时能还原用户原先选择的字号。
        QFile settings(dir.filePath("settings.json"));
        QVERIFY(settings.open(QIODevice::ReadOnly));
        auto config = QJsonDocument::fromJson(settings.readAll()).toVariant().toMap();
        settings.close();
        auto old = config.value("local").toMap();
        old["compact"] = true;
        config["local"] = old;
        QVERIFY(settings.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QVERIFY(settings.write(QJsonDocument::fromVariant(config).toJson()) > 0);
        settings.close();
        const QVariantMap updated { { "themeMode", "dark" }, { "fontSize", 19 }, { "fontFamily", "Arial" },
            { "language", "ja" }, { "accentColor", "#657ac2" }, { "chatBackground", url },
            { "backgroundOpacity", 36 }, { "backgroundBlur", 51 }, { "sidebarWidth", 280 },
            { "sidebarCollapsed", true } };
        {
            Engine engine;
            QVERIFY(engine.open(dir.path(), options, &error));
            QCOMPARE(local(engine).value("fontSize").toInt(), 12);
            QVERIFY(!local(engine).contains("compact"));
            const auto port = local(engine).value("actualPort");
            QVERIFY2(engine.command("saveLocal", updated, &error).toBool(), qPrintable(error));
            QCOMPARE(local(engine).value("actualPort"), port);
            // 无效图片不会覆盖原设置，同一笔提交里的模式也不应部分生效。
            QVERIFY(!engine.command("saveLocal", { { "chatBackground", dir.filePath("missing.png") },
                { "themeMode", "light" } }, &error).toBool());
        }
        Engine restored;
        QVERIFY(restored.open(dir.path(), options, &error));
        auto saved = local(restored);
        for (auto it = updated.begin(); it != updated.end(); ++it)
            QCOMPARE(saved.value(it.key()), it.value());
    }
    void separateScopes() {
        QTemporaryDir dir;
        QString error;
        Engine home, work, other;
        const auto loop = QVariantMap { { "host", "127.0.0.1" }, { "port", 0 } };
        QVERIFY(home.open(dir.filePath("pc"), loop, &error));
        auto office = loop;
        office["scope"] = "office";
        QVERIFY(work.open(dir.filePath("pc"), office, &error));
        QVERIFY(other.open(dir.filePath("other"), office, &error));
        // 同一资料根下的两个范围应报告相同设备 UUID，各自绑定不同的监听端口。
        QCOMPARE(local(home).value("id"), local(work).value("id"));
        QVERIFY(local(home).value("actualPort") != local(work).value("actualPort"));
        const auto card = local(other).value("identityCard");
        QVERIFY(!home.command("addChannel", { { "card", card } }, &error).toBool());
        error.clear();
        QVERIFY(work.command("addChannel", { { "card", card }, { "direct", false } }, &error).toBool());
        QCOMPARE(home.state().value("devices").toList().size(), 1);
        QCOMPARE(work.state().value("devices").toList().size(), 2);
    }
    void removedDeviceStillInProbe() {
        QTemporaryDir dir;
        QString error;
        const QVariantMap options { { "host", "127.0.0.1" }, { "port", 0 } };
        Engine a, b, c;
        QVERIFY(a.open(dir.filePath("a"), options, &error));
        QVERIFY(b.open(dir.filePath("b"), options, &error));
        QVERIFY(c.open(dir.filePath("c"), options, &error));
        const auto aid = local(a)["id"].toString(), bid = local(b)["id"].toString(),
                   cid = local(c)["id"].toString();
        auto add = [&](Engine &from, Engine &to) {
            return from.command("addChannel", { { "card", local(to)["identityCard"] } }, &error).toBool();
        };
        QVERIFY2(add(a, b) && add(b, a) && add(b, c) && add(c, b) && add(a, c) && add(c, a), qPrintable(error));
        QTRY_VERIFY(device(a, bid)["online"].toBool() && device(b, cid)["online"].toBool()
            && device(a, cid)["online"].toBool());
        QVERIFY(a.command("setAutoAccept", { { "id", cid }, { "allow", true } }, &error).toBool());
        // 三角形撤掉 A—C 直连后，只剩 B 能探测到 C。先删通道保留配对，再撤销配对。
        QVERIFY(a.command("removeChannel", { { "id", cid } }, &error).toBool());
        QVERIFY(c.command("removeChannel", { { "id", aid } }, &error).toBool());
        const auto confirmed = QStringLiteral("探测完成 · 3 台已确认");
        QVERIFY(!a.command("probe", {}, &error).toString().isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(a.state()["probeStatus"].toString(), confirmed, 10000);
        QVERIFY(device(a, cid)["online"].toBool() && device(a, cid)["trusted"].toBool());
        QVERIFY(device(a, cid)["autoAccept"].toBool() && device(a, cid, "channels").isEmpty());
        QVERIFY(a.command("removeDevice", { { "id", cid } }, &error).toBool());
        QVERIFY(!a.command("probe", {}, &error).toString().isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(a.state()["probeStatus"].toString(), confirmed, 10000);
        const auto seen = device(a, cid);
        QVERIFY(seen["online"].toBool() && seen["forgotten"].toBool());
        QVERIFY(!seen["trusted"].toBool() && !seen["direct"].toBool() && !seen["autoAccept"].toBool());
        QVERIFY(!seen["canRequestIndirectTrust"].toBool() && device(a, cid, "channels").isEmpty());
        const auto edges = a.state()["edges"].toList();
        QCOMPARE(edges.size(), 2);
        for (const auto &edge : edges)
            QVERIFY(edge.toMap()["from"] == bid || edge.toMap()["to"] == bid);
        QVERIFY(!a.command("setAutoAccept", { { "id", cid }, { "allow", true } }, &error).toBool());
        QVERIFY(!a.command("sendDraft", { { "recipients", QStringList { cid } }, { "text", "test" } }, &error).toBool());
        // 下一轮 C 不再可达，不得仅凭旧记录保留已删除设备。
        QVERIFY(b.command("removeChannel", { { "id", cid } }, &error).toBool());
        QVERIFY(!a.command("probe", {}, &error).toString().isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(a.state()["probeStatus"].toString(), QStringLiteral("探测完成 · 2 台已确认"), 10000);
        QVERIFY(device(a, cid).isEmpty());
    }
    void removePairedDevice() {
        QTemporaryDir dir;
        const QVariantMap options { { "host", "127.0.0.1" }, { "port", 0 } };
        QString error;
        Engine peer;
        QVERIFY2(peer.open(dir.filePath("b"), options, &error), qPrintable(error));
        auto a = std::make_unique<Engine>();
        QVERIFY2(a->open(dir.filePath("a"), options, &error), qPrintable(error));
        const auto aid = local(*a)["id"].toString(), bid = local(peer)["id"].toString();
        const auto other = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QVariantMap target { { "id", bid } };
        auto call = [&](Engine &e, const QString &action, const QVariantMap &args) {
            return e.command(action, args, &error).toBool();
        };
        QVERIFY(call(*a, "addChannel", {{ "card", local(peer)["identityCard"] }}));
        QVERIFY(call(peer, "addChannel", {{ "card", local(*a)["identityCard"] }}));
        QTRY_VERIFY_WITH_TIMEOUT(device(*a, bid)["online"].toBool(), 10000);
        QVERIFY(call(*a, "saveLocal", {{ "pairMode", "auto" }, { "whitelist", QStringList{bid} }}));
        QVERIFY(call(*a, "setAutoAccept", {{ "id", bid }, {"allow", true} }));
        QFile file(dir.filePath("keep.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("keep"), 4);
        file.close();
        const QVariantMap sendFile { { "recipients", QStringList{aid} }, { "files", QStringList{file.fileName()} } };
        QVERIFY(call(peer, "sendDraft", sendFile));
        QTRY_COMPARE_WITH_TIMEOUT(firstDelivery(peer)["code"].toString(), QString("delivered"), 12000);
        const auto received = a->state()["messages"].toList().first().toMap()["items"].toList().first().toMap()["path"].toString();
        QVERIFY(QFile::exists(received));
        QVERIFY(call(*a, "setAutoAccept", {{"id", bid}, {"allow", false}}));
        QVERIFY(call(peer, "sendDraft", sendFile));
        QTRY_COMPARE_WITH_TIMEOUT(a->state()["requests"].toList().size(), 1, 10000);
        QVERIFY(call(*a, "setAutoAccept", {{"id", bid}, {"allow", true}}));
        // 删除通道仍保留终端身份；真实的设备删除还需撤销收件授权、停发和拒绝旧单项。
        QVERIFY(call(*a, "removeChannel", target));
        QVERIFY(device(*a, bid)["trusted"].toBool());
        QVERIFY(call(*a, "sendDraft", {{"recipients", QStringList{bid, other}}, {"text", "old group delivery"}}));
        QVERIFY(call(*a, "saveRoute", {{"id", bid}, {"directOnly", true}}));
        const auto group = a->command("saveGroup", {{"name", "group"}, {"members", QStringList{bid, other}}}, &error).toString();
        QVERIFY(!group.isEmpty());
        QVERIFY2(call(*a, "removeDevice", target), qPrintable(error));
        QVERIFY(!call(*a, "removeDevice", {{"id", aid}}));
        a.reset();
        a = std::make_unique<Engine>();
        QVERIFY2(a->open(dir.filePath("a"), options, &error), qPrintable(error));
        QVERIFY(device(*a, bid).isEmpty());
        QVERIFY(!a->state()["routes"].toMap().contains(bid));
        QVERIFY(a->state()["requests"].toList().isEmpty());
        QVERIFY(!local(*a)["whitelist"].toStringList().contains(bid));
        QCOMPARE(a->state()["groups"].toList().first().toMap()["members"].toStringList(), QStringList{other});
        QCOMPARE(a->state()["messages"].toList().size(), 3);
        const auto deliveries = a->state()["messages"].toList().last().toMap()["deliveries"].toList();
        QCOMPARE(deliveries.size(), 2);
        for (auto &row : deliveries) {
            const auto d = row.toMap();
            QCOMPARE(d["code"].toString(), d["peer"] == bid ? QString("cancelled") : QString("pending"));
            QCOMPARE(d["finalCancellation"].toBool(), d["peer"] == bid);
        }
        QFile saved(received);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(), QByteArray("keep"));
        QVERIFY(!call(*a, "sendDraft", {{"recipients", QStringList{bid}}, {"text", "unpaired"}}));
        // 即使范围启用了自动审批，已删除设备的新请求也必须交给本机确认。
        QVERIFY(call(peer, "pairAddress", {{"host", "127.0.0.1"}, {"port", local(*a)["actualPort"]}}));
        QTRY_COMPARE_WITH_TIMEOUT(a->state()["pairRequests"].toList().size(), 1, 10000);
        QVERIFY(device(*a, bid).isEmpty());
        const auto request = a->state()["pairRequests"].toList().first().toMap()["id"];
        QVERIFY2(call(*a, "answerPair", {{"id", request}, {"allow", true}}), qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(device(*a, bid)["online"].toBool(), 10000);
        QVERIFY(!device(*a, bid)["autoAccept"].toBool());
        QTRY_COMPARE_WITH_TIMEOUT(firstDelivery(peer)["code"].toString(), QString("cancelled"), 12000);
        QVERIFY(a->state()["requests"].toList().isEmpty());
        QVERIFY(call(*a, "sendDraft", {{"recipients", QStringList{bid}}, {"text", "new delivery"}}));
        QTRY_COMPARE_WITH_TIMEOUT(firstDelivery(*a)["code"].toString(), QString("delivered"), 10000);
        QCOMPARE(peer.state()["messages"].toList().size(), 3); // 两个旧发件和一个新收件。
    }
    void concurrentDirectionBudget() {
        QTemporaryDir dir;
        QString error;
        const auto options = QVariantMap { { "host", "127.0.0.1" }, { "port", 0 } };
        Engine a, b;
        QVERIFY(a.open(dir.filePath("a"), options, &error));
        QVERIFY(b.open(dir.filePath("b"), options, &error));
        const auto aid = local(a).value("id").toString(), bid = local(b).value("id").toString();
        QVERIFY(
            a.command("saveChannelDefaults", { { "policy", QVariantMap { { "sendRateKiB", 128 } } } }, &error)
                .toBool());
        QVERIFY(a.command("addChannel", { { "card", local(b).value("identityCard") } }, &error).toBool());
        QVERIFY(b.command("addChannel", { { "card", local(a).value("identityCard") } }, &error).toBool());
        QVERIFY(b.command("setAutoAccept", { { "id", aid }, { "allow", true } }, &error).toBool());
        // 邻居已建好后再清零新通道的默认限速，检查已有通道仍沿用创建时的 128 KiB/s。
        QVERIFY(
            a.command("saveChannelDefaults", { { "policy", QVariantMap { { "sendRateKiB", 0 } } } }, &error)
                .toBool());
        QCOMPARE(a.state()
                     .value("channels")
                     .toList()
                     .first()
                     .toMap()
                     .value("policy")
                     .toMap()
                     .value("sendRateKiB")
                     .toInt(),
            128);
        QStringList paths;
        for (const auto &name : { "alpha.bin", "beta.bin" }) {
            auto path = dir.filePath(name);
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QCOMPARE(f.write(QByteArray(384 * 1024, char(0xa5))), 384 * 1024);
            f.close();
            paths.append(path);
        }
        QElapsedTimer clock;
        clock.start();
        QVERIFY(a.command("sendDraft", { { "recipients", QStringList { bid } }, { "files", paths } }, &error)
                .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(firstDelivery(a).value("code").toString(), QString("delivered"), 35000);
        // 两个并发文件共 768 KiB；128 KiB/s 的共享方向额度约需 6 秒。
        QVERIFY2(clock.elapsed() >= 5500, "并发文件突破了通道共享速率");
        const auto items = b.state().value("messages").toList().last().toMap().value("items").toList();
        QCOMPARE(items.size(), 2);
        for (const auto &x : items)
            QVERIFY(x.toMap().value("ready").toBool());
    }
};
QTEST_GUILESS_MAIN(EngineTest)
#include "EngineTest.moc"
