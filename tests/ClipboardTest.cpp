// 用离屏平台的独立剪贴板验证 Qt GUI 命令，运行测试不会覆盖用户正在使用的系统剪贴板。
#include "app/AppController.h"
#include "TestCredential.h"
#include <QClipboard>
#include <QDesktopServices>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QMimeData>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

// 接管系统的 file: 打开请求，让测试核对路径而不弹出资源管理器。
class FileOpener : public QObject {
    Q_OBJECT
public:
    QUrl lastUrl;
public slots:
    void open(const QUrl &url) { lastUrl = url; }
};

class ClipboardTest : public QObject {
    Q_OBJECT
    TestCredential credential;
    QTemporaryDir directory;
    QThread worker;
    AppController *controller = nullptr;
private slots:
    void initTestCase() {
        QVERIFY(directory.isValid());
        QVERIFY(credential.install());
        // 控制器按正式程序的调用方式跨线程取快照。
        auto *engine = new Engine;
        engine->moveToThread(&worker);
        connect(&worker, &QThread::finished, engine, &QObject::deleteLater);
        worker.start();
        QString error;
        bool opened = false;
        QMetaObject::invokeMethod(engine, [&] {
            opened = engine->open(directory.path(), { { "host", "127.0.0.1" }, { "port", 0 } }, &error);
        }, Qt::BlockingQueuedConnection);
        QVERIFY2(opened, qPrintable(error));
        controller = new AppController(engine, directory.path(), this);
    }
    void cleanupTestCase() {
        delete controller;
        worker.quit();
        worker.wait();
    }
    void opensConfiguredInbox() {
        FileOpener opener;
        QDesktopServices::setUrlHandler("file", &opener, "open");
        const auto resetHandler = qScopeGuard([] { QDesktopServices::unsetUrlHandler("file"); });
        const auto initial = controller->state().value("local").toMap().value("inbox").toString();
        QVERIFY(!initial.isEmpty());
        QVERIFY(controller->command("openInbox").toBool());
        QCOMPARE(opener.lastUrl, QUrl::fromLocalFile(initial));

        const auto changed = directory.filePath("新收件目录 #2");
        QVERIFY(controller->command("saveLocal", { { "inbox", changed } }).toBool());
        // 保存后立即打开，界面显示用的 200 ms 快照此时可能尚未送达。
        QVERIFY(controller->command("openInbox").toBool());
        QCOMPARE(opener.lastUrl, QUrl::fromLocalFile(changed));
    }
    void opensAttachmentParent() {
        FileOpener opener;
        QDesktopServices::setUrlHandler("file", &opener, "open");
        const auto resetHandler = qScopeGuard([] { QDesktopServices::unsetUrlHandler("file"); });
        const auto parent = directory.filePath("旧收件目录 #1/中文 50%");
        QVERIFY(QDir().mkpath(parent));
        const auto path = parent + "/exampleItem.STL";
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        const auto showFolder = [&](const QString &source) {
            return controller->command("openContainingFolder", { { "path", source } }).toBool();
        };
        QVERIFY(showFolder(path));
        QCOMPARE(opener.lastUrl, QUrl::fromLocalFile(parent));
        QVERIFY(controller->command("openFile", { { "path", path } }).toBool());
        QCOMPARE(opener.lastUrl, QUrl::fromLocalFile(path));

        opener.lastUrl.clear();
        QSignalSpy notices(controller, &AppController::notice);
        QVERIFY(file.remove());
        QVERIFY(!showFolder(path));
        QVERIFY(!showFolder(parent));
        QVERIFY(!showFolder({}));
        QVERIFY(opener.lastUrl.isEmpty());
        QCOMPARE(notices.size(), 3);
    }
    void attachmentsRoundTrip() {
        auto *clipboard = QGuiApplication::clipboard();
        auto copy = [&](const QVariantList &items) {
            return controller->command("copyAttachments", { { "items", items } }).toBool();
        };
        const QString imagePath = directory.filePath("图片 #1.png");
        QImage image(7, 9, QImage::Format_ARGB32);
        image.fill(QColor(20, 60, 80, 210));
        QVERIFY(image.save(imagePath));
        const QVariantMap picture { { "kind", "image" }, { "path", imagePath } };
        QVERIFY(copy({ picture }));
        QCOMPARE(clipboard->image().size(), image.size());
        QCOMPARE(clipboard->image().pixelColor(0, 0), image.pixelColor(0, 0));
        QCOMPARE(controller->command("clipboardFiles").toStringList(), QStringList { imagePath });

        const QString filePath = directory.filePath("报告 50%.txt");
        QFile file(filePath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        const QVariantMap document { { "kind", "file" }, { "path", filePath } };
        QVERIFY(copy({ document }));
        QCOMPARE(clipboard->mimeData()->urls(), QList<QUrl> { QUrl::fromLocalFile(filePath) });
        QVERIFY(!clipboard->mimeData()->hasImage());
        QVERIFY(copy({ picture, document }));
        const QStringList paths { imagePath, filePath };
        QCOMPARE(controller->command("clipboardFiles").toStringList(), paths);

        // 一组附件中有文件已移走时保留先前的剪贴板内容。
        QVERIFY(QFile::remove(filePath));
        QVERIFY(controller->command("copy", { { "text", "previous" } }).toBool());
        QVERIFY(!copy({ picture, document }));
        QCOMPARE(clipboard->text(), QStringLiteral("previous"));
    }
};

QTEST_MAIN(ClipboardTest)
#include "ClipboardTest.moc"
