// 桌面启动入口。托盘和窗口留在主线程，桌面模式与无窗口模式共用一个后台引擎。
#include "AppController.h"
#include "WallpaperBlurProvider.h"
#include "ui/i18n/displaytext.h"
#include <QGuiApplication>
#include <QCommandLineParser>
#include <QCryptographicHash>
#include <QDir>
#include <QIcon>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibraryInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLocale>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QStyleHints>
#ifdef Q_OS_ANDROID
#include <QJniObject>
#else
#include <QApplication>
#include <QMenu>
#include <QMessageBox>
#include <QSystemTrayIcon>
#endif
#include <QThread>
#include <QTranslator>
#include <cstdio>
#include <iostream>
#include <thread>
#ifdef LINKDESK_LINUX_DESKTOP
#include "LinuxServer.h"
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {
class Translations {
public:
    void select(const QString &tag) {
        if (tag == current)
            return;
        current = tag;
        QLocale::setDefault(QLocale(tag));
        const QString suffix = QString(tag).replace('-', '_');
        // 部署版的 qt_*.qm 包含所需 Qt 模块的译文。应用自己的文案随可执行文件提供。
        const auto directory = QLibraryInfo::path(QLibraryInfo::TranslationsPath);
        QCoreApplication::removeTranslator(&product);
        QCoreApplication::removeTranslator(&toolkit);
        if (toolkit.load("qt_" + suffix, directory))
            QCoreApplication::installTranslator(&toolkit);
        if (tag != "zh-CN" && product.load(":/ui/i18n/" + suffix + ".qm"))
            QCoreApplication::installTranslator(&product);
    }

private:
    QString current;
    QTranslator toolkit;
    QTranslator product;
};

#ifdef Q_OS_WIN
void startConsole(Engine *engine) {
    // 管道只读本进程标准输入。每行一个本机操作者命令，回包携带原请求编号。
    // 标准输入可能长时间没有数据，用独立线程读管道，让引擎仍能处理套接字和计时器。
    std::thread([engine] {
        std::string line;
        while (std::getline(std::cin, line)) {
            const auto obj = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
            const auto op = obj.value("action").toString();
            const auto args = obj.value("args").toObject().toVariantMap();
            QVariant result;
            QString error;
            if (op == "quit")
                result = true;
            else
                // 调用排入引擎线程。管道线程等到 result 和 error 填好，再回复这一行请求。
                QMetaObject::invokeMethod(
                    engine, [&] { result = engine->command(op, args, &error); },
                    Qt::BlockingQueuedConnection);
            const auto data = QJsonDocument(
                QJsonObject { { "id", obj.value("id") }, { "result", QJsonValue::fromVariant(result) },
                    { "error",
                        error } }).toJson(QJsonDocument::Compact);
            fwrite(data.constData(), 1, size_t(data.size()), stdout);
            fputc('\n', stdout);
            // 每次回复主动刷新标准输出，等待这一行的验收程序才能继续写下一条命令。
            fflush(stdout);
            if (op == "quit")
                break;
        }
        // 输入结束或收到 quit 后，通知主事件循环退出，再由 main 停止引擎线程。
        QMetaObject::invokeMethod(qApp, [] { QCoreApplication::quit(); });
    }).detach();
}
#endif
}
int main(int argc, char *argv[]) {
    // 先识别运行模式，再决定是否创建 GUI 应用；无窗口实例只需 Qt 核心事件循环。
    bool headless = false;
    bool information = false, control = false;
    for (int i = 1; i < argc; ++i) {
        const QByteArray arg(argv[i]);
        if (arg == "--headless")
            headless = true;
        if (arg == "--help" || arg == "--help-all" || arg == "-h" || arg == "--version" || arg == "-v")
            information = true;
#ifdef LINKDESK_LINUX_DESKTOP
        if (arg == "--command" || arg.startsWith("--command=") || arg == "--stdio" || arg == "--socket"
            || arg.startsWith("--socket=") || arg == "--args" || arg.startsWith("--args="))
            control = true;
#endif
    }
#ifdef LINKDESK_LINUX_DESKTOP
    umask(0077);
    const int signalFd = headless ? LinuxServer::prepareSignals() : -1;
    if (headless && signalFd < 0) {
        perror("signalfd");
        return 1;
    }
#endif
    std::unique_ptr<QCoreApplication> application;
    if (headless || information || control)
        application = std::make_unique<QCoreApplication>(argc, argv);
    else
#ifdef Q_OS_ANDROID
        // Android 页面全部由 Qt Quick 绘制，读屏服务沿 QQuickWindow 的无障碍树导航。
        application = std::make_unique<QGuiApplication>(argc, argv);
#else
        application = std::make_unique<QApplication>(argc, argv);
#endif
    QCoreApplication::setOrganizationName("LinkDesk");
    QCoreApplication::setApplicationName("LinkDesk");
    QCoreApplication::setApplicationVersion(QStringLiteral(LINKDESK_VERSION));
    Translations translations;
    if (!headless || information)
        translations.select(DisplayText::languageTag(QLocale::system().bcp47Name()));
    QCommandLineParser cli;
    cli.setApplicationDescription(DisplayText::message("文件互传"));
    cli.addHelpOption();
    cli.addVersionOption();
    cli.addOptions({ { "headless", DisplayText::message("只运行后台引擎") },
        { "stdio", DisplayText::message("用标准输入和输出驱动无窗口实例") },
        { "profile", DisplayText::message("设备资料目录"), "directory" },
        { "bind", DisplayText::message("本机监听 IP"), "ip" },
        { "port", DisplayText::message("TCP 监听端口（0 自动分配）"), "port" },
        { "name", DisplayText::message("本机显示名称"), "name" },
        { "scope", DisplayText::message("网络范围；每个范围使用独立资料目录"), "scope" } });
#ifdef LINKDESK_LINUX_DESKTOP
    cli.addOptions({ { "socket", "本机管理套接字的绝对路径", "path" },
        { "command", "向正在运行的无头服务发送引擎命令", "action" },
        { "args", "管理命令的 JSON 参数，- 表示从标准输入读取", "json", "{}" } });
#endif
    cli.process(*application);
#ifdef LINKDESK_LINUX_DESKTOP
    if (cli.isSet("command"))
        return LinuxServer::command(cli.isSet("socket") ? cli.value("socket") : LinuxServer::defaultSocket(),
            cli.value("command"), cli.value("args"));
    if ((control && !headless) || cli.isSet("args") || (cli.isSet("socket") && cli.value("socket").isEmpty())) {
        fputs("Use --headless with --stdio or --socket PATH, and --command ACTION with --args JSON.\n", stderr);
        return 1;
    }
#endif
    QString dir = cli.value("profile");
    if (dir.isEmpty())
        dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/profile";
#ifndef Q_OS_ANDROID
    const auto scope = cli.isSet("scope") ? cli.value("scope").trimmed() : QStringLiteral("default");
    auto profileKey = QFileInfo(dir).canonicalFilePath();
    if (profileKey.isEmpty())
        profileKey = QDir(dir).absolutePath();
#ifdef Q_OS_WIN
    profileKey = profileKey.toCaseFolded();
#endif
    const auto windowHash = QCryptographicHash::hash((profileKey + QChar::Null + scope).toUtf8(),
        QCryptographicHash::Sha256).toHex();
    QString windowId = QStringLiteral("LinkDesk-window-") + QString::fromLatin1(windowHash);
    if (!headless) {
#ifdef LINKDESK_LINUX_DESKTOP
        QGuiApplication::setDesktopFileName(QStringLiteral("linkdesk"));
        windowId = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation)
            + "/linkdesk-window-" + QString::fromLatin1(windowHash.first(32));
#endif
        QLocalSocket previous;
        previous.connectToServer(windowId);
        // 连接成功便由旧进程的 newConnection 唤起窗口，此进程可以退出。
        if (previous.waitForConnected(150))
            return 0;
    }
#endif
    QVariantMap options;
#ifdef Q_OS_ANDROID
    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    const auto filesDir = context.callObjectMethod("getFilesDir", "()Ljava/io/File;");
    options["androidShareRoot"] = filesDir.callMethod<QString>("getAbsolutePath") + QStringLiteral("/share-sources");
#endif
    options["requireListener"] = headless;
    for (const auto &key : { "name", "scope", "port", "bind" })
        if (cli.isSet(key))
            options[QString(key) == "bind" ? "host" : key] = cli.value(key);
    QThread worker;
    auto *engine = new Engine;
    // 先把引擎移交工作线程，稍后 open 在那里创建套接字、定时器和 SQLite 连接。
    engine->moveToThread(&worker);
    // 线程结束时让 Qt 在所属线程销毁引擎，释放该范围的锁和连接。
    QObject::connect(&worker, &QThread::finished, engine, &QObject::deleteLater);
    worker.start();
    QString error;
    bool ok = false;
    // 阻塞等待 open 完成，因此窗口能直接区分可用状态和打开资料失败。
    QMetaObject::invokeMethod(
        engine, [&] { ok = engine->open(dir, options, &error); }, Qt::BlockingQueuedConnection);
    int code = 1;
    if (!ok) {
        if (headless) {
            auto utf8 = error.toUtf8();
            fprintf(stderr, "%s\n", utf8.constData());
        } else {
#ifdef Q_OS_ANDROID
            const auto message = QJniObject::fromString(DisplayText::message(error));
            if (QJniObject::callStaticMethod<jboolean>("org/linkdesk/app/StartupError", "show",
                    "(Landroid/content/Context;Ljava/lang/String;)Z", context.object(), message.object<jstring>()))
                application->exec();
#else
            QMessageBox::critical(nullptr, DisplayText::message("文件互传"), DisplayText::message(error));
#endif
        }
    } else if (headless) {
#ifdef LINKDESK_LINUX_DESKTOP
        LinuxServer server(engine);
        QObject::connect(engine, &Engine::notice, application.get(),
            [](const QString &notice) { fprintf(stderr, "%s\n", qPrintable(notice)); });
        if (server.start(signalFd, cli.value("socket"), cli.isSet("stdio"), &error))
            code = application->exec();
        else
            fprintf(stderr, "%s\n", qPrintable(error));
#elif defined(Q_OS_WIN)
        if (cli.isSet("stdio"))
            startConsole(engine);
        code = application->exec();
#endif
    } else {
        auto *gui = qobject_cast<QGuiApplication *>(application.get());
        // 窗口和托盘共用项目图标，Windows 嵌入多尺寸 ICO，Linux 使用可缩放的 SVG。
        gui->setWindowIcon(QIcon(QStringLiteral(LINKDESK_ICON)));
        AppController controller(engine, dir);
        QQmlApplicationEngine qml;
        qml.addImageProvider("wallpaperblur", new WallpaperBlurProvider);
        auto language = [&](const QString &tag) {
            translations.select(tag);
            qml.setUiLanguage(tag);
            qml.retranslate();
        };
        language(controller.interfaceLanguage());
        controller.retranslate();
        QObject::connect(&controller, &AppController::languageChanged, &qml, language);
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        QString previousMode;
        auto nativeAppearance = [&] {
            const auto mode = controller.state().value("local").toMap().value("themeMode", "system").toString();
            if (mode == previousMode)
                return;
            previousMode = mode;
            if (mode == "dark")
                gui->styleHints()->setColorScheme(Qt::ColorScheme::Dark);
            else if (mode == "light")
                gui->styleHints()->setColorScheme(Qt::ColorScheme::Light);
            else
                gui->styleHints()->unsetColorScheme();
        };
        nativeAppearance();
        QObject::connect(&controller, &AppController::stateChanged, &qml, nativeAppearance);
#endif
        // QML 的 app 对应主线程里的控制器；各页面经它访问引擎。
        qml.rootContext()->setContextProperty("app", &controller);
#ifndef Q_OS_ANDROID
        qml.setInitialProperties({ { QStringLiteral("trayAvailable"), QSystemTrayIcon::isSystemTrayAvailable() } });
#endif
        qml.load(QUrl("qrc:/ui/qml/Main.qml"));
        auto *window
            = qml.rootObjects().isEmpty() ? nullptr : qobject_cast<QQuickWindow *>(qml.rootObjects().first());
        if (window) {
#ifndef Q_OS_ANDROID
            QSystemTrayIcon tray(gui->windowIcon());
            QMenu menu;
            auto show = [window] {
                window->showNormal();
                window->raise();
                window->requestActivate();
            };
            // 再次从开始菜单启动或切换至已打开的范围时恢复它原来的窗口。
            QLocalServer activation;
            activation.setSocketOptions(QLocalServer::UserAccessOption);
            QObject::connect(&activation, &QLocalServer::newConnection, window, [&activation, show] {
                while (auto *client = activation.nextPendingConnection()) {
                    client->disconnectFromServer();
                    client->deleteLater();
                }
                show();
            });
#ifdef LINKDESK_LINUX_DESKTOP
            // 持有引擎锁后才能回收异常退出遗留的窗口激活套接字。
            struct stat existing;
            if (lstat(QFile::encodeName(windowId).constData(), &existing) == 0 && S_ISSOCK(existing.st_mode)
                && existing.st_uid == geteuid())
                QLocalServer::removeServer(windowId);
#endif
            activation.listen(windowId);
            auto *openAction = menu.addAction(QString(), show);
            menu.addSeparator();
            auto *quitAction = menu.addAction(QString(), qApp, [] { QCoreApplication::exit(0); });
            auto trayLabels = [&] {
                openAction->setText(DisplayText::message("打开会话"));
                quitAction->setText(DisplayText::message("退出文件互传"));
                tray.setToolTip(DisplayText::message("文件互传"));
            };
            trayLabels();
            QObject::connect(&qml, &QQmlEngine::uiLanguageChanged, &menu, trayLabels);
            if (QSystemTrayIcon::isSystemTrayAvailable()) {
                // 有托盘时，关闭最后一个窗口后仍处理收发任务。托盘的退出菜单负责结束程序。
                gui->setQuitOnLastWindowClosed(false);
                tray.setContextMenu(&menu);
                tray.show();
                QObject::connect(&tray, &QSystemTrayIcon::activated, window, [show](auto why) {
                    if (why == QSystemTrayIcon::Trigger || why == QSystemTrayIcon::DoubleClick)
                        show();
                });
            }
#endif
            // GUI 入口会向平台注册无障碍根节点，供 Android 的读屏服务查询 Qt Quick 控件。
            code = QGuiApplication::exec();
        }
    }
    worker.quit();
    // 等引擎线程收尾后再离开 main，局部 QThread 不会在运行中析构。
    worker.wait();
#ifdef LINKDESK_LINUX_DESKTOP
    if (signalFd >= 0)
        close(signalFd);
#endif
    return code;
}
