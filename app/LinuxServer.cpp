#include "LinuxServer.h"
#include "Engine.h"
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QTimer>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <pthread.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace {
constexpr int maxRequestBytes = 1024 * 1024;
constexpr int timeoutMs = 30000;

int report(const QString &error) {
    fprintf(stderr, "%s\n", qPrintable(error));
    return 1;
}
QByteArray encoded(const QJsonObject &object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n';
}
QByteArray reply(Engine *engine, const QByteArray &line, bool *quit = nullptr) {
    const auto doc = QJsonDocument::fromJson(line);
    const auto request = doc.object();
    const auto action = request.value("action").toString();
    QVariant result;
    QString error;
    if (!doc.isObject() || action.isEmpty() || (request.contains("args") && !request["args"].isObject()))
        error = QStringLiteral("命令需要 JSON 对象、action 名称和对象类型的 args");
    else if (quit && action == "quit") {
        *quit = true;
        result = true;
    } else
        QMetaObject::invokeMethod(engine, [&] {
            result = engine->command(action, request.value("args").toObject().toVariantMap(), &error);
        }, Qt::BlockingQueuedConnection);
    return encoded({ { "id", request.value("id") }, { "result", QJsonValue::fromVariant(result) },
        { "error", error } });
}
// systemd 的就绪协议只需向 NOTIFY_SOCKET 发送数据报，普通前台服务没有此环境变量。
bool notifyReady(QString *error) {
    auto name = qgetenv("NOTIFY_SOCKET");
    if (name.isEmpty())
        return true;
    sockaddr_un address {};
    const bool abstract = name.startsWith('@');
    if ((!abstract && !name.startsWith('/')) || name.size() >= qsizetype(sizeof(address.sun_path))) {
        *error = QStringLiteral("systemd 通知套接字地址无效");
        return false;
    }
    if (abstract)
        name[0] = '\0';
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, name.constData(), size_t(name.size()));
    const auto size = socklen_t(offsetof(sockaddr_un, sun_path) + name.size() + (abstract ? 0 : 1));
    const int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    const char ready[] = "READY=1";
    const auto sent = fd < 0 ? -1 : sendto(fd, ready, sizeof(ready) - 1, 0,
        reinterpret_cast<const sockaddr *>(&address), size);
    const auto savedErrno = errno;
    if (fd >= 0)
        ::close(fd);
    if (sent == sizeof(ready) - 1)
        return true;
    *error = QStringLiteral("无法向 systemd 报告就绪：") + QString::fromLocal8Bit(strerror(savedErrno));
    return false;
}
}

LinuxServer::LinuxServer(Engine *engine) : m_engine(engine) { }
LinuxServer::~LinuxServer() {
    if (m_stdinFlags >= 0)
        fcntl(STDIN_FILENO, F_SETFL, m_stdinFlags);
    // 先撤下套接字，再由成员析构释放同名锁，后继进程才能安全清理崩溃残留。
    m_server.close();
}
int LinuxServer::prepareSignals() {
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGINT);
    if (pthread_sigmask(SIG_BLOCK, &mask, nullptr) != 0)
        return -1;
    return signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
}
QString LinuxServer::defaultSocket() {
    return QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/linkdesk/control.sock";
}
bool LinuxServer::start(int signalFd, const QString &socket, bool stdio, QString *error) {
    auto *stopping = new QSocketNotifier(signalFd, QSocketNotifier::Read, this);
    connect(stopping, &QSocketNotifier::activated, this, [signalFd] {
        signalfd_siginfo sig;
        if (::read(signalFd, &sig, sizeof(sig)) == sizeof(sig))
            QCoreApplication::quit();
    });
    if (!socket.isEmpty()) {
        const QFileInfo file(socket);
        const auto path = QFile::encodeName(socket);
        struct stat directory;
        if (!file.isAbsolute() || path.size() >= qsizetype(sizeof(sockaddr_un::sun_path))
            || stat(QFile::encodeName(file.absolutePath()).constData(), &directory) != 0
            || !S_ISDIR(directory.st_mode) || directory.st_uid != geteuid() || (directory.st_mode & 0022)) {
            *error = QStringLiteral("请指定较短的套接字绝对路径，父目录须存在、属于当前用户且仅该用户可写");
            return false;
        }
        m_controlLock = std::make_unique<QLockFile>(socket + ".lock");
        m_controlLock->setStaleLockTime(0);
        if (!m_controlLock->tryLock(0)) {
            *error = QStringLiteral("管理套接字已在使用或无法写入");
            return false;
        }
        struct stat existing;
        if (lstat(path.constData(), &existing) == 0) {
            // 另一个程序也可能使用这个名字。只清理本用户已不再监听的套接字。
            QLocalSocket probe;
            if (S_ISSOCK(existing.st_mode) && existing.st_uid == geteuid())
                probe.connectToServer(socket);
            if (!S_ISSOCK(existing.st_mode) || existing.st_uid != geteuid() || probe.waitForConnected(250)
                || probe.error() != QLocalSocket::ConnectionRefusedError || !QLocalServer::removeServer(socket)) {
                *error = QStringLiteral("管理套接字路径已被占用");
                return false;
            }
        }
        m_server.setSocketOptions(QLocalServer::UserAccessOption);
        connect(&m_server, &QLocalServer::newConnection, this, &LinuxServer::acceptClients);
        if (!m_server.listen(socket)) {
            *error = m_server.errorString();
            return false;
        }
    }
    if (stdio) {
        m_stdinFlags = fcntl(STDIN_FILENO, F_GETFL);
        if (m_stdinFlags < 0 || fcntl(STDIN_FILENO, F_SETFL, m_stdinFlags | O_NONBLOCK) != 0) {
            *error = QStringLiteral("无法打开标准输入");
            return false;
        }
        m_stdinNotifier = new QSocketNotifier(STDIN_FILENO, QSocketNotifier::Read, this);
        connect(m_stdinNotifier, &QSocketNotifier::activated, this, [this] { readStdin(); });
        QTimer::singleShot(0, this, [this] { readStdin(); });
    }
    return socket.isEmpty() || notifyReady(error);
}
void LinuxServer::acceptClients() {
    while (auto *client = m_server.nextPendingConnection()) {
        client->setReadBufferSize(maxRequestBytes + 1);
        connect(client, &QLocalSocket::disconnected, client, &QObject::deleteLater);
        QTimer::singleShot(timeoutMs, client, [client] { client->abort(); });
        auto readRequest = [this, client] {
            if (client->state() != QLocalSocket::ConnectedState)
                return;
            if (client->bytesAvailable() > maxRequestBytes)
                client->write(encoded({ { "error", QStringLiteral("命令超过 1 MiB") } }));
            else if (client->canReadLine())
                client->write(reply(m_engine, client->readLine()));
            else
                return;
            client->disconnectFromServer();
        };
        connect(client, &QLocalSocket::readyRead, client, readRequest);
        readRequest();
    }
}
bool LinuxServer::consoleLine(const QByteArray &line) {
    bool quit = false;
    const auto data = reply(m_engine, line, &quit);
    fwrite(data.constData(), 1, size_t(data.size()), stdout);
    fflush(stdout);
    if (quit)
        QCoreApplication::quit();
    return !quit;
}
void LinuxServer::readStdin() {
    char bytes[8192];
    for (;;) {
        const auto n = ::read(STDIN_FILENO, bytes, sizeof(bytes));
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return;
        if (n <= 0) {
            m_stdinNotifier->setEnabled(false);
            if (!m_input.isEmpty())
                consoleLine(m_input);
            QCoreApplication::quit();
            return;
        }
        m_input.append(bytes, n);
        qsizetype end;
        while ((end = m_input.indexOf('\n')) >= 0) {
            const auto line = m_input.first(end);
            m_input.remove(0, end + 1);
            if (!consoleLine(line))
                return;
        }
    }
}
int LinuxServer::command(const QString &socket, const QString &action, const QString &arguments) {
    QByteArray json = arguments.toUtf8();
    if (arguments == "-") {
        QFile input;
        if (!input.open(stdin, QIODevice::ReadOnly))
            return report(input.errorString());
        // 管道可能分多次写入。读到 EOF 再解析，同时限制整个请求的内存占用。
        json.clear();
        while (json.size() <= maxRequestBytes) {
            auto block = input.read(64 * 1024);
            if (block.isEmpty()) {
                if (input.error() != QFileDevice::NoError)
                    return report(input.errorString());
                break;
            }
            json.append(block);
        }
    }
    if (json.size() > maxRequestBytes)
        return report(QStringLiteral("命令超过 1 MiB"));
    const auto args = QJsonDocument::fromJson(json);
    if (!args.isObject())
        return report(QStringLiteral("--args 需要 JSON 对象，或用 - 从标准输入读取对象"));
    const auto request = encoded({ { "id", 1 }, { "action", action }, { "args", args.object() } });
    if (request.size() > maxRequestBytes)
        return report(QStringLiteral("命令超过 1 MiB"));
    QLocalSocket client;
    client.connectToServer(socket);
    if (!client.waitForConnected(3000))
        return report(socket + ": " + client.errorString());
    if (client.write(request) != request.size())
        return report(client.errorString());
    QDeadlineTimer deadline(timeoutMs);
    while (!client.canReadLine() && client.state() != QLocalSocket::UnconnectedState && !deadline.hasExpired()) {
        if (!client.waitForReadyRead(int(deadline.remainingTime())))
            break;
    }
    if (!client.canReadLine())
        return report(QStringLiteral("未收到完整的管理命令回复：") + client.errorString());
    const auto line = client.readLine();
    const auto result = QJsonDocument::fromJson(line);
    if (!result.isObject() || !result.object().contains("error"))
        return report(QStringLiteral("管理套接字返回了无效的回复"));
    fwrite(line.constData(), 1, size_t(line.size()), stdout);
    return result.object()["error"].toString().isEmpty() ? 0 : 1;
}
