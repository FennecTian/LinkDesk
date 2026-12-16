// TransferService 实现会话里的发件、收件和回执。一次点击发送可产生一条消息、多个单项和多份逐设备投递。
// 从发送按钮跟一次文件，可以先读 enqueue、prepareSource 和 schedule，再看对端如何在 checkpoint 和 publish 中落盘。
// 两个终端分别持有自己的 SQLite 记录。跨机传递的是业务帧，数据库连接和文件句柄都留在本机。
#include "TransferService.h"
#include "Mp4Audio.h"
#include <QCache>
#include <QSharedPointer>

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QStorageInfo>
#ifdef Q_OS_ANDROID
#include <QJniObject>
#include <QStandardPaths>
#endif
#include <QTimer>
#include <QUuid>
#include <QtConcurrentRun>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <openssl/evp.h>
#include <stdexcept>
#ifdef Q_OS_WIN
#include <io.h>
#include <windows.h>
#elif defined(Q_OS_LINUX)
#include <cerrno>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef Q_OS_ANDROID
#include <sys/syscall.h>
#endif
#endif

namespace {
// DATA 每块至多 256 KiB。窗口限制发送方已经交给路由器、仍在等收件端落盘确认的字节数。
constexpr qint64 BlockBytes = 256 * 1024;
constexpr qint64 MaxBatchBytes = 16 * BlockBytes;
constexpr qint64 TextLimit = 64 * 1024;
// 重试期限从消息首次入库计时，重新打开程序或切换路径都沿用原日期。
constexpr qint64 RetryWindowMs = 7LL * 24 * 60 * 60 * 1000;
constexpr qint64 DefaultQuota = 2LL * 1024 * 1024 * 1024;

QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
qint64 now() { return QDateTime::currentMSecsSinceEpoch(); }
qint64 monotonicNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// 诊断模式每个阶段只写一行 stderr，标准输出仍只承载无窗口命令的响应。
void tracePerf(const char *phase, const QString &item, const QString &peer, QJsonObject fields) {
    fields.insert(QStringLiteral("phase"), QString::fromLatin1(phase));
    fields.insert(QStringLiteral("item"), item);
    if (!peer.isEmpty())
        fields.insert(QStringLiteral("peer"), peer);
    const auto line = QJsonDocument(fields).toJson(QJsonDocument::Compact);
    std::fprintf(stderr, "LINKDESK_PERF %s\n", line.constData());
    std::fflush(stderr);
}
// 协议中的编号使用小写、无大括号的 UUID 文本。同一个 UUID 在数据库和帧头中只有一种拼法。
bool validId(const QString &id) {
    const QUuid parsed(id);
    return !parsed.isNull() && parsed.toString(QUuid::WithoutBraces) == id;
}

void fail(const QString &message) { throw std::runtime_error(message.toUtf8().constData()); }

// 把 SQL 与参数分开给 SQLite。设备名、文件名和报错正文等外部输入始终只占一个绑定值。
QSqlQuery query(const QSqlDatabase &db, const QString &statement, const QVariantList &parameters = { }) {
    QSqlQuery q(db);
    if (!q.prepare(statement))
        fail(q.lastError().text());
    for (const auto &v : parameters)
        q.addBindValue(v);
    if (!q.exec())
        fail(q.lastError().text());
    return q;
}

// 调用处用空记录判断“尚未入库”。查询本身失败会抛出异常，供上层报告数据库错误。
QSqlRecord first(const QSqlDatabase &db, const QString &statement, const QVariantList &parameters = { }) {
    auto q = query(db, statement, parameters);
    return q.next() ? q.record() : QSqlRecord();
}

// 入队、重新接单和清理都涉及多行记录。作用域内发生异常时，析构函数回滚尚未提交的改动。
struct Transaction {
    QSqlDatabase db;
    bool done = false;
    explicit Transaction(const QSqlDatabase &connection)
        : db(connection) {
        if (!db.transaction())
            fail(db.lastError().text());
    }
    ~Transaction() {
        if (!done)
            db.rollback();
    }
    void commit() {
        if (!db.commit())
            fail(db.lastError().text());
        // 只有 SQLite 确认提交成功后才关闭回滚分支。提交失败仍走析构清理。
        done = true;
    }
};

// 协议沿用 120 个 UTF-16 单元的上限。落盘时还要给序号和扩展名预留空间，
// 以免中文名在共享存储中超过单个目录项的 255 字节限制。
QString boundedName(const QString &name, int sequence = 0, bool onDisk = false) {
    const auto number = sequence ? QString("(%1)").arg(sequence) : QString();
    const auto dot = name.lastIndexOf('.');
    const bool hasSuffix = dot > 0 && name.size() - dot < 120 && name.mid(dot).toUtf8().size() <= 240;
    const auto suffix = hasSuffix ? name.mid(dot) : QString();
    auto stem = hasSuffix ? name.left(dot) : name;
    stem.truncate(120 - suffix.size());
    if (!stem.isEmpty() && stem.back().isHighSurrogate())
        stem.chop(1);
    if (onDisk) {
        const auto limit = 255 - number.size() - suffix.toUtf8().size();
        while (stem.toUtf8().size() > limit)
            stem.chop(stem.back().isLowSurrogate() ? 2 : 1);
    }
    return stem + number + suffix;
}

// 远端文件名仅用作本机的末级名称。父目录由 offer 用本机生成的 UUID 分配。
QString safeName(QString value) {
    value = boundedName(value.normalized(QString::NormalizationForm_C)
                .replace(QRegularExpression(R"([<>:"/\\|?*\x00-\x1f\x7f])"), "_")
                .trimmed());
    // Windows 会裁掉文件名末尾的点和空格，先在这里处理，以便收件和清理使用相同名称。
    while (value.endsWith('.') || value.endsWith(' '))
        value.chop(1);
    // Windows 把 CON.txt 等带扩展名的名称也视为保留设备名。给这些名称加前缀后再落盘。
    static const QRegularExpression reserved(
        R"(^(CON|PRN|AUX|NUL|CONIN\$|CONOUT\$|COM[1-9¹²³]|LPT[1-9¹²³])(?:\.|$))",
        QRegularExpression::CaseInsensitiveOption);
    if (value.isEmpty() || value == "." || value == ".." || reserved.match(value).hasMatch())
        value.prepend("file_");
    return value;
}

QString attachmentPath(const QString &root, QString name) {
    if (name.compare(".incoming-part", Qt::CaseInsensitive) == 0)
        name.prepend("file_");
    return QDir(root).filePath(uuid() + "/" + name);
}

QString mediaKind(const QMimeType &mime) {
    const QString family = mime.name().section('/', 0, 0);
    return QStringList { "image", "video", "audio" }.contains(family) ? family : QStringLiteral("file");
}

// 发件时先用扩展名给出粗分类。扩展名没有提供媒体类型时，读取文件内容再判断。
QString fileKind(const QString &path) {
    if (path.endsWith(".m4a", Qt::CaseInsensitive))
        return QStringLiteral("audio");
    QMimeDatabase types;
    const QString extension = mediaKind(types.mimeTypeForFile(path, QMimeDatabase::MatchExtension));
    return extension != "file" ? extension
                               : mediaKind(types.mimeTypeForFile(path, QMimeDatabase::MatchContent));
}

QByteArray digest(const QByteArray &data) {
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256);
}

struct FileDigest {
    QByteArray bytes;
    QString error;
};
// 工作线程独立打开文件并顺序读入 SHA-256。expectedSize 是 OFFER 将声明的总字节数。
FileDigest hashFile(const QString &path, qint64 expectedSize) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return { { }, f.errorString() };
    if (f.size() != expectedSize)
        return { { }, QStringLiteral("文件大小已改变，请重新选择文件") };
    // EVP 使用本机 OpenSSL 提供的 SHA-256 实现。每个摘要任务只占用一份固定读缓冲，工作线程栈不随文件扩大。
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!ctx || EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) != 1)
        return { { }, QStringLiteral("无法初始化文件 SHA-256") };
    QByteArray buffer(1024 * 1024, Qt::Uninitialized);
    qint64 total = 0;
    while (true) {
        const auto n = f.read(buffer.data(), buffer.size());
        if (n < 0 || f.error() != QFileDevice::NoError)
            return { { }, f.errorString() };
        if (n == 0)
            break;
        if (n > expectedSize - total)
            return { { }, QStringLiteral("计算摘要时文件大小已改变") };
        if (EVP_DigestUpdate(ctx.get(), buffer.constData(), size_t(n)) != 1)
            return { { }, QStringLiteral("计算文件 SHA-256 失败") };
        total += n;
    }
    // 读到 EOF 后核对累计读取量和文件现长。空文件也调用 Final，得到标准的空字节串摘要。
    if (total != expectedSize || f.size() != expectedSize)
        return { { }, QStringLiteral("计算摘要时文件大小已改变") };
    QByteArray result(32, Qt::Uninitialized);
    unsigned int length = 0;
    if (EVP_DigestFinal_ex(ctx.get(), reinterpret_cast<unsigned char *>(result.data()), &length) != 1 || length != 32)
        return { { }, QStringLiteral("无法完成文件 SHA-256") };
    return { result, { } };
}

// 中继只见粗分类。终端同时检查扩展名、文件头和声明类型。
bool matchesMediaKind(QFile &file, const QString &kind, const QString &name) {
    QMimeDatabase types;
    const auto detected = types.mimeTypeForData(&file);
    const auto byHeader = mediaKind(detected);
    if (name.endsWith(".m4a", Qt::CaseInsensitive)) {
        if (kind != "audio")
            return false;
        // isom、mp42、3gp4 等品牌不能说明是否有视频轨。M4A 以轨道为准，同时保留
        // 对明确识别为其他音频的旧录音（如裸 AAC）的兼容性。
        if (byHeader != "audio" || detected.name() == "audio/mp4" || file.peek(8).mid(4) == "ftyp")
            return hasMp4AudioTracksOnly(file);
    }
    const auto byName = mediaKind(types.mimeTypeForFile(name, QMimeDatabase::MatchExtension));
    return (byName == "file" || byName == kind) && (byHeader == "file" || byHeader == kind)
        && !(kind != "file" && detected.inherits("text/plain") && byHeader == "file");
}

// 收件端用同一算法复算磁盘内容，并核对 UTF-8 文本或媒体类型，再把结果交回引擎线程。
FileDigest inspectIncoming(const QString &path, qint64 size, const QString &kind, const QString &name) {
    FileDigest result = hashFile(path, size);
    if (!result.error.isEmpty())
        return result;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return { { }, f.errorString() };
    if (kind == "text") {
        if (size > TextLimit || !f.readAll().isValidUtf8())
            return { { }, "文本不是有效的 UTF-8 编码" };
    } else if (!matchesMediaKind(f, kind, name)) {
        return { { }, "文件扩展名、文件头与声明类型不符" };
    }
    return result;
}

#ifdef Q_OS_LINUX
bool syncDescriptor(int fd) {
    int result;
    do {
        result = ::fsync(fd);
    } while (result < 0 && errno == EINTR);
    return result == 0;
}

// Linux 分别持久化文件内容和目录项。新建暂存文件或改名后，需要同步相应的目录。
bool syncDirectory(const QString &path) {
    const int fd = ::open(QFile::encodeName(path).constData(), O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    const bool ok = syncDescriptor(fd);
    ::close(fd);
    return ok;
}
#endif

// checkpoint 依赖这个返回值决定能否推进 prefix。刷盘失败时保留上次已确认的位置。
bool durableFlush(QFile &file) {
    if (!file.flush())
        return false;
#ifdef Q_OS_WIN
    // Qt 的文件句柄是 CRT 描述符。先刷新 Qt 缓冲，再将系统缓存写至设备。
    return ::FlushFileBuffers(reinterpret_cast<HANDLE>(_get_osfhandle(file.handle())));
#else
    return syncDescriptor(file.handle());
#endif
}

// 保留系统错误码，区分重名、文件系统不支持、空间和权限错误。
int commitFile(const QString &temp, const QString &final) {
#ifdef Q_OS_WIN
    const auto from = QDir::toNativeSeparators(temp), to = QDir::toNativeSeparators(final);
    return MoveFileExW(reinterpret_cast<LPCWSTR>(from.utf16()), reinterpret_cast<LPCWSTR>(to.utf16()),
        MOVEFILE_WRITE_THROUGH) ? 0 : int(GetLastError());
#else
    const auto from = QFile::encodeName(temp), to = QFile::encodeName(final);
#ifdef Q_OS_ANDROID
    // Android 9/10 的内核已有 renameat2，bionic 从 API 30 起才导出同名函数。
    const auto result = ::syscall(__NR_renameat2, AT_FDCWD, from.constData(), AT_FDCWD, to.constData(), RENAME_NOREPLACE);
#else
    const auto result = ::renameat2(AT_FDCWD, from.constData(), AT_FDCWD, to.constData(), RENAME_NOREPLACE);
#endif
    return result == 0 ? 0 : errno;
#endif
}

QString commitError(int code) {
#ifdef Q_OS_WIN
    if (code == ERROR_DISK_FULL || code == ERROR_HANDLE_DISK_FULL)
        return QStringLiteral("收件磁盘空间不足");
    if (code == ERROR_FILENAME_EXCED_RANGE)
        return QStringLiteral("收件文件名过长，请缩短文件名后重新发送");
    if (code == ERROR_ACCESS_DENIED || code == ERROR_WRITE_PROTECT)
#else
    if (code == ENOSPC || code == EDQUOT)
        return QStringLiteral("收件磁盘空间不足");
    if (code == ENAMETOOLONG)
        return QStringLiteral("收件文件名过长，请缩短文件名后重新发送");
    if (code == EINVAL || code == ENOSYS || code == EOPNOTSUPP || code == EXDEV)
        return QStringLiteral("收件目录不支持安全保存，请更换收件目录后重试");
    if (code == EACCES || code == EPERM || code == EROFS)
#endif
        return QStringLiteral("收件目录不允许保存此文件，请检查存储权限或更换收件目录后重试");
    return QStringLiteral("收件文件保存失败，请更换收件目录后重试");
}

// Windows 的目录联接和文件符号链接都带重解析点属性。检查范围包括文件本身及其各级父目录。
bool reparse(const QString &path) {
#ifdef Q_OS_WIN
    DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()));
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    return QFileInfo(path).isSymLink();
#endif
}

// 所有内部目录名来自本地生成的 UUID；恢复时再次检查路径组件，避免联接点越界。
bool trustedPath(const QString &path) {
    QFileInfo current(path);
#ifdef Q_OS_ANDROID
    // Android 按应用挂载私有 files 目录。它以上的路径由系统管理；逐级核验用户能创建的子目录。
    const QString privateRoot
        = QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
    // 撤销权限后 Android 仍可能允许应用读取自己创建的文件。用户重新授权前停止访问共享目录。
    if (!current.absoluteFilePath().startsWith(privateRoot + '/') && current.absoluteFilePath() != privateRoot
        && !QJniObject::callStaticMethod<jboolean>("org/linkdesk/app/MobileDraft", "storageAccessAllowed", "()Z"))
        return false;
#endif
    while (true) {
#ifdef Q_OS_ANDROID
        if (current.absoluteFilePath() == privateRoot)
            return true;
#endif
        if (reparse(current.absoluteFilePath()))
            return false;
        const QString parent = current.absolutePath();
        if (current.absoluteFilePath() == parent)
            break;
        current.setFile(parent);
    }
    return true;
}

// 相同摘要可以属于两次独立收件。改名时用卷和文件编号追踪原件，再用内容摘要复核。
QString fileKey(const QFileInfo &file) {
#ifdef Q_OS_WIN
    const auto path = QDir::toNativeSeparators(file.absoluteFilePath());
    HANDLE h = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return {};
    BY_HANDLE_FILE_INFORMATION info {};
    const bool ok = GetFileInformationByHandle(h, &info);
    CloseHandle(h);
    if (!ok)
        return {};
    return QString("%1:%2:%3:%4:%5").arg(info.dwVolumeSerialNumber).arg(info.nFileIndexHigh)
        .arg(info.nFileIndexLow).arg(info.ftCreationTime.dwHighDateTime).arg(info.ftCreationTime.dwLowDateTime);
#else
    struct stat info {};
    if (::lstat(QFile::encodeName(file.absoluteFilePath()).constData(), &info) || !S_ISREG(info.st_mode))
        return {};
    return QString("%1:%2:%3").arg(qulonglong(info.st_dev)).arg(qulonglong(info.st_ino))
        .arg(file.birthTime().toMSecsSinceEpoch());
#endif
}

struct InboxMove {
    QString file, error;
    bool pending = false;
};

#ifdef Q_OS_LINUX
// Android 部分共享目录不接受 RENAME_NOREPLACE。目标由引擎独占创建，后台只向该文件追加。
bool sameOutput(int fd, const QString &target, bool requireSingleLink = true) {
    struct stat opened {}, current {};
    return ::fstat(fd, &opened) == 0 && S_ISREG(opened.st_mode) && (!requireSingleLink || opened.st_nlink == 1)
        && ::lstat(QFile::encodeName(target).constData(), &current) == 0
        && opened.st_dev == current.st_dev && opened.st_ino == current.st_ino;
}

int copyInboxFile(int fd, const QString &source, const QString &target, qint64 size, const QByteArray &expected) {
    auto close = qScopeGuard([fd] { ::close(fd); });
    QFile input(source);
    if (!trustedPath(source) || !input.open(QIODevice::ReadOnly) || input.size() != size)
        return EIO;
    struct stat info {};
    if (!sameOutput(fd, target) || ::fstat(fd, &info) != 0 || info.st_size > size)
        return EEXIST;
    // 恢复时逐块核对已有前缀。若内容已改变，保留它并另选新名。
    QByteArray block(512 * 1024, Qt::Uninitialized), prefix;
    if (info.st_size)
        prefix.resize(block.size());
    for (qint64 at = 0; at < size;) {
        const bool compare = at < info.st_size;
        const qint64 n = qMin<qint64>(block.size(), (compare ? info.st_size : size) - at);
        if (input.read(block.data(), n) != n)
            return EIO;
        if (compare) {
            if (::pread(fd, prefix.data(), size_t(n), at) != n || memcmp(prefix.constData(), block.constData(), size_t(n)))
                return EEXIST;
        } else {
            for (qint64 written = 0; written < n;) {
                const auto count = ::write(fd, block.constData() + written, size_t(n - written));
                if (count < 0 && errno == EINTR)
                    continue;
                if (count <= 0)
                    return count < 0 ? errno : EIO;
                written += count;
            }
        }
        at += n;
    }
    if (!syncDescriptor(fd))
        return errno;
    if (!sameOutput(fd, target) || !trustedPath(target))
        return EEXIST;
    const auto digest = hashFile(target, size);
    if (!digest.error.isEmpty() || digest.bytes != expected)
        return ESTALE;
    if (!syncDirectory(QFileInfo(target).absolutePath()))
        return EIO;
    return sameOutput(fd, target) ? 0 : EEXIST;
}
#endif

struct InboxEntry {
    QString origin, item, original, path, target, key, state;
    QByteArray hash;
    qint64 size, modified;
    bool legacy;
};

// 工作线程只读磁盘。常规检查仅核对文件标识、大小和时间，路径变化时才枚举对应目录。
QList<InboxEntry> checkInbox(QList<InboxEntry> entries, bool organize, bool manual) {
    QHash<QString, QMultiHash<QString, QString>> indexes;
    QHash<QString, bool> accessible;
    QList<InboxEntry> changed;
    for (auto &entry : entries) {
        const auto oldState = entry.state;
        const QString oldPath = entry.path;
        const auto oldStamp = entry.modified;
        const auto oldKey = entry.key;
        QFileInfo file(oldPath);
        const auto folder = file.absolutePath();
        if (!accessible.contains(folder))
            accessible.insert(folder, trustedPath(folder) && QFileInfo(folder).isReadable());
        if (!accessible.value(folder)) {
            // 移动卷离线与单个文件被删除是两种状态。旧目录整理中断时，先尝试恢复目标。
            if (entry.target.isEmpty() || !trustedPath(entry.target) || !QFileInfo::exists(entry.target)) {
                entry.state = "unavailable";
                if (oldState != entry.state || (organize && entry.legacy))
                    changed.append(entry);
                continue;
            }
            file.setFile(entry.target);
        }
        if (!entry.target.isEmpty() && !file.exists() && QFileInfo::exists(entry.target))
            file.setFile(entry.target);
        if (!manual && oldState == "deleted" && !file.exists())
            continue;
        auto key = file.isFile() && !reparse(file.filePath()) ? fileKey(file) : QString();
        if (!entry.key.isEmpty() && key != entry.key) {
            if (!indexes.contains(folder)) {
                auto &index = indexes[folder];
                const auto files = QDir(folder).entryInfoList(QDir::Files | QDir::Hidden | QDir::NoSymLinks);
                for (const auto &other : files)
                    if (!reparse(other.filePath()))
                        index.insert(fileKey(other), other.absoluteFilePath());
            }
            const auto &index = indexes.constFind(folder).value();
            if (index.count(entry.key) == 1) {
                file.setFile(index.value(entry.key));
                key = entry.key;
            }
        }
        const auto stamp = file.lastModified().toMSecsSinceEpoch();
        const bool sameFile = !entry.key.isEmpty() && entry.key == key;
        const bool verify = manual || !sameFile || entry.modified != stamp || file.filePath() != oldPath
            || (organize && entry.legacy) || oldState == "unavailable" || oldState == "deleted";
        if (!file.exists()) {
            entry.state = "deleted";
        } else if (!file.isFile() || reparse(file.filePath())) {
            entry.state = "unavailable";
        } else if (!entry.key.isEmpty() && !sameFile) {
            // 同一路径可以已被新收件占用。旧记录不得指向或清理新文件。
            entry.state = key.isEmpty() ? "unavailable" : "deleted";
        } else if (!verify && (entry.size == file.size() || oldState == "modified")) {
            continue;
        } else {
            auto result = file.size() == entry.size ? hashFile(file.filePath(), entry.size) : FileDigest {};
            if (!result.error.isEmpty()) {
                entry.state = "unavailable";
            } else if (result.bytes != entry.hash) {
                entry.state = "modified";
            } else {
                entry.path = file.absoluteFilePath();
                entry.state = file.fileName() == entry.original ? "received" : "renamed";
                entry.key = key;
            }
            if (sameFile || entry.state == "received" || entry.state == "renamed")
                entry.modified = stamp;
        }
        if (entry.state != oldState || entry.path != oldPath || !entry.target.isEmpty()
            || entry.modified != oldStamp || entry.key != oldKey || (organize && entry.legacy))
            changed.append(entry);
    }
    return changed;
}

// 同一单项发给 B、C 时共用 item UUID。用端点和单项共同索引，两个收件人的窗口可以独立推进。
QString progressKey(const QString &peer, const QString &item) { return peer + '/' + item; }

// 请求与回复携带同一 msg、item、kind、size。size 在续传时仍是完整单项的字节数。
QCborMap header(const QString &op, const QSqlRecord &r) {
    return { { QStringLiteral("op"), op }, { QStringLiteral("msg"), r.value("msg").toString() },
        { QStringLiteral("item"), r.value("item").toString() },
        { QStringLiteral("kind"), r.value("kind").toString() },
        { QStringLiteral("size"), r.value("size").toLongLong() } };
}
}

// State 由 TransferService 独占。下面的窗口与缓冲随进程结束释放，SQLite 保留下一次启动所需的任务状态。
class TransferService::State {
public:
    explicit State(TransferService *service)
        : owner(service) { }
    ~State() {
        if (db.isValid()) {
            const auto name = db.connectionName();
            db.close();
            // 先释放本对象持有的数据库连接句柄，再按名称移除 Qt 注册的连接。
            db = { };
            QSqlDatabase::removeDatabase(name);
        }
    }
    TransferService *owner;
    QSqlDatabase db;
    QString id, inboxPath;
    qint64 quota = DefaultQuota;
    const bool perfTrace = qEnvironmentVariableIntValue("LINKDESK_PERF_TRACE") == 1;
    QTimer *refresh = nullptr, *timer = nullptr, *inboxTimer = nullptr;
    bool scanning = false, scanRequested = false, organizeRequested = false;
    // 每个目标独立维护未确认窗口；超时后由接收端的已提交前缀重新建窗。
    struct Window {
        // high 是下一段待发数据的偏移，at 是收件端已落盘并确认的连续前缀长度。两者都以字节计。
        qint64 high = 0;
        qint64 activeAt = 0;
        qint64 savedAt = 0;
        // 以相邻两次采样的毫秒数和已确认字节增量估算写入速度，供 sendWindow 调整在途数据量。
        qint64 sampleAt = 0;
        qint64 sampledPrefix = 0;
        qint64 batchBytes = 4 * BlockBytes;
        qint64 acknowledged = -1, lastMarker = 0;
        qint64 openedNs = 0, sentBytes = 0, acknowledgements = 0, maxOutstanding = 0;
        // 窗口共享同一已打开的源文件。窗口被移除后，本轮发送用完即可关闭句柄。
        QSharedPointer<QFile> source;
    };
    QHash<QString, Window> windows;
    // 一个 Batch 只保存一个来源的一个单项。其内容紧接数据库里的 prefix，在 checkpoint 前仍属于未确认字节。
    struct Batch {
        QByteArray bytes;
        QString peer, item;
    };
    QHash<QString, Batch> batches;
    struct CheckpointStats {
        qint64 bytes = 0, count = 0, timerCount = 0, maxBytes = 0, fileNs = 0, sqlNs = 0;
    };
    QHash<QString, CheckpointStats> receiveStats;
    // 缓存最近使用的暂存文件句柄。文件校验、取消和恢复时显式释放对应句柄。
    QCache<QString, QFile> sinks { 4 };
    qsizetype bufferedBytes = 0;
    QTimer *batchTimer = nullptr;
    // contacted 管理逐项再次发出 OFFER 或 CANCEL 的间隔，lastSweep 记录最近清理过期收件的时刻。
    QHash<QString, qint64> contacted;
    qint64 lastSweep = 0;
    // 源文件用本地 item 编号去重，收件摘要用“来源/item”去重，避免同一内容并行启动两次校验。
    QSet<QString> hashing;
    QString setting(const QString &key, const QString &fallback = { }) const {
        auto r = first(db, "SELECT value FROM settings WHERE key=?", { key });
        return r.isEmpty() ? fallback : r.value(0).toString();
    }
    Batch takeBatch(const QString &token) {
        auto batch = batches.take(token);
        bufferedBytes -= batch.bytes.size();
        // 刷盘、重邀、拒收都会移走批次。最后一批退出后撤销旧闹钟，下一批有完整的 80 ms 收集数据。
        if (batchTimer && batches.isEmpty())
            batchTimer->stop();
        return batch;
    }
    void putSetting(const QString &key, const QString &value) {
        query(db, "INSERT OR REPLACE INTO settings VALUES(?,?)", { key, value });
    }
    // 数据帧可能密集到达，同一个界面刷新周期只发送一次通知。
    void change() {
        if (refresh && !refresh->isActive())
            refresh->start();
    }
    // Qt 定时器、信号和槽共用这个异常出口，让失效路径、数据库错误等通过 problem 返回界面。
    template <class F> void guard(F work) {
        try {
            work();
        } catch (const std::exception &e) {
            emit owner->problem(QString::fromUtf8(e.what()));
        }
    }
    QSqlRecord item(const QString &origin, const QString &key) const {
        return first(db, "SELECT * FROM items WHERE origin=? AND item=?", { origin, key });
    }
    // 回复从本机登记的单项重建帧头。最终回执附原摘要，续传回复附最后一次已持久化的前缀。
    void reply(const QString &peer, const QString &op, const QSqlRecord &r, const QString &reason = { }) {
        auto out = header(op, r);
        if (op == "RECEIPT")
            out.insert(QStringLiteral("hash"), r.value("hash").toByteArray());
        if (op == "RESUME")
            out.insert(QStringLiteral("at"), r.value("prefix").toLongLong());
        if (!reason.isEmpty())
            out.insert(QStringLiteral("reason"), reason);
        emit owner->outgoing(peer, out);
    }
    void setup();
    void forceErase(const QString &origin, const QString &message);
    void stopDeliveries(const QString &message, const QString &peer = { });
    void discardPart(const QSqlRecord &r);
    void clearDiscards();
    void removeReceivedFile(const QSqlRecord &r);
    InboxMove moveToInbox(const QSqlRecord &r, const QString &source, const QString &name);
#ifdef Q_OS_LINUX
    int startInboxCopy(const QSqlRecord &r, const QString &source, const QString &target, bool resumeCopy);
#endif
    void prepareSource(const QSqlRecord &r);
    void schedule();
    void sendWindow(const QString &peer, const QSqlRecord &r, qint64 at);
    void handle(const QString &peer, const QCborMap &f);
    void checkpoint(const QString &token, bool byTimer = false);
    void offer(const QString &peer, const QCborMap &f);
    void admit(const QSqlRecord &r);
    void resume(const QString &peer, QSqlRecord r);
    void finish(const QString &peer, QSqlRecord r);
    void publish(const QString &peer, const QSqlRecord &r, const QString &verified);
    void receiverError(
        const QString &peer, const QSqlRecord &r, const QString &reason, const QString &operation = "REJECT");
};

// 引擎启动时建立或打开本机的数据表，恢复上次进程退出时正在发送、等待或计算摘要的任务。
void TransferService::State::setup() {
    // WAL 记录已提交的更改。FULL 要求提交时同步日志。后续 RESUME 与 RECEIPT 的顺序依赖这些提交的结果。
    query(db, "PRAGMA journal_mode=WAL");
    query(db, "PRAGMA synchronous=FULL");
    query(db, "PRAGMA foreign_keys=ON");
    // 先读取库结构版本。遇到更高版本时退出，把原库留给能够识别其结构的程序。
    const int version = first(db, "PRAGMA user_version").value(0).toInt();
    if (version > 3)
        fail("此数据目录由更新版本的程序创建");
    // 建表、索引与版本一起提交，第一次启动中断后仍可重新运行建库过程。
    Transaction transaction(db);
    query(db, "CREATE TABLE IF NOT EXISTS settings(key TEXT PRIMARY KEY,value TEXT)");
    // 隐藏时间线用单独的键表。清除聊天记录后，原收件编号仍可用于回答重复投递。
    query(db, "CREATE TABLE IF NOT EXISTS hidden_messages(origin TEXT,msg TEXT,PRIMARY KEY(origin,msg))");
    // 撤销配对仍展示旧消息，同时拦截该消息在重新配对后才抵达的附件。
    query(db, "CREATE TABLE IF NOT EXISTS revoked_messages(origin TEXT,msg TEXT,PRIMARY KEY(origin,msg))");
    // 强删的消息拒绝后来才到的附件；notify 是要交给原发件端的撤单通知编号，收到确认后置空。
    query(db,
        "CREATE TABLE IF NOT EXISTS deleted_messages(origin TEXT,msg TEXT,notify TEXT,PRIMARY "
        "KEY(origin,msg))");
    query(
        db, "CREATE INDEX IF NOT EXISTS pending_stops ON deleted_messages(notify) WHERE notify IS NOT NULL");
    // CANCEL 可能先于 OFFER，也可能跨进程重启重放。只保存终止协议所需的元数据。
    query(db,
        "CREATE TABLE IF NOT EXISTS cancelled_items(origin TEXT,item TEXT,msg TEXT,kind TEXT,size INTEGER,"
        "attempt TEXT,terminal INTEGER,PRIMARY KEY(origin,item))");
    // 登记历史收件根目录，便于更换默认目录后核对旧文件的清理范围。
    query(db, "CREATE TABLE IF NOT EXISTS inbox_roots(path TEXT COLLATE NOCASE PRIMARY KEY)");
    // messages 的 seq 是本地入库顺序。跨设备识别一条消息时使用原始来源和消息编号。
    query(db,
        "CREATE TABLE IF NOT EXISTS messages(seq INTEGER PRIMARY KEY,origin TEXT,msg TEXT,created INTEGER,"
        "outgoing INTEGER,UNIQUE(origin,msg))");
    // items 每行对应正文或一个附件。prefix 记录收件端已落盘的连续字节数，position 记录单项在消息中的顺序。
    query(db,
        "CREATE TABLE IF NOT EXISTS items(origin TEXT,item TEXT,msg TEXT,kind TEXT,name TEXT,size INTEGER,"
        "hash BLOB,path TEXT,body TEXT,modified INTEGER,phase TEXT,prefix INTEGER DEFAULT 0,"
        "reason TEXT DEFAULT '',position INTEGER,PRIMARY KEY(origin,item),"
        "FOREIGN KEY(origin,msg) REFERENCES messages(origin,msg))");
    query(db, "CREATE INDEX IF NOT EXISTS items_message ON items(origin,msg,position)");
    // 手机回收一份分享原件前按路径查历史引用，避免逐个原件重复扫描整张附件表。
    query(db, "CREATE INDEX IF NOT EXISTS items_path ON items(path) WHERE path IS NOT NULL");
    // deliveries 每行只描述某个单项发往一台设备的结果，因此群发中的失败或暂停可以单独处理。
    query(db,
        "CREATE TABLE IF NOT EXISTS deliveries(origin TEXT,item TEXT,recipient TEXT,state TEXT,"
        "confirmed INTEGER DEFAULT 0,reason TEXT DEFAULT '',route TEXT DEFAULT '',"
        "PRIMARY KEY(origin,item,recipient),FOREIGN KEY(origin,item) REFERENCES items(origin,item))");
    query(db, "CREATE INDEX IF NOT EXISTS pending ON deliveries(state,recipient)");
    if (version < 2)
        query(db, "ALTER TABLE deliveries ADD COLUMN final_cancel INTEGER NOT NULL DEFAULT 0");
    // 本地文件生命周期独立于传输回执。收件目录可公开，原始摘要、实际名称和改名意图留在私有库里。
    if (version < 3 && !db.record("items").contains("local_state")) {
        query(db, "ALTER TABLE items ADD COLUMN local_state TEXT");
        query(db, "ALTER TABLE items ADD COLUMN local_name TEXT");
        query(db, "ALTER TABLE items ADD COLUMN file_key TEXT");
        query(db, "ALTER TABLE items ADD COLUMN target TEXT");
    }
    query(db, "CREATE VIEW IF NOT EXISTS inbox_files AS SELECT i.origin,i.msg,i.item,i.name AS original_name,"
        "COALESCE(i.local_name,i.name) AS saved_name,i.path,lower(hex(i.hash)) AS sha256,i.size,"
        "CASE WHEN i.phase='received' THEN COALESCE(i.local_state,i.phase) ELSE i.phase END AS state "
        "FROM items i JOIN messages m USING(origin,msg) WHERE m.outgoing=0 AND i.kind!='text' "
        "AND i.phase IN ('received','removing','removed')");
    query(db, "PRAGMA user_version=3");
    transaction.commit();
    // 设备身份必须与历史记录所属身份一致，否则继续派发会把原发件箱挂到另一份设备密钥下。
    const auto existingId = setting("identity");
    if (!existingId.isEmpty() && existingId != id)
        fail("收发数据库与当前设备身份不符");
    putSetting("identity", id);
    // 进程重启后旧连接已结束。之前发送中和等待回复的任务重新发 OFFER，接收方返回真实断点。
    query(db, "UPDATE deliveries SET state='pending' WHERE state IN ('sending','waiting')");
    // 摘要可能算到一半就退出。重开后从原文件重新计算，发送前仍需通过大小与摘要核验。
    auto q = query(db, "SELECT * FROM items WHERE origin=? AND phase IN ('preparing','checking')", { id });
    while (q.next())
        prepareSource(q.record());
}

TransferService::TransferService(QObject *parent)
    : QObject(parent)
    , d(std::make_unique<State>(this)) { }
TransferService::~TransferService() = default;

bool TransferService::open(QString dataDir, QString selfId, QString *error) {
    try {
        if (d->db.isValid())
            fail("收发数据库已打开");
        if (selfId.isEmpty() || !QDir().mkpath(dataDir))
            fail("无法创建资料目录");
        d->id = selfId;
        // Qt 按名称管理数据库连接。每个实例用独立连接名，便于同一进程内分别打开测试资料。
        d->db = QSqlDatabase::addDatabase("QSQLITE", uuid());
        d->db.setDatabaseName(QDir(dataDir).absoluteFilePath("transfer.sqlite"));
        if (!d->db.open())
            fail(d->db.lastError().text());
        d->setup();
        d->inboxPath = d->setting("inbox", QDir(dataDir).absoluteFilePath("Inbox"));
        d->quota = d->setting("quota", QString::number(DefaultQuota)).toLongLong();
        // 移动卷离线或 Android 撤销授权时仍能进入设置切换目录，不把新文件悄悄转存到别处。
        if (!trustedPath(d->inboxPath) || !QDir().mkpath(d->inboxPath)) {
            if (d->setting("inbox").isEmpty())
                fail("无法打开收件目录");
            emit problem("收件目录不可用");
        }
        // 先登记当前收件目录，再补做上次未完成的文件删除。文件已经删除时也可补全状态。
        query(d->db, "INSERT OR IGNORE INTO inbox_roots VALUES(?)", { QDir(d->inboxPath).absolutePath() });
        auto removals = query(d->db, "SELECT * FROM items WHERE phase='removing' AND origin!=?", { d->id });
        while (removals.next())
            d->guard([&] { d->removeReceivedFile(removals.record()); });
        d->guard([&] { d->clearDiscards(); });
        d->refresh = new QTimer(this);
        d->refresh->setSingleShot(true);
        d->refresh->setInterval(200);
        connect(d->refresh, &QTimer::timeout, this, &TransferService::changed);
        d->inboxTimer = new QTimer(this);
        connect(d->inboxTimer, &QTimer::timeout, this, [this] {
            if (!d->scanning)
                scanInbox(false, false);
        });
        d->inboxTimer->start(10000);
        scanInbox(false, false);
        // 调度检查和界面刷新各用一个计时器，慢速连接仍会按任务自己的重试间隔运行。
        d->timer = new QTimer(this);
        d->timer->setInterval(300);
        connect(d->timer, &QTimer::timeout, this, [this] { d->guard([this] { d->schedule(); }); });
        d->timer->start();
        // 小批数据在 80 ms 后也会刷盘，慢速链路可以在窗口填满前收到进度确认。
        d->batchTimer = new QTimer(this);
        d->batchTimer->setSingleShot(true);
        d->batchTimer->setInterval(80);
        connect(d->batchTimer, &QTimer::timeout, this, [this] {
            d->guard([this] {
                for (const auto &token : d->batches.keys())
                    d->checkpoint(token, true);
            });
        });
        // verifying 还在等待摘要结果，committing 已登记改名意图。finish 会按阶段查找应校验的文件。
        auto pending = query(d->db, "SELECT * FROM items WHERE phase IN ('verifying','committing')");
        while (pending.next())
            d->finish(pending.value("origin").toString(), pending.record());
        return true;
    } catch (const std::exception &e) {
        if (error)
            *error = QString::fromUtf8(e.what());
        return false;
    }
}

#ifdef Q_OS_LINUX
// 目标和暂存文件并存时，通过私有库中记录的文件标识区分复制中的文件和外部同名文件。
int TransferService::State::startInboxCopy(
    const QSqlRecord &r, const QString &source, const QString &target, bool resumeCopy) {
    const auto flags = O_RDWR | O_APPEND | O_CLOEXEC | O_NOFOLLOW | (resumeCopy ? 0 : O_CREAT | O_EXCL);
    const int fd = ::open(QFile::encodeName(target).constData(), flags, 0600);
    if (fd < 0)
        return errno;
    auto close = qScopeGuard([fd] { ::close(fd); });
    const auto identity = fileKey(QFileInfo(target));
    // 文件标识不可靠或登记失败，只清理自己刚独占创建的目录项，不能将它误判成下次的重名冲突。
    auto rollback = qScopeGuard([&] {
        if (!resumeCopy && sameOutput(fd, target, false))
            QFile::remove(target);
    });
    if (identity.isEmpty() || !sameOutput(fd, target))
        return EOPNOTSUPP;
    if (resumeCopy && identity != r.value("file_key").toString())
        return EEXIST;
    const auto peer = r.value("origin").toString(), key = r.value("item").toString();
    const auto token = progressKey(peer, key);
    query(db, "UPDATE items SET target=?,file_key=?,local_state='copying' WHERE origin=? AND item=?",
        { target, identity, peer, key });
    rollback.dismiss();
    hashing.insert(token);
    auto *watch = new QFutureWatcher<int>(owner);
    QObject::connect(watch, &QFutureWatcher<int>::finished, owner, [=] {
        const auto code = watch->result();
        watch->deleteLater();
        hashing.remove(token);
        guard([&] {
            auto current = item(peer, key);
            if (current.value("phase") != "committing" || current.value("target") != target)
                return;
            const bool ours = trustedPath(target) && fileKey(QFileInfo(target)) == identity;
            if (resumeCopy && (code == EEXIST || !ours)) {
                // 目标已被替换或修改。不要清理它，重新分配编号。
                current.setValue("local_state", QString());
                publish(peer, current, source);
                return;
            }
            if (!ours || code == EEXIST || code == ESTALE) {
                receiverError(peer, current, "提交中的文件已丢失或被修改");
                return;
            }
            if (code || !trustedPath(source) || !QFile::remove(source)) {
                QFile::remove(target);
                receiverError(peer, current, commitError(code ? code : EIO));
                return;
            }
            publish(peer, current, target);
        });
    });
    watch->setFuture(QtConcurrent::run(copyInboxFile, fd, source, target,
        r.value("size").toLongLong(), r.value("hash").toByteArray()));
    close.dismiss(); // 文件描述符由后台任务关闭。
    return 0;
}
#endif

// SQLite 先保存目标路径。进程若在改名后中断，恢复时可从目标路径重新核对摘要。
InboxMove TransferService::State::moveToInbox(const QSqlRecord &r, const QString &source, const QString &name) {
    const QDir staging = QFileInfo(source).absoluteDir();
    const QString root = QFileInfo(staging.absolutePath()).absolutePath();
    if (!validId(staging.dirName()) || !trustedPath(source) || name.isEmpty()
        || name != QFileInfo(name).fileName()
        || first(db, "SELECT 1 FROM inbox_roots WHERE path=?", { root }).isEmpty())
        return { {}, QStringLiteral("收件路径已改变") };
#ifdef Q_OS_LINUX
    const auto target = r.value("target").toString();
    if (r.value("local_state") == "copying" && !target.isEmpty() && QFileInfo(target).absolutePath() == root
        && trustedPath(target) && QFileInfo(target).isFile() && !r.value("file_key").toString().isEmpty()
        && fileKey(QFileInfo(target)) == r.value("file_key").toString()) {
        const int code = startInboxCopy(r, source, target, true);
        if (!code)
            return { {}, {}, true };
        if (code != EEXIST && code != ENOENT)
            return { {}, commitError(code) };
    }
#endif
    for (int n = 0; n < 1000000; ++n) {
        const auto candidate = QDir(root).filePath(boundedName(name, n, true));
        if (QFileInfo::exists(candidate) || reparse(candidate))
            continue;
        query(db, "UPDATE items SET target=? WHERE origin=? AND item=?",
            { candidate, r.value("origin"), r.value("item") });
        int code = commitFile(source, candidate);
        if (!code)
            return { candidate, {} };
#ifdef Q_OS_LINUX
        // 部分共享存储只支持能覆盖目标的普通改名。仅在新收件的提交阶段启动独占复制。
        if (r.value("phase") == "committing" && (code == EINVAL || code == ENOSYS
                || code == EOPNOTSUPP || code == EXDEV || code == EPERM || code == EACCES)) {
            code = startInboxCopy(r, source, candidate, false);
            if (!code)
                return { {}, {}, true };
            if (code != EEXIST)
                return { {}, commitError(code) };
        }
        if (code == EEXIST)
            continue;
#endif
        // 检查和原子改名之间如果有人创建了同名文件，换一个编号重新尝试。
        if (!QFileInfo::exists(candidate) && !reparse(candidate))
            return { {}, commitError(code) };
    }
    return { {}, QStringLiteral("收件目录中的同名文件过多，请整理目录后重试") };
}

void TransferService::scanInbox(bool flattenLegacy, bool manual) {
    if (d->scanning) {
        d->scanRequested = true;
        d->organizeRequested |= flattenLegacy;
        return;
    }
    d->guard([&] {
        QList<InboxEntry> entries;
        // 旧版目录必须是已登记根目录的直接 UUID 子目录。永远不递归搜索任意外部目录。
        QSet<QString> roots;
        auto directories = query(d->db, "SELECT path FROM inbox_roots");
        while (directories.next())
            roots.insert(directories.value(0).toString());
        auto rows = query(d->db, "SELECT * FROM items WHERE origin!=? AND phase='received' AND kind!='text'",
            { d->id });
        while (rows.next()) {
            const QString path = rows.value("path").toString();
            const auto parent = QFileInfo(path).absoluteDir();
            const bool legacy = !roots.contains(parent.absolutePath());
            const QString root = QFileInfo(parent.absolutePath()).absolutePath();
            if (legacy && (!validId(parent.dirName()) || !roots.contains(root)))
                continue;
            QString target = rows.value("target").toString();
            if (!legacy || target.isEmpty() || QFileInfo(target).absolutePath() != root)
                target.clear();
            entries.append({rows.value("origin").toString(), rows.value("item").toString(),
                rows.value("name").toString(), path, target, rows.value("file_key").toString(),
                rows.value("local_state").toString(), rows.value("hash").toByteArray(),
                rows.value("size").toLongLong(), rows.value("modified").toLongLong(), legacy});
        }
        if (entries.isEmpty()) {
            if (manual)
                emit inboxChecked(flattenLegacy);
            return;
        }
        d->scanning = true;
        auto *watch = new QFutureWatcher<QList<InboxEntry>>(this);
        connect(watch, &QFutureWatcher<QList<InboxEntry>>::finished, this, [this, watch, flattenLegacy, manual] {
            watch->deleteLater();
            d->guard([&] {
                bool incomplete = false;
                const auto updates = watch->result();
                for (auto entry : updates) {
                    const auto row = d->item(entry.origin, entry.item);
                    if (row.value("phase") != "received")
                        continue; // 检查期间可能已经执行过清理。
                    const QString oldDir = QFileInfo(row.value("path").toString()).absolutePath();
                    const bool intact = entry.state == "received" || entry.state == "renamed";
                    if (flattenLegacy && entry.legacy && QFileInfo(entry.path).absolutePath() == oldDir) {
                        const QFileInfo file(entry.path);
                        if (!intact || fileKey(file) != entry.key || file.lastModified().toMSecsSinceEpoch() != entry.modified) {
                            incomplete = true;
                        } else {
                            const auto moved = d->moveToInbox(row, entry.path, file.fileName()).file;
                            if (moved.isEmpty()) {
                                incomplete = true;
                            } else {
#ifdef Q_OS_LINUX
                                if (!syncDirectory(QFileInfo(moved).absolutePath()) || !syncDirectory(oldDir)) {
                                    incomplete = true;
                                    continue; // 保留 target，下一次检查先复核改名后的记录。
                                }
#endif
                                entry.path = moved;
                                entry.key = fileKey(QFileInfo(moved));
                                entry.state = QFileInfo(moved).fileName() == entry.original ? "received" : "renamed";
                            }
                        }
                    }
                    query(d->db, "UPDATE items SET local_state=?,path=?,local_name=?,file_key=?,modified=?,"
                        "target=CASE WHEN ? THEN NULL ELSE target END WHERE origin=? AND item=?",
                        { entry.state, entry.path, QFileInfo(entry.path).fileName(), entry.key, entry.modified,
                            intact, entry.origin, entry.item });
                    if (entry.legacy && QFileInfo(entry.path).absolutePath() != oldDir && trustedPath(oldDir))
                        QDir().rmdir(oldDir);
                }
                if (incomplete)
                    emit problem("部分收件未能整理，请检查文件状态和目录权限");
                else if (manual)
                    emit inboxChecked(flattenLegacy);
                if (!updates.isEmpty())
                    d->change();
            });
            d->scanning = false;
            if (d->scanRequested) {
                const bool organize = d->organizeRequested;
                d->scanRequested = d->organizeRequested = false;
                scanInbox(organize);
            }
        });
        watch->setFuture(QtConcurrent::run(checkInbox, std::move(entries), flattenLegacy, manual && !flattenLegacy));
    });
}

// 发送按钮只把任务排入本机。入队成功后，后台分别为各收件人协商路径、投递并等待最终回执。
QString TransferService::enqueue(
    QStringList recipients, QString text, QStringList paths, QString *error, const QString &submissionId) {
    try {
        // 消息表的 (origin,msg) 唯一约束也是草稿的提交凭据。清空时间线仍保留该键。
        if (!submissionId.isEmpty()) {
            QString lookupError;
            if (draftSubmitted(submissionId, &lookupError))
                return submissionId;
            if (!lookupError.isEmpty())
                fail(lookupError);
        }
        // 固定这次发送的名单，同时剔除本机和空编号。以后修改组合不影响这些投递。
        recipients.removeDuplicates();
        recipients.removeAll(d->id);
        recipients.removeAll(QString());
        if (recipients.isEmpty() || recipients.size() > 256)
            fail("请选择 1 至 256 台收件设备");
        if (text.isEmpty() && paths.isEmpty())
            fail("请填写正文或选择附件");
        // 文本限额按实际编码字节计算。中文字符数和 UTF-8 字节数可能不同。
        if (text.toUtf8().size() > TextLimit)
            fail("文本超过 64 KiB，请保存为文本文件后发送");
        if (paths.size() > 64)
            fail("每条消息最多包含 64 个附件");
        const QString msg = submissionId.isEmpty() ? uuid() : submissionId;
        // 该事务包含消息、全部单项及每项的收件人。任一附件不可读时，前面插入的行也会回滚。
        Transaction transaction(d->db);
        query(d->db, "INSERT INTO messages(origin,msg,created,outgoing) VALUES(?,?,?,1)",
            { d->id, msg, now() });
        int position = 0;
        QStringList preparing;
        // 每个单项都有独立 item 编号。同一单项群发时共用源和摘要，各端点的进度分别写入 deliveries。
        auto insert = [&](QString kind, QString name, qint64 size, QByteArray hash, QString path,
                          QString body, qint64 mtime) {
            const auto itemId = uuid();
            query(d->db,
                "INSERT INTO items(origin,item,msg,kind,name,size,hash,path,body,modified,phase,position)"
                " VALUES(?,?,?,?,?,?,?,?,?,?,?,?)",
                { d->id, itemId, msg, kind, name, size, hash, path, body, mtime,
                    hash.isEmpty() ? "preparing" : "ready", position++ });
            for (const auto &peer : recipients)
                query(d->db, "INSERT INTO deliveries(origin,item,recipient,state) VALUES(?,?,?,'pending')",
                    { d->id, itemId, peer });
            // 把需要后台读文件的单项记在内存中。等入队事务提交，再启动工作线程。
            if (hash.isEmpty())
                preparing.append(itemId);
        };
        if (!text.isEmpty()) {
            auto bytes = text.toUtf8();
            insert("text", { }, bytes.size(), digest(bytes), { }, text, 0);
        }
        // 文件入队先记录绝对路径、长度及修改时间。读取整个文件计算摘要由 prepareSource 完成。
        for (const auto &path : paths) {
            const QFileInfo info(path);
            if (!info.isFile() || !info.isReadable())
                fail("无法读取附件 " + path);
            insert(fileKind(path), safeName(info.fileName()), info.size(), { }, info.absoluteFilePath(), { },
                info.lastModified().toMSecsSinceEpoch());
        }
        // 先提交任务，再启动摘要与调度。即使程序在此处退出，下次也能按原编号重新派发。
        transaction.commit();
        for (const auto &key : preparing)
            d->prepareSource(d->item(d->id, key));
        d->change();
        QTimer::singleShot(0, this, &TransferService::wake);
        return msg;
    } catch (const std::exception &e) {
        if (error)
            *error = QString::fromUtf8(e.what());
        return { };
    }
}

// 对刚入队或手工重试的文件计算 SHA-256。线程池只接收路径和期望长度，所有数据库读写留在引擎线程。
void TransferService::State::prepareSource(const QSqlRecord &r) {
    const QString key = r.value("item").toString();
    // 同一单项的所有收件人共用文件摘要。若另一个投递也请求检查，就等待已经启动的计算。
    if (hashing.contains(key))
        return;
    hashing.insert(key);
    const auto path = r.value("path").toString();
    const auto previousHash = r.value("hash").toByteArray();
    // 在开始读文件前取一次修改时间，回调时再比较，识别计算过程中发生的写入。
    const auto observedStamp = QFileInfo(path).lastModified().toMSecsSinceEpoch();
    const auto hashStart = perfTrace ? monotonicNs() : 0;
    // watch 归服务对象所有。工作线程完成后，finished 回调在 owner 的线程执行。
    auto *watch = new QFutureWatcher<FileDigest>(owner);
    QObject::connect(watch, &QFutureWatcher<FileDigest>::finished, owner,
        [this, watch, key, path, previousHash, observedStamp, hashStart] {
            auto result = watch->result();
            if (perfTrace)
                tracePerf("source-hash", key, {}, {{"wallMs", (monotonicNs() - hashStart) / 1e6},
                    {"ok", result.error.isEmpty()}});
            watch->deleteLater();
            hashing.remove(key);
            guard([&] {
                if (item(id, key).value("phase") == "forgotten")
                    return;
                // 重试时用新算的摘要与已声明的摘要比较。同一路径被另一份文件替换时不能沿用原任务继续发送。
                if (result.error.isEmpty() && !previousHash.isEmpty() && previousHash != result.bytes)
                    result.error = "源文件内容已经改变，请恢复原文件或新建发件";
                if (result.error.isEmpty()
                    && QFileInfo(path).lastModified().toMSecsSinceEpoch() != observedStamp)
                    result.error = "源文件在计算摘要期间发生变化，请重新选择";
                // 摘要、文件阶段和受影响收件人的失败状态一起入库。提交后调度器才可读取 ready 的任务。
                Transaction tx(db);
                // 已发过 OFFER 的任务固定原摘要；用户恢复相同内容、时间戳改变时可安全续发。
                query(db, "UPDATE items SET hash=?,modified=?,phase=?,reason=? WHERE origin=? AND item=?",
                    { previousHash.isEmpty() ? result.bytes : previousHash, observedStamp,
                        result.error.isEmpty() ? "ready" : "error", result.error, id, key });
                if (!result.error.isEmpty())
                    query(db,
                        "UPDATE deliveries SET state='failed',reason=? WHERE origin=? AND item=? AND state "
                        "IN ('pending','sending','waiting','failed')",
                        { result.error, id, key });
                tx.commit();
                change();
                schedule();
            });
        });
    // QtConcurrent 复制路径与长度交给线程池。回调通过 item 编号查询并更新这份本地记录。
    watch->setFuture(QtConcurrent::run(hashFile, r.value("path").toString(), r.value("size").toLongLong()));
}
// 定时器、邻居上线和新任务都会唤醒调度。可否投递取决于数据库中的状态和当前窗口。
void TransferService::State::schedule() {
    const auto timestamp = now();
    // 每小时检查一次超过重试期限的待收或未完成附件，清理这些附件占用的暂存空间。
    if (timestamp - lastSweep >= 3600000) {
        lastSweep = timestamp;
        guard([&] { clearDiscards(); });
        auto stale = query(db,
            "SELECT i.* FROM items i JOIN messages m ON i.origin=m.origin AND i.msg=m.msg "
            "WHERE m.outgoing=0 AND m.created<? AND i.phase IN ('receiving','ask')",
            { timestamp - RetryWindowMs });
        while (stale.next())
            receiverError(stale.value("origin").toString(), stale.record(), "暂存收件已超过七天，请新建消息");
    }
    // 发送正文需要源摘要已经就绪。取消只需任务编号，所以即使源文件已丢失，也能补发 CANCEL。
    auto q = query(db,
        "SELECT i.*,d.recipient,d.state,d.final_cancel,m.created FROM deliveries d JOIN items i"
        " ON i.origin=d.origin AND i.item=d.item JOIN messages m ON m.origin=i.origin AND m.msg=i.msg"
        " WHERE (d.state IN ('pending','sending','waiting') AND i.phase='ready') OR d.state='cancelling' "
        "ORDER BY m.seq,i.position");
    int invitations = 0;
    while (q.next()) {
        const auto r = q.record();
        const QString peer = r.value("recipient").toString(), itemId = r.value("item").toString();
        const auto key = progressKey(peer, itemId);
        const bool cancelling = r.value("state").toString() == "cancelling";
        // 超过七天后结束原编号的自动投递。待确认的取消记为已取消，其他在队列中的投递标为已过期。
        if (!r.value("final_cancel").toBool()
            && timestamp - r.value("created").toLongLong() > RetryWindowMs) {
            query(db,
                "UPDATE deliveries SET state=?,reason=?"
                " WHERE origin=? AND item=? AND recipient=?",
                { cancelling ? "cancelled" : "expired",
                    cancelling ? "已取消" : "已超过七天重试期，请新建消息", id, itemId, peer });
            windows.remove(key);
            contacted.remove(key);
            change();
            continue;
        }
        // 窗口仍在等待近期的写盘确认时继续等待。超过 12 秒无确认，丢弃旧窗口，重新询问对方。
        if (windows.contains(key)) {
            if (timestamp - windows.value(key).activeAt < 12000)
                continue;
            windows.remove(key);
        }
        // 同一投递间隔至少 3 秒才重邀。一轮最多发出 8 份邀请，把时间留给其他网络事件。
        if (timestamp - contacted.value(key) < 3000 || invitations >= 8)
            continue;
        // 重连与丢回执一律从原 OFFER 开始。只有接收端能决定可信续传位置。
        contacted[key] = timestamp;
        if (cancelling) {
            ++invitations;
            auto frame = header("CANCEL", r);
            frame.insert(QStringLiteral("terminal"), r.value("final_cancel").toBool());
            frame.insert(QStringLiteral("attempt"), setting("attempt/" + key));
            emit owner->outgoing(peer, frame);
            continue;
        }
        // OFFER 先声明单项和摘要。接收方可以在接收正文之前按完整大小判断是否接单。
        auto out = header("OFFER", r);
        out.insert(QStringLiteral("hash"), r.value("hash").toByteArray());
        out.insert(QStringLiteral("name"), r.value("name").toString());
        out.insert(QStringLiteral("position"), r.value("position").toInt());
        // 手工重试产生新的 attempt。定时重发同一邀请时复用它，接收方可以区分这两种情况。
        const auto attempt = setting("attempt/" + key);
        if (!attempt.isEmpty())
            out.insert(QStringLiteral("attempt"), attempt);
        ++invitations;
        emit owner->outgoing(peer, out);
    }
    // 收件端强删时，即使发件人暂停了原任务，也可经独立控制流请求它停止向本机投递。
    auto stops = query(db, "SELECT origin,msg,notify FROM deleted_messages WHERE notify IS NOT NULL");
    int notifications = 0;
    while (stops.next() && notifications < 8) {
        const auto peer = stops.value(0).toString(), token = stops.value(2).toString();
        if (timestamp - contacted.value(token) < 3000)
            continue;
        contacted[token] = timestamp;
        ++notifications;
        emit owner->outgoing(peer,
            QCborMap { { "op", "STOP_MESSAGE" }, { "msg", stops.value(1).toString() }, { "item", token },
                { "kind", "text" }, { "size", 0 } });
    }
}

// RESUME 中的 at 是对端已持久化的连续字节数。由 at 到窗口上限之间的空间决定还可以读多少源数据。
void TransferService::State::sendWindow(const QString &peer, const QSqlRecord &r, qint64 at) {
    const QString itemId = r.value("item").toString();
    const auto key = progressKey(peer, itemId);
    const auto size = r.value("size").toLongLong();
    // 先校验确认位置落在文件内。零字节文件的 at 和 size 同为零，稍后直接走 FINISH。
    if (at < 0 || at > size)
        return;
    // 最多同时维护两份活跃投递。其余单项仍在发件箱，下一次邀请可以重新获得发送机会。
    if (!windows.contains(key) && windows.size() >= 2)
        return;
    auto &window = windows[key];
    // 新建窗口从接收端报告的断点起步。恢复后发送方数据库中的展示进度可能落后，以这次回复为准。
    if (!window.activeAt) {
        window.high = at;
        window.sampledPrefix = at;
        window.lastMarker = at;
        window.sampleAt = now();
        if (perfTrace)
            window.openedNs = monotonicNs();
    }
    // 只采纳本窗口新推进的累计确认。重复或倒退的 ACK 不会续期窗口，真正断线后的 OFFER 会从磁盘断点重建。
    if (at > window.high || at <= window.acknowledged)
        return;
    window.acknowledged = at;
    if (perfTrace)
        ++window.acknowledgements;
    // 从 high 继续读。at 与 high 之间的数据已经发出，这次回复只为窗口腾出新的空间。
    auto start = window.high;
    window.activeAt = now();
    const auto duration = window.activeAt - window.sampleAt;
    const auto advanced = at - window.sampledPrefix;
    // 确认数量累计到 1 MiB 或间隔达到 250 ms 后采样，短时的一两个回包不必每次都调整窗口。
    if (duration > 0 && advanced > 0 && (advanced >= 4 * BlockBytes || duration >= 250)) {
        const auto bytesPerSecond = advanced * 1000 / duration;
        // 用吞吐量的八分之一估算 125 ms 可确认的字节数，再换算成整块，限制在 1 到 16 块。
        const auto blocks = qBound<qint64>(1, bytesPerSecond / (8 * BlockBytes), MaxBatchBytes / BlockBytes);
        window.batchBytes = blocks * BlockBytes;
        window.sampledPrefix = at;
        window.sampleAt = window.activeAt;
    }
    // 发送端的进度用于展示；权威前缀在收件端已落盘。合并本机 UI 进度事务，不影响恢复点。
    if (window.activeAt - window.savedAt >= 200 || at == size) {
        query(db,
            "UPDATE deliveries SET state='sending',confirmed=?,reason='' WHERE origin=? AND item=? AND "
            "recipient=?",
            { at, id, itemId, peer });
        window.savedAt = window.activeAt;
        change();
    }
    // 最后一个前缀确认只代表数据齐全。发 FINISH 请终端复算摘要并提交文件，收到 RECEIPT 才算送达。
    if (at == size) {
        if (perfTrace)
            tracePerf("send-window", itemId, peer, {{"bytesSent", window.sentBytes},
                {"acks", window.acknowledgements}, {"maxOutstanding", window.maxOutstanding},
                {"wallMs", (monotonicNs() - window.openedNs) / 1e6}});
        emit owner->outgoing(peer, header("FINISH", r));
        return;
    }
    // 快链路允许两批在途。第一批的落盘确认返回时，第二批可以已在路上，两个并发文件最多合计 16 MiB。
    // 慢链路每次只投一批，让限速、暂停或改路尽快生效。
    const auto batchBytes = window.batchBytes;
    const bool pipelined = batchBytes >= 8 * BlockBytes;
    const auto outstanding = pipelined ? 2 * batchBytes : batchBytes;
    const auto limit = at + qMin(outstanding, size - at);
    if (start >= limit)
        return;
    const bool text = r.value("kind").toString() == "text";
    QByteArray body;
    QString error;
    // 文本已持久化在本机数据库，可重新编码读取。附件从入队时登记的源文件分段读取。
    if (text) {
        body = r.value("body").toString().toUtf8();
    } else {
        if (!window.source)
            window.source = QSharedPointer<QFile>::create(r.value("path").toString());
        // 每次扩大窗口前检查源文件长度和修改时间。发现变化时将这台收件人的投递标为失败，记下原因。
        const QFileInfo info(window.source->fileName());
        if (!info.isFile() || info.size() != size
            || info.lastModified().toMSecsSinceEpoch() != r.value("modified").toLongLong())
            error = "源文件已改变或移走，请恢复原文件或新建发件";
        else if ((!window.source->isOpen() && !window.source->open(QIODevice::ReadOnly))
            || (window.source->pos() != start && !window.source->seek(start)))
            error = window.source->errorString();
    }
    // 局部共享引用让这次读取期间文件句柄有效。每发一块再检查窗口是否仍在，以响应取消等状态变化。
    const auto source = window.source;
    while (error.isEmpty() && start < limit) {
        // outgoing 可同步进入其他槽。若暂停移除了窗口，或槽已按新 ACK 推进 high，由接手的窗口继续发送。
        auto current = windows.find(key);
        if (current == windows.end() || current->high != start)
            break;
        const qint64 n = qMin(BlockBytes, limit - start);
        auto bytes = text ? body.mid(start, n) : source->read(n);
        // 读到的长度必须与本块声明一致。短读会留下偏移空洞，因此停止这次投递。
        if (bytes.size() != n) {
            error = "读取源文件时长度改变，请重新选择附件";
            break;
        }
        auto frame = header("DATA", r);
        // DATA 携带本块起点。先写入 at，再增加 start，下一块正好从本块末尾开始。
        frame.insert(QStringLiteral("at"), start);
        frame.insert(QStringLiteral("data"), bytes);
        start += n;
        // 自上次标记起每满一批请对端提交。流水线补充的是在途空间，短补发自身的末尾无需额外刷盘。
        const bool mark = pipelined ? (start - current->lastMarker >= batchBytes || start == size) : start == limit;
        if (mark)
            current->lastMarker = start;
        frame.insert(QStringLiteral("checkpoint"), mark);
        current->high = start;
        if (perfTrace) {
            current->sentBytes += n;
            current->maxOutstanding = qMax(current->maxOutstanding, start - at);
        }
        emit owner->outgoing(peer, frame, n);
    }
    // 读取错误只更新当前收件人的投递。移除窗口后，用户可恢复原文件再重试。
    if (!error.isEmpty()) {
        query(db, "UPDATE deliveries SET state='failed',reason=? WHERE origin=? AND item=? AND recipient=?",
            { error, id, itemId, peer });
        windows.remove(key);
        contacted.remove(key);
        change();
    }
}

// 收件侧先按“认证来源 + 单项编号”查重，再决定回复原断点、等待确认，或分配新的落盘路径。
void TransferService::State::offer(const QString &peer, const QCborMap &f) {
    const auto itemId = f.value("item").toString(), msg = f.value("msg").toString();
    const auto kind = f.value("kind").toString();
    const auto size = f.value("size").toInteger(-1);
    const auto hash = f.value("hash").toByteArray();
    const auto position = f.value("position").toInteger(-1);
    // SHA-256 固定为 32 字节。位置 0 到 64 可容纳一条正文和 64 份附件。
    if (hash.size() != 32 || position < 0 || position > 64 || f.value("name").toString().size() > 512
        || !QStringList { "text", "image", "audio", "video", "file" }.contains(kind) || size < 0
        || (kind == "text" && size > TextLimit))
        return;
    auto r = item(peer, itemId);
    const auto phase = r.value("phase").toString();
    const bool published
        = phase == "received" || phase == "removing" || phase == "removed" || phase == "committing";
    const auto prior = first(db, "SELECT * FROM cancelled_items WHERE origin=? AND item=?", { peer, itemId });
    const bool erased = !first(db,
        "SELECT 1 FROM deleted_messages WHERE origin=? AND msg=? UNION ALL "
        "SELECT 1 FROM revoked_messages WHERE origin=? AND msg=? LIMIT 1", { peer, msg, peer, msg }).isEmpty();
    if (!published && (erased || !prior.isEmpty())) {
        if (!prior.isEmpty()
            && (prior.value("msg") != msg || prior.value("kind") != kind || prior.value("size") != size))
            return;
        const auto attempt = f.value("attempt").toString();
        if (erased || prior.value("terminal").toBool() || !validId(attempt)
            || prior.value("attempt") == attempt) {
            // 老版接收标准 REJECT 并停止发送，新版额外识别取消与不可重试标记。
            emit owner->outgoing(peer,
                QCborMap { { "op", "REJECT" }, { "msg", msg }, { "item", itemId }, { "kind", kind },
                    { "size", size }, { "cancelled", true },
                    { "terminal", erased || prior.value("terminal").toBool() },
                    { "reason", QStringLiteral("此项已取消") } });
            return;
        }
        query(db, "DELETE FROM cancelled_items WHERE origin=? AND item=?", { peer, itemId });
    }
    if (!r.isEmpty()) {
        // 同一编号重试时要对应同一消息、类型、长度和摘要，避免把原临时文件接到另一份内容上。
        if (r.value("msg") != msg || r.value("kind") != kind || r.value("size") != size
            || r.value("hash").toByteArray() != hash) {
            reply(peer, "REJECT", r, "同一传输编号的内容声明已改变");
            return;
        }
        const auto attempt = f.value("attempt").toString(),
                   settingKey = "last-attempt/" + progressKey(peer, itemId);
        if ((phase == "rejected" || phase == "cancelled") && validId(attempt)
            && setting(settingKey) != attempt) {
            // 只有发送端手工发起的新重试能重新接单，常规定时重邀只重放原结果。
            Transaction tx(db);
            // 新尝试编号与前缀归零一起提交。同一个 attempt 再次到达时不会把已继续接收的任务重置。
            putSetting(settingKey, attempt);
            // 真正的新尝试使用此刻的收件目录和新暂存名。断线续传和已送达项仍沿用原路径。
            const auto path = kind == "text" ? r.value("path").toString()
                : attachmentPath(inboxPath, safeName(r.value("name").toString()));
            query(db, "UPDATE items SET phase='ask',prefix=0,reason='',path=?,target=NULL,local_state=NULL,"
                      "local_name=NULL,file_key=NULL WHERE origin=? AND item=?", { path, peer, itemId });
            query(db, "DELETE FROM hidden_messages WHERE origin=? AND msg=?", { peer, msg });
            tx.commit();
            r = item(peer, itemId);
            if (kind == "text" || owner->autoAccept(peer))
                admit(r);
            else
                reply(peer, "WAIT", r, "等待对方确认收件");
            change();
        } else
            resume(peer, r);
        return;
    }
    // 限制单个来源同时占用的待确认和接收条目，已经落盘的历史记录不计入这个数量。
    const auto count
        = first(db, "SELECT COUNT(*) FROM items WHERE origin=? AND phase IN ('ask','receiving')", { peer })
              .value(0)
              .toInt();
    if (count >= 1024)
        return;
    QString path;
    // 文本也走分块、校验和回执流程。临时文件位于资料目录，提交成功后正文转入 SQLite。
    if (kind == "text") {
        const QString privateRoot = QFileInfo(db.databaseName()).absolutePath();
        path = QDir(privateRoot).filePath("TextParts/" + uuid() + "/text");
    } else {
        // 未完成的附件沿用独立暂存目录。通过校验后才在收件根目录选择不冲突的最终名。
        path = attachmentPath(inboxPath, safeName(f.value("name").toString()));
    }
    Transaction tx(db);
    // 同一消息的后续附件可能晚到；为它恢复会话入口及收件确认入口。
    query(db, "DELETE FROM hidden_messages WHERE origin=? AND msg=?", { peer, msg });
    // 同一条消息的正文和附件可以分批到达。复用已有的消息行，每个新单项只插入一次。
    query(db, "INSERT OR IGNORE INTO messages(origin,msg,created,outgoing) VALUES(?,?,?,0)",
        { peer, msg, now() });
    query(db,
        "INSERT INTO items(origin,item,msg,kind,name,size,hash,path,phase,position)"
        " VALUES(?,?,?,?,?,?,?,?,'ask',?)",
        { peer, itemId, msg, kind, safeName(f.value("name").toString()), size, hash, path, position });
    // 先记下单项及最终内部路径，再返回 WAIT 或接单，重连时可以找到原决定。
    tx.commit();
    r = item(peer, itemId);
    if (kind == "text" || owner->autoAccept(peer))
        admit(r);
    else
        reply(peer, "WAIT", r, "等待对方确认收件");
    change();
}

void TransferService::State::receiverError(
    const QString &peer, const QSqlRecord &r, const QString &reason, const QString &operation) {
    // 拒收、空间不足或确认取消都终止这批未提交的数据。先释放内存与句柄，再清理其暂存文件。
    const auto token = progressKey(peer, r.value("item").toString());
    takeBatch(token);
    receiveStats.remove(token);
    sinks.remove(token);
    // 把拒收的原因存下来。后续重复 OFFER 可以直接回答，手工发起的新 attempt 才会重新接单。
    query(db, "UPDATE items SET phase='rejected',reason=? WHERE origin=? AND item=?",
        { reason, peer, r.value("item") });
    const QString temp
        = QDir(QFileInfo(r.value("path").toString()).absolutePath()).filePath(".incoming-part");
    if (trustedPath(temp)) {
        QFile::remove(temp);
        if (validId(QFileInfo(temp).absoluteDir().dirName()))
            QDir().rmdir(QFileInfo(temp).absolutePath());
    }
    reply(peer, operation, r, reason);
    change();
}

void TransferService::State::admit(const QSqlRecord &r) {
    const auto peer = r.value("origin").toString();
    const QString final = r.value("path").toString();
    const auto dir = QFileInfo(final).absolutePath();
    const auto size = r.value("size").toLongLong();
    // SUM(size) 统计在办任务占用的完整配额，SUM(size-prefix) 统计这些任务还需要写入磁盘的字节数。
    const auto reserved = first(db,
        "SELECT COALESCE(SUM(size),0),COALESCE(SUM(size-prefix),0)"
        " FROM items WHERE phase IN ('receiving','verifying','committing')");
    // 把已有预留量与 quota - size 比较，既涵盖超大单项，也避免先相加造成整数溢出。
    if (quota > 0 && (size > quota || reserved.value(0).toLongLong() > quota - size)) {
        receiverError(peer, r, "暂存配额不足，请调高配额后重新发送");
        return;
    }
    if (!trustedPath(final) || !QDir().mkpath(dir)) {
        receiverError(peer, r, "无法创建安全收件目录");
        return;
    }
    // 在最终文件所在卷查询剩余空间。其他在办任务尚未写入的部分也要保留位置。
    const auto available = QStorageInfo(dir).bytesAvailable();
    if (available >= 0 && (size > available || reserved.value(1).toLongLong() > available - size)) {
        receiverError(peer, r, "收件磁盘空间不足");
        return;
    }
    // 暂存文件与最终文件共用本机分配的目录，之后提交时可以直接同卷改名。
    const auto stage = QDir(dir).filePath(".incoming-part");
    QFile file(stage);
    if (!trustedPath(stage) || !file.open(QIODevice::ReadWrite)) {
        receiverError(peer, r, "无法创建收件暂存文件");
        return;
    }
#ifdef Q_OS_LINUX
    // 同时提交 UUID 子目录和其中的暂存名，再允许发送方从断点续传。
    if (!syncDirectory(dir) || !syncDirectory(QFileInfo(dir).absolutePath())) {
        receiverError(peer, r, "无法同步收件目录，请检查文件系统和目录权限");
        return;
    }
#endif
    query(db, "UPDATE items SET phase='receiving',reason='' WHERE origin=? AND item=?",
        { peer, r.value("item") });
    // 按刚写入的接收状态再次查询，让新传输和断线恢复都通过 resume 返回同一种前缀确认。
    resume(peer, item(peer, r.value("item").toString()));
    change();
}

// 重新协商时核对磁盘文件和数据库前缀。已结束、待批准或仍在校验的任务分别回答原状态。
void TransferService::State::resume(const QString &peer, QSqlRecord r) {
    // 重邀只承认 SQLite 中的断点。上个窗口尚未提交的内存尾部交给发送端重传。
    const auto token = progressKey(peer, r.value("item").toString());
    takeBatch(token);
    sinks.remove(token);
    const auto phase = r.value("phase").toString();
    // 即使用户后来清除了已收文件，原来的送达记录仍有效。重放回执即可结束发送方重试。
    if (phase == "received" || phase == "removing" || phase == "removed") {
        reply(peer, "RECEIPT", r);
        return;
    }
    if (phase == "cancelled" || phase == "discarding") {
        reply(peer, "CANCELLED", r, r.value("reason").toString());
        return;
    }
    if (phase == "rejected") {
        reply(peer, "REJECT", r, r.value("reason").toString());
        return;
    }
    if (phase == "ask") {
        reply(peer, "WAIT", r, "等待对方确认收件");
        return;
    }
    // 上次 Linux 改名成功但目录未同步时，保留 committing。修复磁盘后，重邀可继续同一次提交。
#ifdef Q_OS_LINUX
    if (phase == "committing" && !r.value("reason").toString().isEmpty()) {
        const auto dir = QFileInfo(r.value("path").toString()).absolutePath();
        if (syncDirectory(dir))
            finish(peer, r);
        else
            reply(peer, "WAIT", r, r.value("reason").toString());
        return;
    }
#endif
    // 全文件摘要可能仍在后台计算。回复 WAIT，让正在进行的校验完成。
    if (phase == "verifying" || phase == "committing") {
        reply(peer, "WAIT", r, "对方正在校验并保存");
        return;
    }
    const QString stage
        = QDir(QFileInfo(r.value("path").toString()).absolutePath()).filePath(".incoming-part");
    QFile f(stage);
    if (!trustedPath(stage) || !f.open(QIODevice::ReadWrite)) {
        receiverError(peer, r, "无法读取原断点");
        return;
    }
    qint64 prefix = r.value("prefix").toLongLong();
    // SQL 前缀只在刷盘成功后增长；实际文件缩短时从零开始，避免认可缺失字节。
    if (f.size() < prefix)
        prefix = 0;
    // 若上次刷盘后、登记断点前退出，文件会长于已确认前缀。截去未登记的尾部，刷盘后再续传。
    if (f.size() != prefix && (!f.resize(prefix) || !durableFlush(f))) {
        receiverError(peer, r, "无法修复收件断点");
        return;
    }
    // 文件短于记录时也要把修正后的断点写回 SQLite，最后才通知对端使用新位置。
    if (prefix != r.value("prefix").toLongLong()) {
        query(db, "UPDATE items SET prefix=? WHERE origin=? AND item=?", { prefix, peer, r.value("item") });
        r.setValue("prefix", prefix);
    }
    reply(peer, "RESUME", r);
}

// FINISH 可能在重连后重复抵达。只有连续前缀达到总长，或存在待恢复的校验/提交，才进入最终检查。
void TransferService::State::finish(const QString &peer, QSqlRecord r) {
    const auto key = r.value("item").toString();
    const auto phase = r.value("phase").toString();
    if (phase == "received" || phase == "removing" || phase == "removed") {
        reply(peer, "RECEIPT", r);
        return;
    }
    // 收到过早的 FINISH 时重新报告本地阶段或断点，发送方可以把缺口补齐。
    if (phase != "committing" && phase != "verifying"
        && (phase != "receiving" || r.value("prefix") != r.value("size"))) {
        resume(peer, r);
        return;
    }
    const auto token = progressKey(peer, key);
    // 已有同一来源和编号的摘要任务时，让现有任务负责本轮提交和回执。
    if (hashing.contains(token))
        return;
    if (perfTrace) {
        const auto stat = receiveStats.take(token);
        tracePerf("receive-checkpoints", key, peer, {{"bytes", stat.bytes}, {"count", stat.count},
            {"timerCount", stat.timerCount}, {"maxBatch", stat.maxBytes}, {"fileMs", stat.fileNs / 1e6},
            {"sqlMs", stat.sqlNs / 1e6}});
    }
    // 释放暂存文件写句柄后再交给后台读取，后续同卷改名也能取得文件。
    sinks.remove(token);
    const QString final = r.value("path").toString();
    const QString stage = QDir(QFileInfo(final).absolutePath()).filePath(".incoming-part");
    // 若上次在改名与 SQLite 提交之间退出，须重新校验已经改名的内容。
    const auto target = r.value("target").toString();
    const QString candidate = phase == "committing" && !QFileInfo::exists(stage)
        ? (target.isEmpty() ? final : target) : stage;
    if (!trustedPath(candidate)) {
        receiverError(peer, r, "收件路径已改变");
        return;
    }
    // 先登记校验阶段。进程若在后台读取中退出，open 会重新调用 finish 计算整份摘要。
    if (phase != "committing")
        query(db, "UPDATE items SET phase='verifying' WHERE origin=? AND item=?", { peer, key });
    hashing.insert(token);
    auto *watch = new QFutureWatcher<FileDigest>(owner);
    const auto verifyStart = perfTrace ? monotonicNs() : 0;
    QObject::connect(watch, &QFutureWatcher<FileDigest>::finished, owner, [this, watch, peer, key, token, verifyStart, candidate] {
        const auto result = watch->result();
        if (perfTrace)
            tracePerf("receive-verify", key, peer, {{"wallMs", (monotonicNs() - verifyStart) / 1e6},
                {"ok", result.error.isEmpty()}});
        watch->deleteLater();
        hashing.remove(token);
        guard([&] {
            // 文件读取期间用户可能取消收件。回到引擎线程后重读状态，只有仍待校验/提交的结果可以生效。
            auto current = item(peer, key);
            if (current.value("phase") == "discarding") {
                discardPart(current);
                return;
            }
            if (!QStringList { "verifying", "committing" }.contains(current.value("phase").toString()))
                return;
            // 长度、媒体类型、读取错误由 inspectIncoming 报告。另将实算摘要与原 OFFER 固定的摘要逐字节比较。
            if (!result.error.isEmpty() || result.bytes != current.value("hash").toByteArray()) {
                receiverError(peer, current,
                    result.error.isEmpty() ? "收件 SHA-256 不符，请核对源文件并重发" : result.error);
                return;
            }
            // 先登记提交意图，再同卷改名。崩溃后以稳定内部目标名补完收件事务。
            query(db, "UPDATE items SET phase='committing' WHERE origin=? AND item=?", { peer, key });
            current.setValue("phase", "committing");
            publish(peer, current, candidate);
        });
    });
    // 工作线程得到的是候选文件路径、大小、类别和名称的副本，无需访问 SQLite 或网络连接。
    watch->setFuture(QtConcurrent::run(inspectIncoming, candidate, r.value("size").toLongLong(),
        r.value("kind").toString(), r.value("name").toString()));
}

// 全文件校验完成后发布最终文件。进入此函数前数据库已记下 committing，以便从改名的任一侧恢复。
void TransferService::State::publish(const QString &peer, const QSqlRecord &r, const QString &verified) {
    QString final = r.value("path").toString();
    const auto kind = r.value("kind").toString();
    const QString dir = QFileInfo(final).absolutePath(), stage = QDir(dir).filePath(".incoming-part");
    if (!trustedPath(stage) || !trustedPath(final)) {
        receiverError(peer, r, "收件路径已改变");
        return;
    }
    // 只提交本次实际核验过的文件。暂存件在核验期间消失时，不接管同名或等长的其他文件。
    if (verified == stage) {
        if (kind != "text") {
            const auto moved = moveToInbox(r, stage, QFileInfo(final).fileName());
            if (moved.pending)
                return;
            if (moved.file.isEmpty()) {
                receiverError(peer, r, moved.error);
                return;
            }
            final = moved.file;
        } else if (const int code = commitFile(stage, final)) {
            receiverError(peer, r, commitError(code));
            return;
        }
    } else {
        final = verified;
    }
    const QFileInfo saved(final);
    if (!trustedPath(final) || !saved.isFile() || saved.size() != r.value("size").toLongLong()) {
        // 恢复时若已经改名，最终文件应当仍在，且长度与刚校验过的候选文件一致。
        receiverError(peer, r, "提交中的文件已丢失或被修改");
        return;
    }
#ifdef Q_OS_LINUX
    if (!syncDirectory(saved.absolutePath()) || (dir != saved.absolutePath() && !syncDirectory(dir))) {
        const QString reason = QStringLiteral("无法持久化收件文件名，请检查文件系统和目录权限");
        query(db, "UPDATE items SET reason=? WHERE origin=? AND item=?", { reason, peer, r.value("item") });
        reply(peer, "WAIT", r, reason);
        change();
        return;
    }
#endif
    QString body;
    // 通过 UTF-8 检查的文本随收件状态一起入库。附件的内容留在刚提交的文件中。
    if (kind == "text") {
        QFile file(final);
        if (!file.open(QIODevice::ReadOnly) || file.size() > TextLimit) {
            receiverError(peer, r, "无法读取已收文本");
            return;
        }
        const auto bytes = file.readAll();
        if (!bytes.isValidUtf8()) {
            receiverError(peer, r, "文本不是有效的 UTF-8 编码");
            return;
        }
        body = QString::fromUtf8(bytes);
    }
    // 收件状态和可展示的文本同条语句提交；重复 FINISH/OFFER 直接重放这份回执。
    query(db,
        "UPDATE items SET phase='received',prefix=size,path=?,target=NULL,local_name=?,local_state=?,"
        "file_key=?,modified=?,body=CASE WHEN EXISTS(SELECT 1 FROM deleted_messages "
        "m "
        "WHERE m.origin=items.origin AND m.msg=items.msg) THEN NULL ELSE ? END,reason='' WHERE origin=? AND "
        "item=?",
        { final, saved.fileName(), saved.fileName() == r.value("name").toString() ? "received" : "renamed",
            kind == "text" ? QString() : fileKey(saved), saved.lastModified().toMSecsSinceEpoch(),
            body, peer, r.value("item") });
    // 正文已存入数据库后即可移除文本暂存副本。附件的最终路径保留给文件预览和导出。
    if (kind == "text")
        QFile::remove(final);
    if (validId(QDir(dir).dirName()))
        QDir().rmdir(dir);
    // 此时文件与收件状态均已提交，才能发最终回执。若这帧丢失，下次查到 received 后会再发一次。
    reply(peer, "RECEIPT", r);
    change();
}
// 接收窗口的提交点。此处从未确认缓冲中取出连续数据，依次完成文件刷盘、登记前缀、发送进度确认。
void TransferService::State::checkpoint(const QString &token, bool byTimer) {
    if (!batches.contains(token))
        return;
    // 取出已凑成一批的连续数据，由局部变量持有，并更新全局缓冲计数。此刻数据库里的 prefix 仍是旧值。
    auto batch = takeBatch(token);
    auto r = item(batch.peer, batch.item);
    // 定时刷盘触发前，任务可能已经取消。只有仍处于 receiving 的单项允许继续写文件。
    if (r.value("phase").toString() != "receiving")
        return;
    const auto prefix = r.value("prefix").toLongLong();
    // 复用已打开的暂存文件。首次打开或缓存淘汰后按数据库内的稳定路径重新取得句柄。
    auto *file = sinks.object(token);
    if (!file) {
        auto next = std::make_unique<QFile>(
            QDir(QFileInfo(r.value("path").toString()).absolutePath()).filePath(".incoming-part"));
        if (!trustedPath(next->fileName()) || !next->open(QIODevice::ReadWrite)) {
            receiverError(batch.peer, r, "无法打开收件暂存文件");
            return;
        }
        file = next.get();
        // QCache 接管 QFile 的所有权。淘汰句柄、取消或提交时由缓存关闭文件。
        sinks.insert(token, next.release());
    }
    // 写指针必须落在已确认前缀末尾。写满本批并刷盘成功后，后面的事务才能推进断点。
    const auto fileStart = perfTrace ? monotonicNs() : 0;
    if (file->size() < prefix || (file->pos() != prefix && !file->seek(prefix))
        || file->write(batch.bytes) != batch.bytes.size() || !durableFlush(*file)) {
        receiverError(batch.peer, r, "收件文件写入失败，请检查磁盘空间");
        return;
    }
    // 将本批已落盘的字节数加到旧前缀，所得偏移就是下一帧 RESUME 的 at。
    const qint64 next = prefix + batch.bytes.size();
    // 一个窗口共用一次刷盘和一次断点事务。未提交窗口崩溃时由原发送端重传。
    const auto sqlStart = perfTrace ? monotonicNs() : 0;
    query(db, "UPDATE items SET prefix=? WHERE origin=? AND item=?", { next, batch.peer, batch.item });
    if (perfTrace) {
        auto &stat = receiveStats[token];
        stat.sqlNs += monotonicNs() - sqlStart;
        stat.fileNs += sqlStart - fileStart;
        stat.bytes += batch.bytes.size();
        stat.maxBytes = qMax<qint64>(stat.maxBytes, batch.bytes.size());
        ++stat.count;
        if (byTimer)
            ++stat.timerCount;
    }
    // 数据库提交成功后，用同一数值填写回复。若落盘后、提交前退出，resume 会截去多出的尾部。
    r.setValue("prefix", next);
    reply(batch.peer, "RESUME", r);
    change();
}

// receive 已知最终对端的身份。正文帧查这个来源的收件记录，反向确认帧则查本机发往该端点的投递。
void TransferService::State::handle(const QString &peer, const QCborMap &f) {
    const auto op = f.value("op").toString(), key = f.value("item").toString(),
               msg = f.value("msg").toString();
    // 在接触数据库或文件前检查 msg、item 和 64 位大小。放弃缺少必需字段的帧。
    if (peer.isEmpty() || peer == id || !validId(key) || !validId(msg) || !f.value("size").isInteger()
        || f.value("size").toInteger() < 0)
        return;
    if (op == "OFFER") {
        offer(peer, f);
        return;
    }
    if (op == "STOP_MESSAGE" || op == "STOP_ACK") {
        if (f.value("kind").toString() != "text" || f.value("size").toInteger() != 0)
            return;
        if (op == "STOP_ACK") {
            query(db, "UPDATE deleted_messages SET notify=NULL WHERE origin=? AND msg=? AND notify=?",
                { peer, msg, key });
            contacted.remove(key);
        } else {
            // 已认证收件端只可终止原名单中本机发给它的投递；其他群发成员继续。
            Transaction tx(db);
            stopDeliveries(msg, peer);
            tx.commit();
            auto ack = f;
            ack.insert(QStringLiteral("op"), QStringLiteral("STOP_ACK"));
            emit owner->outgoing(peer, ack);
            change();
        }
        return;
    }
    if (op == "DATA" || op == "FINISH" || op == "CANCEL") {
        auto r = item(peer, key);
        // 用建单时的消息编号、种类和总长核对后续 DATA、FINISH、CANCEL，保持整份传输的声明一致。
        if (!r.isEmpty()
            && (r.value("msg") != msg || r.value("kind") != f.value("kind").toString()
                || r.value("size").toLongLong() != f.value("size").toInteger()))
            return;
        const auto phase = r.value("phase").toString();
        if (op == "CANCEL") {
            // 若文件已进入最终提交或早已送达，取消与回执发生交错时，以接收端已有的提交结果为准。
            if (phase == "received" || phase == "committing" || phase == "removing" || phase == "removed") {
                finish(peer, r);
                return;
            }
            const auto kind = f.value("kind").toString();
            if (!QStringList { "text", "image", "audio", "video", "file" }.contains(kind))
                return;
            // CANCEL 可先于原 OFFER。将决定持久化后才确认，迟到的邀请不能重建已取消的收件。
            Transaction tx(db);
            auto recorded = query(db,
                "INSERT INTO cancelled_items VALUES(?,?,?,?,?,?,?) ON CONFLICT(origin,item) DO UPDATE "
                "SET attempt=excluded.attempt,terminal=MAX(terminal,excluded.terminal) "
                "WHERE msg=excluded.msg AND kind=excluded.kind AND size=excluded.size",
                { peer, key, msg, kind, f.value("size").toInteger(), f.value("attempt").toString(),
                    f.value("terminal").toBool() });
            if (!recorded.numRowsAffected())
                return;
            if (!r.isEmpty())
                query(db,
                    "UPDATE items SET phase='discarding', reason='发送端已取消' WHERE origin=? AND item=?",
                    { peer, key });
            tx.commit();
            if (!r.isEmpty())
                discardPart(r);
            emit owner->outgoing(peer,
                QCborMap { { "op", "CANCELLED" }, { "item", key }, { "msg", msg }, { "kind", kind },
                    { "size", f.value("size") } });
            change();
            return;
        }
        if (r.isEmpty())
            return;
        if (op == "FINISH") {
            finish(peer, r);
            return;
        }
        // 在等待用户确认、已经拒收等阶段到达的数据，按现状回复。只有 receiving 接受新的正文块。
        if (phase != "receiving") {
            resume(peer, r);
            return;
        }
        const auto offset = f.value("at").toInteger(-1), prefix = r.value("prefix").toLongLong();
        const auto token = progressKey(peer, key);
        const auto pending = batches.constFind(token);
        // 下一块须紧接“已落盘前缀 + 缓冲中的连续字节”。例如已落盘 1 MiB，另有 256 KiB 待刷，下一块应从 1.25 MiB 开始。
        const auto windowBytes = pending == batches.cend() ? 0 : pending->bytes.size();
        if (offset != prefix + windowBytes) {
            // 遇到旧块或有缺口的块，有待刷数据就先提交该批。否则直接重报原断点，两种回复都只确认落盘部分。
            if (windowBytes) {
                checkpoint(token);
                return;
            }
            reply(peer, "RESUME", r);
            return;
        }
        // 单块必须非空，既不能超过 256 KiB，也不能越过原 OFFER 中声明的文件末尾。
        const auto data = f.value("data").toByteArray();
        if (data.isEmpty() || data.size() > BlockBytes || data.size() > r.value("size").toLongLong() - offset)
            return;
        if (bufferedBytes + data.size() > 16 * 1024 * 1024) {
            // 遇到多个来源同时发送，先将其他到达的窗口持久化，再接纳这一块。
            for (const auto &other : batches.keys())
                if (other != token)
                    checkpoint(other);
        }
        // 连续数据只追加到对应来源和单项的缓冲。此刻尚可在崩溃时丢失，稍后由对端从磁盘断点重发。
        auto &batch = batches[token];
        batch.peer = peer;
        batch.item = key;
        batch.bytes += data;
        bufferedBytes += data.size();
        // 达到批次上限、发送方标记窗口末尾、收齐文件时立即提交。其他短批等待 80 ms 定时器。
        if (batch.bytes.size() >= MaxBatchBytes || f.value("checkpoint").toBool()
            || offset + data.size() == r.value("size").toLongLong())
            checkpoint(token);
        else if (!batchTimer->isActive())
            batchTimer->start();
        return;
    }
    // 以下分支处理发送侧回执。按本机来源、单项和真实收件设备三者查询，群发时 B 的回包只更新 B。
    const auto r = first(db,
        "SELECT i.*,d.state FROM items i JOIN deliveries d ON i.origin=d.origin AND i.item=d.item"
        " WHERE i.origin=? AND i.item=? AND d.recipient=?",
        { id, key, peer });
    if (r.isEmpty() || r.value("msg") != msg || r.value("kind") != f.value("kind").toString()
        || r.value("size").toLongLong() != f.value("size").toInteger())
        return;
    const auto state = r.value("state").toString(), token = progressKey(peer, key);
    // 已经登记 delivered 后，迟到的进度、拒收或重复回执都无需再改状态。
    if (state == "delivered")
        return;
    if (op == "RECEIPT") {
        // RECEIPT 必须附带本机原单项的 32 字节摘要。认证对端与内容同时吻合才结束这次投递。
        if (r.value("hash").toByteArray().size() != 32
            || r.value("hash").toByteArray() != f.value("hash").toByteArray())
            return;
        // 将总字节数、送达状态和选路原因一次写入同一行，这一行就是界面与重启后查询的最终结果。
        query(db,
            "UPDATE deliveries SET state='delivered',confirmed=?,reason=? WHERE origin=? AND item=? AND "
            "recipient=?",
            { r.value("size"), setting("choice/" + token), id, key, peer });
    } else if (op == "CANCELLED" || (op == "REJECT" && f.value("cancelled").toBool())) {
        // 仅待确认取消或对端明确永久删除时才能接纳，过期的普通取消确认不得覆盖人工重试。
        if (state != "cancelling" && !f.value("terminal").toBool())
            return;
        query(db,
            "UPDATE deliveries SET "
            "state='cancelled',reason='对端已确认取消',final_cancel=MAX(final_cancel,?) WHERE origin=? AND "
            "item=? AND "
            "recipient=?",
            { f.value("terminal").toBool(), id, key, peer });
    } else {
        if (state == "cancelling")
            return;
        if (state == "cancelled" || state == "paused" || state == "failed" || state == "expired")
            return;
        // RESUME 的 at 给出磁盘前缀。sendWindow 将它与在途上界比较，再决定是否读取下一块。
        if (op == "RESUME") {
            sendWindow(peer, r, f.value("at").toInteger(-1));
            return;
        }
        if (op != "REJECT" && op != "WAIT")
            return;
        query(db, "UPDATE deliveries SET state=?,reason=? WHERE origin=? AND item=? AND recipient=?",
            { op == "REJECT" ? "failed" : "waiting", f.value("reason").toString().left(256), id, key, peer });
    }
    // WAIT、拒收和终态都释放该投递的源文件窗口。等待人工确认时保留重邀节流时间。
    windows.remove(token);
    if (op != "WAIT")
        contacted.remove(token);
    change();
}

void TransferService::receive(QString senderId, QCborMap frame) {
    d->guard([&] { d->handle(senderId, frame); });
}

void TransferService::decide(QString senderId, QString itemId, bool allow) {
    d->guard([&] {
        // 只接受仍在 ask 阶段的操作。两次点击“接受”不会再次预留磁盘或重建文件。
        auto r = d->item(senderId, itemId);
        if (senderId == d->id || r.value("phase").toString() != "ask")
            return;
        if (allow)
            d->admit(r);
        else
            d->receiverError(senderId, r, "接收方已拒绝附件");
    });
}

void TransferService::retry(QString messageId, QString recipientId) {
    d->guard([&] {
        // 先从可见历史查本机原消息。已经清理的正文或源引用无法再作为重试来源。
        auto message = first(d->db,
            "SELECT m.created FROM messages m WHERE m.origin=? AND m.msg=? "
            "AND NOT EXISTS(SELECT 1 FROM hidden_messages h WHERE h.origin=m.origin AND h.msg=m.msg)",
            { d->id, messageId });
        if (message.isEmpty())
            return;
        if (now() - message.value(0).toLongLong() > RetryWindowMs) {
            query(d->db,
                "UPDATE deliveries SET state='expired',reason='已超过七天重试期，请新建消息' "
                "WHERE origin=? AND recipient=? AND state NOT IN ('delivered','cancelled') AND item IN "
                "(SELECT item FROM items WHERE origin=? AND msg=?)",
                { d->id, recipientId, d->id, messageId });
            d->change();
            emit problem("已超过七天重试期，请将内容作为新消息发送");
            return;
        }
        // 重试只选指定收件人尚未送达的单项。已经送达的正文或其他设备的附件保留原回执。
        auto q = query(d->db,
            "SELECT i.* FROM items i JOIN deliveries d ON i.item=d.item AND i.origin=d.origin "
            "WHERE i.origin=? AND i.msg=? AND d.recipient=? AND d.state!='delivered' AND d.final_cancel=0",
            { d->id, messageId, recipientId });
        while (q.next()) {
            const auto r = q.record();
            const auto key = r.value("item");
            // 对本地附件重新计算摘要。路径内容若被替换，prepareSource 会把这次投递标为失败。
            if (r.value("kind").toString() != "text" && r.value("phase").toString() != "preparing") {
                query(d->db, "UPDATE items SET phase='checking' WHERE origin=? AND item=?", { d->id, key });
                d->prepareSource(r);
            }
            query(d->db,
                "UPDATE deliveries SET state='pending',reason='' WHERE origin=? AND item=? AND recipient=?",
                { d->id, key, recipientId });
            const auto token = progressKey(recipientId, key.toString());
            // 保留原 msg 和 item 用于查找断点，另外生成 attempt 表示一次新的人工决定。
            d->putSetting("attempt/" + token, uuid());
            d->contacted.remove(token);
            d->windows.remove(token);
        }
        d->schedule();
        d->change();
    });
}

void TransferService::pause(QString messageId, QString recipientId) {
    d->guard([&] {
        auto pending = query(d->db, "SELECT item FROM items WHERE origin=? AND msg=?", { d->id, messageId });
        while (pending.next()) {
            const auto item = pending.value(0).toString();
            // 暂停状态持久化到每个单项。已在网络中的块仍可能到达，恢复时以接收端重新报告的位置为准。
            query(d->db,
                "UPDATE deliveries SET state='paused',reason='本机已暂停' WHERE origin=? AND item=?"
                " AND recipient=? AND state IN ('pending','waiting','sending')",
                { d->id, item, recipientId });
            const auto token = progressKey(recipientId, item);
            d->windows.remove(token);
            d->contacted.remove(token);
        }
        d->change();
    });
}

void TransferService::cancel(QString messageId, QString recipientId) {
    d->guard([&] {
        auto q = query(d->db,
            "SELECT i.* FROM items i JOIN deliveries d ON i.item=d.item AND i.origin=d.origin "
            "WHERE i.origin=? AND i.msg=? AND d.recipient=? AND d.state IN "
            "('pending','sending','waiting','paused','failed')",
            { d->id, messageId, recipientId });
        while (q.next()) {
            const auto r = q.record();
            // 先写入 cancelling，再发 CANCEL。若发送前断网或进程退出，schedule 会继续补发取消请求。
            query(d->db,
                "UPDATE deliveries SET state='cancelling',reason='本机已取消，等待对端确认' WHERE origin=? "
                "AND item=? AND "
                "recipient=?",
                { d->id, r.value("item"), recipientId });
            const auto token = progressKey(recipientId, r.value("item").toString());
            d->windows.remove(token);
            // 为刚发出的取消请求记时，避免调度器在同一时刻重复发送。
            d->contacted[token] = now();
            auto frame = header("CANCEL", r);
            frame.insert(QStringLiteral("attempt"), d->setting("attempt/" + token));
            emit outgoing(recipientId, frame);
        }
        d->change();
    });
}

void TransferService::wake() {
    d->guard([&] { d->schedule(); });
}

void TransferService::routeStatus(QString itemId, QString recipientId, QString reason, QString path) {
    d->guard([&] {
        const auto current = first(d->db,
            "SELECT route,reason,state FROM deliveries WHERE origin=? AND item=? AND recipient=?",
            { d->id, itemId, recipientId });
        const auto state = current.value("state").toString();
        // 只更新仍在投递的记录。旧路径的诊断不覆盖已送达、已暂停或已失败的显示状态。
        if (current.isEmpty() || state == "delivered" || state == "failed" || state == "cancelled"
            || state == "cancelling" || state == "expired" || state == "paused")
            return;
        if (path.isEmpty())
            path = current.value("route").toString();
        if (path == current.value("route").toString() && reason == current.value("reason").toString())
            return;
        // 单独保存选路说明。之后进度更新即使清除了临时原因，最终回执仍可展示实际选路结果。
        if (!path.isEmpty() && !reason.isEmpty())
            d->putSetting("choice/" + progressKey(recipientId, itemId), reason);
        query(d->db, "UPDATE deliveries SET route=?,reason=? WHERE origin=? AND item=? AND recipient=?",
            { path, reason, d->id, itemId, recipientId });
        d->change();
    });
}

QString TransferService::inbox() const { return d->inboxPath; }

void TransferService::State::stopDeliveries(const QString &message, const QString &peer) {
    QString sql = "SELECT d.item,d.recipient FROM deliveries d JOIN items i USING(origin,item) "
                  "WHERE i.origin=? AND i.msg=? AND d.state!='delivered' AND d.final_cancel=0";
    QVariantList args { id, message };
    if (!peer.isEmpty()) {
        sql += " AND d.recipient=?";
        args.append(peer);
    }
    auto q = query(db, sql, args);
    QList<QPair<QString, QString>> targets;
    while (q.next())
        targets.append({ q.value(0).toString(), q.value(1).toString() });
    for (const auto &[item, target] : targets) {
        const auto token = progressKey(target, item);
        query(db,
            "UPDATE deliveries SET state='cancelling',final_cancel=1,reason='已停止投递，等待同步取消' "
            "WHERE origin=? AND item=? AND recipient=?",
            { id, item, target });
        windows.remove(token);
        contacted.remove(token);
    }
}

// 只删除独立收件目录里的内部暂存名。先持久化 discarding，崩溃或文件被占用时可以继续收尾。
void TransferService::State::discardPart(const QSqlRecord &r) {
    const auto origin = r.value("origin").toString(), key = r.value("item").toString();
    const auto token = progressKey(origin, key);
    takeBatch(token);
    sinks.remove(token);
    receiveStats.remove(token);
    const auto dir = QFileInfo(r.value("path").toString()).absoluteDir();
    const auto root = QFileInfo(dir.absolutePath()).absolutePath();
    const auto stage = dir.filePath(".incoming-part");
    const bool registered = r.value("kind") == "text"
        ? root == QDir(QFileInfo(db.databaseName()).absolutePath()).filePath("TextParts")
        : !first(db, "SELECT 1 FROM inbox_roots WHERE path=?", { root }).isEmpty();
    if (!registered || !validId(dir.dirName()) || !trustedPath(stage))
        fail("取消收件的内部暂存路径校验失败");
    if (QFile::exists(stage) && !QFile::remove(stage))
        fail("无法删除收件暂存文件，请关闭占用程序后重试");
    QDir().rmdir(dir.absolutePath());
    query(db, "UPDATE items SET phase='cancelled',prefix=0 WHERE origin=? AND item=? AND phase='discarding'",
        { origin, key });
}
void TransferService::State::clearDiscards() {
    auto pending = query(db, "SELECT * FROM items WHERE phase='discarding'");
    QString firstError;
    while (pending.next()) {
        try {
            discardPart(pending.record());
        } catch (const std::exception &e) {
            if (firstError.isEmpty())
                firstError = QString::fromUtf8(e.what());
        }
    }
    if (!firstError.isEmpty())
        fail(firstError);
}

void TransferService::State::forceErase(const QString &origin, const QString &message) {
    Transaction tx(db);
    QString select = "SELECT m.origin,m.msg FROM messages m WHERE NOT EXISTS "
                     "(SELECT 1 FROM deleted_messages x WHERE x.origin=m.origin AND x.msg=m.msg)";
    QVariantList args;
    if (!origin.isEmpty()) {
        if (first(db, "SELECT 1 FROM messages WHERE origin=? AND msg=?", { origin, message }).isEmpty())
            fail("找不到该消息");
        select += " AND m.origin=? AND m.msg=?";
        args = { origin, message };
    }
    auto rows = query(db, select, args);
    while (rows.next()) {
        const auto sender = rows.value(0).toString(), msg = rows.value(1).toString();
        QString notice;
        if (sender == id) {
            stopDeliveries(msg);
            // 哈希任务可能仍在后台读取。回调遇到 forgotten 会退出，不会再次启动投递。
            query(db, "UPDATE items SET body=NULL,path=NULL,phase='forgotten' WHERE origin=? AND msg=?",
                { sender, msg });
        } else {
            auto pending = query(db,
                "SELECT *,coalesce(target,path) AS published FROM items WHERE origin=? AND msg=? AND phase NOT IN "
                "('received','removing','removed','cancelled','discarding')",
                { sender, msg });
            while (pending.next()) {
                if (pending.value("phase") == "committing"
                    && QFileInfo::exists(pending.value("published").toString()))
                    continue; // 已改名，保留恢复提交所需路径与终端回执。
                if (notice.isEmpty())
                    notice = uuid();
                query(db,
                    "UPDATE items SET phase='discarding',reason='收件端已强制删除消息' WHERE origin=? AND "
                    "item=?",
                    { sender, pending.value("item") });
            }
            query(db, "UPDATE items SET body=NULL WHERE origin=? AND msg=?", { sender, msg });
        }
        query(db, "INSERT INTO deleted_messages(origin,msg,notify) VALUES(?,?,?)",
            { sender, msg, notice.isEmpty() ? QVariant() : QVariant(notice) });
        query(db, "INSERT OR IGNORE INTO hidden_messages(origin,msg) VALUES(?,?)", { sender, msg });
    }
    tx.commit();
    clearDiscards();
    schedule();
    change();
}

bool TransferService::forceDelete(QString origin, QString messageId, QString *error) {
    try {
        if (origin.isEmpty() || !validId(messageId))
            fail("强制删除需要原发件设备和消息编号");
        d->forceErase(origin, messageId);
        return true;
    } catch (const std::exception &e) {
        if (error)
            *error = QString::fromUtf8(e.what());
        d->change();
        return false;
    }
}

bool TransferService::forceClear(QString *error) { return cleanup("forceClearHistory", error); }

// 删除仅限本资料已登记的收件，检查根目录、文件身份和摘要，防止误删用户自行放入的同名文件。
void TransferService::State::removeReceivedFile(const QSqlRecord &r) {
    const auto origin = r.value("origin").toString(), itemId = r.value("item").toString();
    const auto final = QFileInfo(r.value("path").toString());
    QDir container = final.absoluteDir();
    const auto folder = container.absolutePath();
    if (origin == id || r.value("kind") == "text" || !trustedPath(final.absoluteFilePath()) || final.isDir())
        fail("收件内部路径校验失败，文件已保留");
    const bool legacy = first(db, "SELECT 1 FROM inbox_roots WHERE path=?", { folder }).isEmpty();
    const QString root = legacy ? QFileInfo(folder).absolutePath() : folder;
    if (legacy && (!validId(container.dirName())
            || first(db, "SELECT 1 FROM inbox_roots WHERE path=?", { root }).isEmpty()))
        fail("该收件不在已登记的收件目录，请先重新选择原收件目录");
    if (!QFileInfo(root).isReadable())
        fail("收件目录不可用");
    if (final.exists()) {
        const auto key = r.value("file_key").toString();
        if (!key.isEmpty() && fileKey(final) != key) {
            query(db, "UPDATE items SET local_state='deleted' WHERE origin=? AND item=?", { origin, itemId });
            return;
        }
        if (!final.isFile() || hashFile(final.filePath(), r.value("size").toLongLong()).bytes
                != r.value("hash").toByteArray()) {
            query(db, "UPDATE items SET local_state='modified' WHERE origin=? AND item=?", { origin, itemId });
            return;
        }
    }
    // 先登记 removing，再删文件。若文件删除后退出，启动时看到 removing 可以直接补记 removed。
    query(db, "UPDATE items SET phase='removing' WHERE origin=? AND item=?", { origin, itemId });
    if (final.exists() && !QFile::remove(final.absoluteFilePath()))
        fail("无法删除收件文件，请关闭占用程序后重试：" + final.absoluteFilePath());
    // 只尝试移除已经空了的专属子目录。用户另外存放的文件会使该目录保留。
    if (legacy)
        QDir().rmdir(folder);
    // 保留原 msg、item 和 hash。重复投递仍能取回已有回执，界面同时知道文件实体已清理。
    query(db, "UPDATE items SET phase='removed',reason='收件文件已清理' WHERE origin=? AND item=?",
        { origin, itemId });
}

bool TransferService::cleanup(QString action, QString *error) {
    try {
        // 清空时间线与删除收件文件是独立操作。此分支只挑出整条消息里所有收发工作都已结束的记录。
        if (action == "forceClearHistory") {
            d->forceErase({ }, { });
        } else if (action == "clearHistory") {
            Transaction tx(d->db);
            // 有待投递、暂停、待确认取消、待校验等单项时，整条消息仍留在历史中，方便恢复或给出接收决定。
            query(d->db,
                "INSERT OR IGNORE INTO hidden_messages SELECT m.origin,m.msg FROM messages m "
                "WHERE NOT EXISTS (SELECT 1 FROM items i JOIN deliveries d ON i.origin=d.origin AND "
                "i.item=d.item "
                "WHERE i.origin=m.origin AND i.msg=m.msg AND d.state IN "
                "('pending','waiting','sending','paused','cancelling')) "
                "AND NOT EXISTS (SELECT 1 FROM items i WHERE i.origin=m.origin AND i.msg=m.msg AND i.phase "
                "IN "
                "('preparing','checking','ask','receiving','verifying','committing','removing'))");
            // 清除可读正文与已结束的源文件引用；保留去重键、摘要、最终收件路径和回执。
            query(d->db,
                "UPDATE items SET body=NULL,path=CASE WHEN origin=? THEN NULL ELSE path END "
                "WHERE EXISTS (SELECT 1 FROM hidden_messages h WHERE h.origin=items.origin AND "
                "h.msg=items.msg)",
                { d->id });
            tx.commit();
        } else if (action == "removeReceived") {
            // 单独清理收件时也能找到先前隐藏的消息。上次删除进行到一半的 removing 项从相同入口继续。
            auto q = query(d->db,
                "SELECT * FROM items WHERE origin!=? AND kind!='text' AND phase IN ('received','removing')",
                { d->id });
            while (q.next())
                d->removeReceivedFile(q.record());
        } else
            fail("未知清理操作");
        d->change();
        return true;
    } catch (const std::exception &e) {
        if (error)
            *error = QString::fromUtf8(e.what());
        d->change();
        return false;
    }
}

QStringList TransferService::referencedFiles() const {
    QStringList paths;
    d->guard([&] {
        // 草稿缓存清理向此处查询仍被出站任务或历史引用的源路径。多次发送同一文件只返回一条引用。
        auto q = query(d->db,
            "SELECT DISTINCT path FROM items WHERE origin=? AND kind!='text' AND path IS NOT NULL",
            { d->id });
        while (q.next())
            paths.append(q.value(0).toString());
    });
    return paths;
}

bool TransferService::draftSubmitted(const QString &submissionId, QString *error) const {
    try {
        if (!validId(submissionId))
            fail("草稿提交编号无效");
        return !first(
            d->db, "SELECT 1 FROM messages WHERE origin=? AND msg=? AND outgoing=1", { d->id, submissionId })
                    .isEmpty();
    } catch (const std::exception &e) {
        if (error)
            *error = QString::fromUtf8(e.what());
        return false;
    }
}

bool TransferService::releaseImportedSource(
    const QString &path, const QString &sourceRoot, const QString &profileRoot, QString *error) const {
    try {
        const QFileInfo file(path);
        const QDir itemDir = file.absoluteDir();
        // 仅接受原生导入器创建的「私有根/UUID/文件名」，拒绝符号链接和越界的相对路径。
        const QFileInfo folder(itemDir.absolutePath());
        if (sourceRoot.isEmpty() || profileRoot.isEmpty() || path != QDir::cleanPath(path)
            || !file.isAbsolute() || file.isDir() || reparse(path) || reparse(folder.absoluteFilePath())
            || reparse(sourceRoot) || folder.absolutePath() != sourceRoot || !validId(folder.fileName()))
            fail("分享附件暂存路径无效");
        if (!file.exists())
            return true;

        const auto referenced = [&](const QSqlDatabase &db) {
            return !first(db, "SELECT 1 FROM items WHERE path=? LIMIT 1", { path }).isEmpty();
        };
        if (referenced(d->db))
            return false;

        // 范围共用应用私有文件目录。其他范围只读打开，任何读取错误均保留文件供下次回收。
        QStringList profiles { profileRoot };
        const QDir scopes(QDir(profileRoot).filePath("scopes"));
        for (const auto &scope : scopes.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot))
            profiles.append(scope.absoluteFilePath());
        for (const auto &profile : profiles) {
            const QString dbPath = QDir(profile).filePath("transfer.sqlite");
            if (dbPath == d->db.databaseName() || !QFileInfo::exists(dbPath))
                continue;
            const QString connection = uuid();
            const auto close = qScopeGuard([&] { QSqlDatabase::removeDatabase(connection); });
            auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
            db.setConnectOptions("QSQLITE_OPEN_READONLY");
            db.setDatabaseName(dbPath);
            if (!db.open())
                fail(db.lastError().text());
            if (referenced(db))
                return false;
        }
        if (!QFile::remove(path))
            fail("无法回收分享附件");
        QDir().rmdir(itemDir.absolutePath());
        return true;
    } catch (const std::exception &e) {
        if (error)
            *error = QString::fromUtf8(e.what());
        return false;
    }
}

qint64 TransferService::quotaBytes() const { return d->quota; }
bool TransferService::autoAccept(QString peer) const { return d->setting("accept/" + peer) == "1"; }

void TransferService::setRefreshIntervals(int statusRefreshMs, int inboxScanSeconds) {
    statusRefreshMs = qBound(100, statusRefreshMs, 2000);
    if (d->refresh->interval() != statusRefreshMs)
        d->refresh->setInterval(statusRefreshMs);
    const int interval = qBound(0, inboxScanSeconds, 3600) * 1000;
    if (inboxScanSeconds <= 0)
        d->inboxTimer->stop();
    else if (!d->inboxTimer->isActive() || d->inboxTimer->interval() != interval)
        d->inboxTimer->start(interval);
}

bool TransferService::setInbox(QString path, QString *error) {
    try {
        if (path.isEmpty())
            fail("请选择收件目录");
        path = QDir(path).absolutePath();
        if (!trustedPath(path) || !QDir().mkpath(path) || !QFileInfo(path).isWritable())
            fail("收件目录不可用");
        // 新的收件根目录与清理许可一起持久化。以前登记的根目录继续用于核验旧收件的路径。
        Transaction tx(d->db);
        d->putSetting("inbox", path);
        query(d->db, "INSERT OR IGNORE INTO inbox_roots VALUES(?)", { path });
        tx.commit();
        d->inboxPath = path;
        d->change();
        return true;
    } catch (const std::exception &e) {
        if (error)
            *error = QString::fromUtf8(e.what());
        return false;
    }
}

void TransferService::setAutoAccept(QString senderId, bool enabled) {
    d->guard([&] {
        d->putSetting("accept/" + senderId, enabled ? "1" : "0");
        d->change();
    });
}

bool TransferService::revokeDevice(const QString &peer, QString *error) {
    try {
        Transaction tx(d->db);
        query(d->db, "DELETE FROM settings WHERE key=?", { "accept/" + peer });
        // 发件单项的终止仅针对该收件人。下次能连接时只同步 CANCEL，正文不能恢复发送。
        auto outgoing = query(d->db,
            "SELECT item FROM deliveries WHERE origin=? AND recipient=? AND state IN "
            "('pending','sending','waiting','paused','cancelling')", { d->id, peer });
        while (outgoing.next()) {
            const auto key = outgoing.value(0).toString();
            const auto token = progressKey(peer, key);
            d->windows.remove(token);
            d->contacted.remove(token);
        }
        query(d->db, "UPDATE deliveries SET state='cancelling',final_cancel=1,reason='已停止投递，等待同步取消' "
            "WHERE origin=? AND recipient=? AND state IN ('pending','sending','waiting','paused','cancelling')",
            { d->id, peer });
        query(d->db, "INSERT OR IGNORE INTO revoked_messages SELECT origin,msg FROM messages WHERE origin=?", { peer });
        auto inbound = query(d->db, "SELECT item,phase,coalesce(target,path) AS path FROM items WHERE origin=? AND "
            "phase IN ('ask','receiving','verifying','committing')", { peer });
        while (inbound.next()) {
            if (inbound.value("phase") == "committing" && QFileInfo::exists(inbound.value("path").toString()))
                continue; // 成品已发布，保留文件并允许恢复最后的提交与回执。
            query(d->db, "UPDATE items SET phase='discarding',reason='已取消' WHERE origin=? AND item=?",
                { peer, inbound.value("item") });
        }
        tx.commit();
        auto unfinished = query(d->db, "SELECT * FROM items WHERE origin=? AND phase='discarding'", { peer });
        while (unfinished.next())
            d->discardPart(unfinished.record());
        d->change();
        return true;
    } catch (const std::exception &e) {
        if (error)
            *error = QString::fromUtf8(e.what());
        return false;
    }
}

void TransferService::setQuotaBytes(qint64 bytes) {
    d->guard([&] {
        if (bytes < 0)
            fail("暂存配额应为非负字节数");
        d->putSetting("quota", QString::number(bytes));
        d->quota = bytes;
        d->change();
    });
}

QVariantList TransferService::history() const {
    QVariantList result;
    d->guard([&] {
        // 时间线跟随本库首次入库时的 seq，来自对端的时间和重复投递都不能把旧消息重新排到末尾。
        auto messages = query(d->db,
            "SELECT m.* FROM messages m WHERE NOT EXISTS"
            "(SELECT 1 FROM hidden_messages h WHERE h.origin=m.origin AND h.msg=m.msg) ORDER BY seq");
        while (messages.next()) {
            const auto origin = messages.value("origin").toString(), msg = messages.value("msg").toString();
            const bool sent = messages.value("outgoing").toBool();
            QVariantMap message { { "id", msg }, { "senderId", origin }, { "outgoing", sent },
                { "createdMs", messages.value("created") } };
            QVariantList items, requests, deliveries;
            QStringList recipients;
            QString text;
            // 按 position 还原消息里的正文与附件顺序，异步摘要或先到的某份附件不会改变原排列。
            auto content = query(
                d->db, "SELECT * FROM items WHERE origin=? AND msg=? ORDER BY position", { origin, msg });
            while (content.next()) {
                const auto kind = content.value("kind").toString(), phase = content.value("phase").toString();
                // 出站附件可直接指向本机源文件。入站附件须达到 received 才向界面交出可打开的最终路径。
                auto state = phase;
                if (!sent && phase == "received" && kind != "text" && !content.value("local_state").isNull())
                    state = content.value("local_state").toString();
                const bool ready = sent || state == "received" || state == "renamed";
                if (kind == "text") {
                    if (ready)
                        text = content.value("body").toString();
                } else {
                    items.append(QVariantMap { { "id", content.value("item") }, { "kind", kind },
                        { "name", content.value("local_name").isNull() ? content.value("name") : content.value("local_name") },
                        { "originalName", content.value("name") }, { "size", content.value("size") },
                        { "ready", ready }, { "state", state }, { "confirmedBytes", content.value("prefix") },
                        { "declined", phase == "rejected" && content.value("reason") == "接收方已拒绝附件" },
                        { "reason", content.value("reason") },
                        { "path", ready ? content.value("path") : QVariant(QString()) } });
                    // 收件询问携带真实来源和单项 ID，点击“接收”即可回到 decide 对应的那一行。
                    if (phase == "ask")
                        requests.append(
                            QVariantMap { { "senderId", origin }, { "itemId", content.value("item") },
                                { "name", content.value("name") }, { "size", content.value("size") } });
                }
            }
            // 每个单项对每台收件设备有一行投递记录。联接源大小及选路原因后，在下面按收件设备汇总。
            auto rows = query(d->db,
                "SELECT d.recipient,d.state,d.confirmed,d.reason,d.route,i.size,s.value,d.final_cancel FROM "
                "deliveries d "
                "JOIN items i ON i.origin=d.origin AND i.item=d.item LEFT JOIN settings s ON s.key="
                "'choice/'||d.recipient||'/'||d.item WHERE i.origin=? AND i.msg=? "
                "ORDER BY d.recipient,i.position",
                { origin, msg });
            struct Totals {
                QString state = "delivered", reason, route, routeReason;
                int priority = 0;
                qint64 confirmed = 0, total = 0;
                bool finalCancellation = false, canStillRetry = false;
            };
            QMap<QString, Totals> totals;
            // 显示优先级从低到高排列。同一收件人有多个附件时，某项失败就能在这台设备的汇总行中看到。
            static const QStringList priority { "delivered", "pending", "sending", "waiting", "paused",
                "cancelled", "failed", "expired" };
            while (rows.next()) {
                auto &t = totals[rows.value(0).toString()];
                const auto storedState = rows.value(1).toString();
                if (storedState != "delivered") {
                    if (rows.value(7).toBool())
                        t.finalCancellation = true;
                    else
                        t.canStillRetry = true;
                }
                // cancelling 在本地已经停止正文，界面显示取消。详细原因区分仍待对端确认与对端已确认。
                const auto state = storedState == "cancelling" ? QStringLiteral("cancelled") : storedState;
                const int rank = priority.indexOf(state);
                if (rank >= t.priority) {
                    t.priority = rank;
                    t.state = state;
                    if (!rows.value(3).toString().isEmpty() || t.reason.isEmpty())
                        t.reason = rows.value(3).toString();
                }
                if (!rows.value(4).toString().isEmpty()) {
                    t.route = rows.value(4).toString();
                    t.routeReason = rows.value(6).toString();
                }
                // 按字节累加分子和分母，大附件在消息总进度里占相应权重。
                t.confirmed += rows.value(2).toLongLong();
                t.total += rows.value(5).toLongLong();
            }
            // 用发送时落库的设备编号重建收件人列表，每个设备在回执明细中出现一次。
            for (auto it = totals.cbegin(); it != totals.cend(); ++it) {
                recipients.append(it.key());
                const auto &t = it.value();
                deliveries.append(QVariantMap { { "recipientId", it.key() }, { "state", t.state },
                    { "reason", t.reason }, { "path", t.route }, { "routeReason", t.routeReason },
                    { "finalCancellation", t.finalCancellation && !t.canStillRetry },
                    { "confirmedBytes", t.confirmed }, { "totalBytes", t.total } });
            }
            message.insert("text", text);
            message.insert("recipients", recipients);
            message.insert("items", items);
            message.insert("requests", requests);
            message.insert("deliveries", deliveries);
            result.append(message);
        }
    });
    return result;
}
