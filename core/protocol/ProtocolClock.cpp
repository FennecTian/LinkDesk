#include "ProtocolClock.h"
#include <QDateTime>
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace {
constexpr qint64 maxAge = 7LL * 24 * 3600 * 1000;
constexpr qint64 maxSkew = 12LL * 3600 * 1000;

// 与校准脚本使用同一内核时钟。NFS 上不同节点共用目录，校时记录只在本次开机有效。
struct Anchor {
    QString bootId, path;
    qint64 boot = -1, utc = 0, nextRead = 0;
    bool warned = false;

    Anchor() {
        const auto dir = qEnvironmentVariable("LINKDESK_CLOCK_DIR");
        if (!QDir::isAbsolutePath(dir))
            return;
        QFile id("/proc/sys/kernel/random/boot_id");
        if (!id.open(QIODevice::ReadOnly))
            return;
        bootId = QString::fromLatin1(id.readLine(64).trimmed());
        if (!QUuid(bootId).isNull())
            path = QDir(dir).filePath("clock-" + bootId + ".json");
    }

    void load() {
        boot = -1;
        const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0)
            return;
        QFile file;
        if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
            ::close(fd);
            return;
        }
        struct stat st { };
        if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 0077)
            || st.st_size > 1024)
            return;
        const auto json = QJsonDocument::fromJson(file.read(1025)).object();
        if (json.value("bootId").toString() != bootId)
            return;
        boot = json.value("bootMs").toInteger(-1);
        utc = json.value("utcMs").toInteger(-1);
    }

    qint64 read(qint64 wall) {
        timespec ts { };
        if (path.isEmpty() || clock_gettime(CLOCK_BOOTTIME, &ts))
            return wall;
        const qint64 now = qint64(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
        if (now >= nextRead) {
            load();
            nextRead = now + 30000;
        }
        if (boot >= 0 && boot <= now && now - boot <= maxAge && utc >= wall - maxAge - maxSkew
            && utc <= wall + maxSkew) {
            const auto corrected = utc + (now - boot);
            if (qAbs(corrected - wall) <= maxSkew) {
                warned = false;
                return corrected;
            }
        }
        if (!warned)
            qWarning("LinkDesk: clock reference missing or stale. Using system UTC for legacy/relay traffic.");
        warned = true;
        return wall;
    }
};
}
#endif

qint64 ProtocolClock::utcMs() {
    const qint64 wall = QDateTime::currentMSecsSinceEpoch();
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    static thread_local Anchor anchor;
    return anchor.read(wall);
#else
    return wall;
#endif
}
