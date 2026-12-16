// 独立测试进程使用临时凭据，让 Linux 网络和引擎测试在无 D-Bus 的构建机也能创建身份。
#pragma once
#include <QFile>
#include <QTemporaryDir>
#include <QUuid>

class TestCredential {
public:
    bool install() {
#ifdef Q_OS_LINUX
        QFile file(directory.filePath(QStringLiteral("linkdesk-passphrase")));
        const auto value = QUuid::createUuid().toByteArray() + '\n';
        if (!directory.isValid() || !file.open(QIODevice::WriteOnly)
            || !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
            || file.write(value) != value.size() || !file.flush())
            return false;
        return qputenv("LINKDESK_PASSPHRASE_FILE", QFile::encodeName(file.fileName()));
#else
        return true;
#endif
    }

private:
#ifdef Q_OS_LINUX
    QTemporaryDir directory;
#endif
};
