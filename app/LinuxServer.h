#pragma once
#include <QLocalServer>
#include <QLockFile>
#include <QSocketNotifier>
#include <memory>

class Engine;

// 只在 Linux 构建。本地管理端口使用 Unix 套接字，文件传输继续使用引擎的 TLS 端口。
class LinuxServer final : public QObject {
public:
    explicit LinuxServer(Engine *engine);
    ~LinuxServer() override;
    // 在 Qt 和工作线程启动前屏蔽退出信号，之后在主事件循环中用 signalfd 接收。
    static int prepareSignals();
    static QString defaultSocket();
    static int command(const QString &socket, const QString &action, const QString &arguments);
    bool start(int signalFd, const QString &socket, bool stdio, QString *error);

private:
    void readStdin();
    bool consoleLine(const QByteArray &line);
    void acceptClients();
    Engine *m_engine;
    std::unique_ptr<QLockFile> m_controlLock;
    QLocalServer m_server;
    QByteArray m_input;
    int m_stdinFlags = -1;
    QSocketNotifier *m_stdinNotifier = nullptr;
};
