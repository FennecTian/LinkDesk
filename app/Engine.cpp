// 桌面与无窗口实例共用的命令入口。引擎线程持有本范围的配置、连接和发件箱，并把状态整理成界面快照。
#include "Engine.h"
#include "core/ProfileFile.h"
#include <QBuffer>
#include <QColor>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaMethod>
#include <QNetworkInterface>
#include <QPainter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QUrl>
#include <QUuid>
#include <limits>

namespace {
QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
// QML 文件对话框常给 file: URL，标准输入命令也接受本地路径，两种输入在这里汇合。
QString localPath(const QString &s) {
    auto u = QUrl(s);
    return u.isLocalFile() ? u.toLocalFile() : s;
}
QString deviceIconPath(const QString &directory, const QString &id, const QString &digest) {
    // 配置只存摘要。即使旧资料被手动编辑，图标路径也只能落在这个范围的专用目录里。
    static const QRegularExpression sha256(QStringLiteral("^[0-9a-f]{64}$"));
    const QUuid uuid(id);
    if (uuid.isNull() || uuid.toString(QUuid::WithoutBraces) != id || !sha256.match(digest).hasMatch())
        return { };
    return directory + "/device-icons/" + id + "-" + digest + ".png";
}
QByteArray readDeviceIcon(const QString &source) {
    const QFileInfo info(localPath(source));
    QFile file(info.absoluteFilePath());
    if (!info.isAbsolute() || !info.isFile() || !file.open(QIODevice::ReadOnly)
        || file.size() > 32 * 1024 * 1024)
        return { };
    QImageReader reader(&file);
    reader.setDecideFormatFromContent(true);
    const auto format = reader.format();
    if (!QList<QByteArray> { "png", "jpeg", "bmp", "ico" }.contains(format))
        return { };
    if (format == "ico") {
        // 一个 Windows 图标可包含多种分辨率。只检查各项的尺寸，然后解码最清晰且不超过 256 的那一项。
        const auto count = reader.imageCount();
        int bestIndex = -1, bestArea = 0;
        for (int i = 0; i < count; ++i) {
            if (!reader.jumpToImage(i))
                continue;
            const auto frame = reader.size();
            if (frame.isEmpty() || frame.width() > 256 || frame.height() > 256)
                continue;
            const auto area = frame.width() * frame.height();
            if (area > bestArea) {
                bestArea = area;
                bestIndex = i;
                if (area == 256 * 256)
                    break;
            }
        }
        if (bestIndex < 0 || !reader.jumpToImage(bestIndex))
            return { };
    }
    const auto size = reader.size();
    if (size.isEmpty() || qint64(size.width()) * size.height() > 16000000)
        return { };
    reader.setAutoTransform(true);
    const auto image = reader.read();
    if (image.isNull() || qint64(image.width()) * image.height() > 16000000)
        return { };
    // 只复制像素到新的透明画布，保留长宽比与方向，丢弃原文件中的 EXIF、注释及额外图层。
    const auto outputSize = image.size().boundedTo(QSize(256, 256));
    const auto fitted = image.size().scaled(outputSize, Qt::KeepAspectRatio).expandedTo(QSize(1, 1));
    QImage icon(fitted, QImage::Format_ARGB32_Premultiplied);
    icon.fill(Qt::transparent);
    QPainter painter(&icon);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(icon.rect(), image);
    painter.end();
    QBuffer buffer;
    if (!buffer.open(QIODevice::WriteOnly) || !icon.save(&buffer, "PNG"))
        return { };
    return buffer.data();
}
QString fileKey(const QString &path) {
    auto fullPath = QFileInfo(path).absoluteFilePath();
#ifdef Q_OS_WIN
    return fullPath.toCaseFolded();
#else
    return fullPath;
#endif
}
QVariant failure(QString *error, const QString &message) {
    *error = message;
    return false;
}
QString defaultAddress() {
    QString fallback;
    for (const auto &iface : QNetworkInterface::allInterfaces()) {
        if (!iface.flags().testFlag(QNetworkInterface::IsUp)
            || !iface.flags().testFlag(QNetworkInterface::IsRunning)
            || iface.flags().testFlag(QNetworkInterface::IsLoopBack))
            continue;
        for (const auto &entry : iface.addressEntries()) {
            auto ip = entry.ip();
            if (ip.protocol() != QAbstractSocket::IPv4Protocol || ip.isLinkLocal())
                continue;
            if (iface.type() == QNetworkInterface::Ethernet || iface.type() == QNetworkInterface::Wifi)
                return ip.toString();
            if (fallback.isEmpty())
                fallback = ip.toString();
        }
    }
    return fallback.isEmpty() ? QStringLiteral("127.0.0.1") : fallback;
}
bool wildcard(const QHostAddress &ip) {
    return ip == QHostAddress::Any || ip == QHostAddress::AnyIPv4 || ip == QHostAddress::AnyIPv6;
}
// 对外端点只写入身份卡和邀请，端口映射的公网地址无需配置在本机网卡上。
QString advertisedAddress(const QVariantMap &v) {
    const auto address = v.value("networkHost").toString().trimmed();
    if (!address.isEmpty())
        return address;
    const auto bind = v.value("host").toString();
    return wildcard(QHostAddress(bind)) ? defaultAddress() : bind;
}
bool validNumber(const QVariant &v, qint64 min, qint64 max) {
    bool ok;
    auto n = v.toLongLong(&ok);
    return ok && n >= min && n <= max && n == v.toDouble();
}
struct RefreshRule {
    const char *field;
    int fallback, minimum, maximum;
    bool canDisable;
    bool accepts(const QVariant &value) const {
        return value.metaType().id() != QMetaType::Bool
            && (validNumber(value, minimum, maximum) || (canDisable && validNumber(value, 0, 0)));
    }
};
constexpr RefreshRule refreshRules[] {
    { "statusRefreshMs", 200, 100, 2000, false },
    { "inboxScanSeconds", 10, 1, 3600, true },
    { "topologyRefreshSeconds", 0, 30, 86400, true },
};
// 老资料没有这些字段。只在运行和显示时补默认值，避免仅因打开范围而重写资料。
QVariantMap withRefreshDefaults(QVariantMap settings) {
    for (const auto &rule : refreshRules) {
        const auto value = settings.value(rule.field);
        settings[rule.field] = rule.accepts(value) ? value.toInt() : rule.fallback;
    }
    return settings;
}
// 旧资料只有当前端点。首次展示和保存时把它加入本范围的历史，自动值用空串表示。
const QStringList endpointFields { "host", "port", "networkHost", "networkPort" };
QString endpointValue(const QVariantMap &local, const QString &field) {
    const auto value = local.value(field).toString().trimmed();
    return field == "networkPort" && value == "0" ? QString() : value;
}
QVariantMap endpointHistory(const QVariantMap &local, QVariantMap history) {
    for (const auto &field : endpointFields) {
        auto values = history.value(field).toStringList();
        const auto current = endpointValue(local, field);
        if (!current.isEmpty() && !values.contains(current))
            values.prepend(current);
        history[field] = values;
    }
    return history;
}
QStringList strings(const QVariant &v) {
    QStringList result;
    for (const auto &x : v.toList())
        result.append(x.toString());
    return result;
}
QString stateName(const QString &s) {
    static const QMap<QString, QString> names { { "pending", "等待连接" }, { "waiting", "等待接收" },
        { "sending", "传输中" }, { "paused", "已暂停" }, { "expired", "已过期" }, { "delivered", "已送达" },
        { "failed", "失败" }, { "cancelling", "等待确认取消" }, { "cancelled", "已取消" } };
    return names.value(s, s);
}
}
Engine::~Engine() {
    // 先停止调度并关闭数据库与套接字，最后才由成员析构释放这一范围的资料锁。
    delete m_refresh;
    delete m_router;
    delete m_top;
    delete m_transfer;
    delete m_net;
}
bool Engine::save(const QVariantMap &config, QString *error) {
    // 先写临时文件，commit 成功后替换原 settings.json。
    QSaveFile f(m_dir + "/settings.json");
    auto bytes = QJsonDocument::fromVariant(config).toJson();
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.commit()) {
        *error = ProfileFile::writeError(f);
        return false;
    }
    // 磁盘已接受整份配置，此时才把新值作为后续命令的配置。
    const auto previous = local();
    m_config = config;
    const auto current = local();
    for (const auto &rule : refreshRules) {
        if (previous.value(rule.field) != current.value(rule.field)) {
            applyRefreshIntervals();
            break;
        }
    }
    return true;
}
bool Engine::listen(const QVariantMap &v, QString *error) {
    if (!v.value("listen").toBool()) {
        m_net->stopListening();
        m_listenStatus = QStringLiteral("监听已关闭");
        return true;
    }
    auto host = v.value("host").toString();
    auto port = v.value("port").toUInt();
    if (!m_net->listen(host, quint16(port), error)) {
        m_listenStatus = *error;
        return false;
    }
    m_listenStatus = QStringLiteral("正在监听 %1 · TCP %2").arg(host).arg(m_net->port());
    return true;
}
bool Engine::open(const QString &directory, const QVariantMap &options, QString *error) {
    const auto deviceDir = QDir(directory).absolutePath();
    m_profileRoot = deviceDir;
    m_androidShareRoot = options.value("androidShareRoot").toString();
    m_dir = deviceDir;
    // 沿用资料根目录里记录的主范围名，使已有资料可按原路径打开。
    QString primary = "default";
    QFile first(deviceDir + "/settings.json");
    if (first.open(QIODevice::ReadOnly)) {
        primary = QJsonDocument::fromJson(first.readAll())
                      .toVariant()
                      .toMap()
                      .value("scope", "default")
                      .toString();
        first.close();
    }
    const auto requested = options.value("scope", primary).toString().trimmed();
    if (requested.isEmpty() || requested.size() > 96) {
        *error = QStringLiteral("网络范围名应为 1–96 个字符");
        return false;
    }
    if (requested != primary) {
        // 用范围名的摘要定位目录。不同范围共用本机身份、独立锁定配置和传输数据库。
        const auto key = QCryptographicHash::hash(requested.toUtf8(), QCryptographicHash::Sha256).toHex();
        m_dir = deviceDir + "/scopes/" + QString::fromLatin1(key);
    }
    if (!QDir().mkpath(m_dir)) {
        *error = QStringLiteral("无法创建资料目录");
        return false;
    }
    // 同一范围只允许一个引擎写配置和数据库。另一个范围使用自己的锁文件。
    m_lock = std::make_unique<QLockFile>(m_dir + "/engine.lock");
    m_lock->setStaleLockTime(0);
    if (!m_lock->tryLock(0)) {
        *error = QStringLiteral("这份资料正被使用或无法写入。请切换到已运行的窗口或选择另一资料目录。");
        return false;
    }
    QFile f(m_dir + "/settings.json");
    if (f.exists()) {
        if (!f.open(QIODevice::ReadOnly)) {
            *error = ProfileFile::readError(f);
            return false;
        }
        QJsonParseError e;
        auto doc = QJsonDocument::fromJson(f.readAll(), &e);
        if (!doc.isObject() || e.error != QJsonParseError::NoError) {
            *error = QStringLiteral("settings.json 格式错误");
            return false;
        }
        m_config = doc.toVariant().toMap();
        f.close();
    }
    const auto savedConfig = m_config;
    m_scope = m_config.value("scope", requested).toString();
    // 目录中的范围与启动参数须相符，防止打开别的范围的任务。
    if (m_scope != requested) {
        *error = QStringLiteral("资料目录与网络范围不匹配");
        return false;
    }
    auto v = local();
    const bool newScope = v.isEmpty() && requested != primary;
    // 主范围首次默认监听 48320，额外范围让系统分配端口。
    if (v.isEmpty())
        v = { { "name", QSysInfo::machineHostName() }, { "host", "0.0.0.0" },
            { "port", newScope ? 0 : 48320 }, { "listen", true }, { "relay", false } };
    // 旧资料用一个布尔值切换 12/14 像素。首次打开时换算成字号，以后按用户选定的字号保存。
    if (v.contains("compact")) {
        const bool compact = v.take("compact").toBool();
        if (!v.contains("fontSize"))
            v["fontSize"] = compact ? 12 : 14;
    }
    for (const auto &k : { "host", "port", "name" })
        if (options.contains(k))
            v[k] = options.value(k);
    if (!validNumber(v.value("port"), 0, 65535)) {
        *error = QStringLiteral("端口必须在 0–65535 之间");
        return false;
    }
    if (QHostAddress(v.value("host").toString().trimmed()).isNull()) {
        *error = QStringLiteral("请输入要监听的本机 IPv4 或 IPv6 地址");
        return false;
    }
    m_config["scope"] = m_scope;
    m_config["local"] = v;
    m_net = new Transport(this);
    m_net->setAdvertisedEndpoint(advertisedAddress(v), quint16(v.value("networkPort").toUInt()));
    m_net->setScope(m_scope);
    m_net->setPairingPolicy(v.value("pairMode", "prompt").toString(), v.value("name").toString());
    m_net->setAllowlist(v.value("whitelistEnabled").toBool(), v.value("whitelist").toStringList());
    m_net->setChannelDefaults(v.value("channelDefaults").toMap());
    // 邻居与规则来自范围目录 m_dir，设备身份从各范围共用的 deviceDir 加载。
    if (!m_net->open(m_dir, error, deviceDir))
        return false;
    m_transfer = new TransferService(this);
    // 发件箱按范围独立存储，每笔本端发件使用同一个设备 UUID。
    if (!m_transfer->open(m_dir, m_net->identity().id(), error))
        return false;
    m_top = new Topology(*m_net, this);
    if (!m_top->open(m_dir, m_scope, v, error))
        return false;
    // Router 把 Transport、Topology 和 TransferService 接起来，由它将投递交给选中的下一跳。
    m_router = new Router(*m_net, *m_top, *m_transfer, m_scope, this);
    m_router->configure(m_config.value("routes").toMap());
    m_refresh = new QTimer(this);
    m_refresh->setSingleShot(true);
    applyRefreshIntervals();
    connect(m_refresh, &QTimer::timeout, this, [this] { emit updated(state()); });
    connect(m_net, &Transport::changed, this, &Engine::refresh);
    connect(m_net, &Transport::pathPolicyChanged, this, [this] {
        m_top->configure(local());
        m_router->configure(m_config.value("routes").toMap());
        m_transfer->wake();
    });
    connect(m_net, &Transport::diagnostic, this, [this](const QString &id, const QString &detail) {
        m_diagnostics[id] = detail;
        refresh();
    });
    // 邻居握手完成后立即唤醒发件箱，等待连接的任务可以再试。
    connect(m_net, &Transport::ready, this, [this] { m_transfer->wake(); });
    connect(m_top, &Topology::changed, this, &Engine::refresh);
    connect(m_transfer, &TransferService::changed, this, &Engine::refresh);
    connect(m_transfer, &TransferService::problem, this, &Engine::notice);
    connect(m_transfer, &TransferService::inboxChecked, this, [this](bool organized) {
        emit notice(organized ? "旧版收件整理完成" : "收件文件检查完成");
    });
    connect(m_top, &Topology::issue, this, &Engine::notice);
    QString listenError;
    // 桌面允许从设置页修复冲突。无头进程把绑定失败交给调用方及 systemd。
    if (!listen(v, &listenError) && options.value("requireListener").toBool()) {
        *error = listenError;
        return false;
    }
    // 新范围第一次成功监听后保存实际端口，下次启动可沿用同一端点。
    if (newScope && !options.contains("port") && m_net->port()) {
        v["port"] = m_net->port();
        m_config["local"] = v;
    }
    // 用户已保存且未变更的配置无需随启动替换。首次建立、旧设置迁移和命令行覆盖仍会写盘。
    return m_config == savedConfig || save(m_config, error);
}
void Engine::applyRefreshIntervals() {
    const auto settings = withRefreshDefaults(local());
    const int status = settings.value("statusRefreshMs").toInt();
    if (m_refresh->interval() != status)
        m_refresh->setInterval(status);
    m_transfer->setRefreshIntervals(status, settings.value("inboxScanSeconds").toInt());
    m_top->setProbeInterval(settings.value("topologyRefreshSeconds").toInt());
}
void Engine::refresh() {
    if (m_refresh && !m_refresh->isActive() && isSignalConnected(QMetaMethod::fromSignal(&Engine::updated)))
        m_refresh->start();
}

QVariant Engine::command(const QString &action, QVariantMap args, QString *error) {
    const auto id = args.value("id").toString(), peer = args.value("peer").toString();
    auto config = m_config, v = local();
    // known 读取已经保存的证书；单靠拓扑里出现过的 UUID 不能开启自动接收。
    auto known = [this](const QString &n) { return !m_net->trustedCertificate(n).isEmpty(); };
    auto admit = [&](const QString &n) {
        auto list = v.value("whitelist").toStringList();
        if (!v.value("whitelistEnabled").toBool() || list.contains(n))
            return true;
        // 启用白名单且还没有此设备时，需要本次操作明确勾选加入。
        if (!args.value("admit").toBool()) {
            *error = QStringLiteral("请明确将此身份加入本范围白名单");
            return false;
        }
        list.append(n);
        v["whitelist"] = list;
        config["local"] = v;
        // 名单先写入范围配置，成功后再让现有 Transport 执行。
        if (!save(config, error))
            return false;
        m_net->setAllowlist(true, list);
        refresh();
        return true;
    };
    if (action == "state")
        return state();
    if (action == "requestIndirectTrust") {
        if (args.contains("admit") && args.value("admit").metaType().id() != QMetaType::Bool)
            return failure(error, "信任选项必须是布尔值");
        // 只允许对本轮签名图中的远端终端申请。白名单准入须由操作者单独勾选。
        const auto target = m_top->graph().value(id).toMap();
        if (id == m_net->identity().id() || target.value("fingerprint").toString().isEmpty()
            || m_net->isForgotten(id))
            return failure(error, "请先探测设备网络并选择可达的非直连设备");
        for (const auto &entry : m_net->peers()) {
            const auto peer = entry.toMap();
            if (peer.value("id") == id && (peer.value("direct").toBool() || peer.value("blocked").toBool()))
                return failure(error, "请选择未封禁的非直连设备");
        }
        return admit(id) && m_top->requestIndirectTrust(id, error);
    }
    if (action == "answerIndirectTrust") {
        if (args.value("allow").metaType().id() != QMetaType::Bool)
            return failure(error, "信任选项必须是布尔值");
        return m_top->answerIndirectTrust(id, args.value("allow").toBool(), error);
    }
    if (action == "setDeviceIcon") {
        const auto peers = m_net->peers();
        const bool imported = std::any_of(
            peers.cbegin(), peers.cend(), [&](const QVariant &row) { return row.toMap().value("id") == id; });
        if (QUuid(id).isNull() || (!imported && !m_top->known().contains(id)))
            return failure(error, "目标设备无效");
        const auto source = args.value("source");
        if (source.metaType().id() != QMetaType::QString
            && (source.metaType().id() != QMetaType::QUrl || !source.toUrl().isLocalFile()
                || source.toUrl().toLocalFile().isEmpty()))
            return failure(error, "请选择 PNG、JPEG、BMP 或 ICO 图片（最多 32 MiB、1600 万像素）");
        auto icons = config.value("deviceIcons").toMap();
        const auto previous = deviceIconPath(m_dir, id, icons.value(id).toString());
        const QFileInfo folder(m_dir + "/device-icons");
        if (folder.isSymLink() || folder.isJunction())
            return failure(error, "无法保存设备图标");
        QString path;
        if (source.toString().isEmpty()) {
            icons.remove(id);
        } else {
            const auto png = readDeviceIcon(source.toString());
            if (png.isEmpty())
                return failure(error, "请选择 PNG、JPEG、BMP 或 ICO 图片（最多 32 MiB、1600 万像素）");
            const auto digest
                = QString::fromLatin1(QCryptographicHash::hash(png, QCryptographicHash::Sha256).toHex());
            path = deviceIconPath(m_dir, id, digest);
            QSaveFile file(path);
            if (path.isEmpty() || !QDir().mkpath(folder.absoluteFilePath())
                || !file.open(QIODevice::WriteOnly) || file.write(png) != png.size() || !file.commit())
                return failure(error, "无法保存设备图标");
            icons[id] = digest;
        }
        // 文件名随内容变化，QML 换图时会重新加载。先保存映射再清理旧图，写入失败仍可使用上次的图标。
        config["deviceIcons"] = icons;
        if (!save(config, error)) {
            if (!path.isEmpty() && path != previous)
                QFile::remove(path);
            return false;
        }
        if (!previous.isEmpty() && previous != path)
            QFile::remove(previous);
        refresh();
        return true;
    }
    if (action == "desktopSettings") {
        // 关闭窗口和打开收件目录要使用刚刚保存的值，会话快照可能仍在等待下一次刷新。
        return QVariantMap { { "closeAction", v.value("closeAction", "ask") }, { "inbox", m_transfer->inbox() },
            { "defaultInbox", QDir(m_dir).absoluteFilePath("Inbox") } };
    }
    if (action == "inspectCard")
        return Transport::inspectCard(args.value("card").toString(), error);
    if (action == "pairAddress") {
        auto host = args.value("host").toString();
        auto port = args.value("port", 48320);
        if (args.contains("address")) {
            host = args.value("address").toString().trimmed();
            if (host.startsWith('[')) {
                const auto end = host.indexOf(']');
                const auto tail = host.mid(end + 1);
                if (end < 2 || (!tail.isEmpty() && !tail.startsWith(':')))
                    return failure(error, "请输入 [IPv6]:端口 或 IPv4:端口");
                if (!tail.isEmpty())
                    port = tail.mid(1);
                host = host.mid(1, end - 1);
            } else if (host.count(':') == 1) {
                const auto split = host.indexOf(':');
                port = host.mid(split + 1);
                host.truncate(split);
            }
        }
        if (!validNumber(port, 1, 65535))
            return failure(error, "请输入对方的网络 IP 和端口");
        return m_net->pairAddress(host, quint16(port.toUInt()), error);
    }
    const auto channelId = args.value("channelId").toString();
    if (action == "addChannelPath")
        return m_net->savePath(id, {}, args, error);
    if (action == "saveChannelPath" || action == "removeChannelPath" || action == "selectChannelPath"
        || action == "testChannelSpeed") {
        if (id.isEmpty() || channelId.isEmpty())
            return failure(error, "请选择设备及其通道");
        if (action == "saveChannelPath")
            return m_net->savePath(id, channelId, args, error);
        if (action == "removeChannelPath")
            return m_net->removePath(id, channelId, error);
        if (action == "selectChannelPath")
            return m_net->selectPath(id, channelId, error);
        return m_net->testSpeed(id, channelId, error);
    }
    if (action == "testAllChannelSpeeds")
        return m_net->testSpeed(id, {}, error);
    if (action == "createInvite")
        return m_net->createInvite(v.value("name").toString(), args.value("host").toString(), error);
    if (action == "requestPair") {
        const auto card = args.value("card").toString();
        // 先解析卡片中的设备身份与范围，解析失败直接把错误交回界面。
        const auto info = Transport::inspectCard(card, error);
        if (info.isEmpty())
            return false;
        if (info.value("scope") != m_scope)
            return failure(error, "邀请属于另一个网络范围");
        // 本地白名单批准在拨号前完成，配对协议接下来仍要验证对端。
        if (!admit(info.value("id").toString()))
            return false;
        return m_net->requestPair(card, v.value("name").toString(), error);
    }
    if (action == "answerPair") {
        const bool allowed = args.value("allow").toBool();
        for (const auto &pending : m_net->pairRequests()) {
            auto req = pending.toMap();
            // 申请编号用来找到这一次待批请求，加入名单的是请求里的设备 UUID。
            if (req.value("requestId") == id && allowed && !admit(req.value("id").toString()))
                return false;
        }
        return m_net->answerPair(id, allowed, error);
    }
    if (action == "saveLocal" || action == "removeEndpointChoice") {
        auto history = endpointHistory(v, v.value("endpointHistory").toMap());
        if (action == "removeEndpointChoice") {
            const auto field = args.value("field").toString();
            const auto value = args.value("value").toString();
            auto choices = history.value(field).toStringList();
            if (!endpointFields.contains(field) || value.isEmpty() || !choices.removeAll(value))
                return failure(error, "未找到这个已保存的地址或端口");
            history[field] = choices;
            args.clear();
            if (endpointValue(v, field) == value) {
                // 删除选中项时恢复自动值。监听地址必须始终是一个有效地址。
                if (field == "host")
                    args[field] = "0.0.0.0";
                else if (field == "networkHost")
                    args[field] = QString();
                else
                    args[field] = 0;
            }
        }
        if (args.contains("pairMode") && !QStringList { "prompt", "auto", "manual" }.contains(args.value("pairMode").toString()))
            return failure(error, "请选择有效的配对方式");
        for (const auto &key : { "allowIndirectTrust", "trustAllIndirect" })
            if (args.contains(key) && args.value(key).metaType().id() != QMetaType::Bool)
                return failure(error, "信任选项必须是布尔值");
        if (args.contains("closeAction")
            && !QStringList { "ask", "quit", "tray" }.contains(args.value("closeAction").toString()))
            return failure(error, "请选择有效的关闭行为");
        // 旧版命令也按同一规则换算。多个外观字段在同一份 settings.json 中一起提交。
        if (args.contains("compact")) {
            const bool compact = args.take("compact").toBool();
            if (!args.contains("fontSize"))
                args["fontSize"] = compact ? 12 : 14;
        }
        if ((args.contains("themeMode")
                && !QStringList { "system", "light", "dark" }.contains(args.value("themeMode").toString()))
            || (args.contains("fontSize") && !validNumber(args.value("fontSize"), 12, 22))
            || (args.contains("sidebarWidth") && !validNumber(args.value("sidebarWidth"), 140, 480))
            || (args.contains("backgroundOpacity") && !validNumber(args.value("backgroundOpacity"), 0, 100))
            || (args.contains("backgroundBlur") && !validNumber(args.value("backgroundBlur"), 0, 100)))
            return failure(error, "外观设置超出可选范围");
        if (args.contains("accentColor")) {
            const auto color = QColor::fromString(args.value("accentColor").toString());
            if (!color.isValid() || color.alpha() != 255)
                return failure(error, "请选择有效的主题色");
            args["accentColor"] = color.name();
        }
        if (args.contains("chatBackground") && !args.value("chatBackground").toString().isEmpty()) {
            // 文件对话框给出本地 URL。保存前确认能解码；再次编辑其他外观选项无需重读壁纸。
            const auto source = localPath(args.value("chatBackground").toString());
            if (!QFileInfo(source).isAbsolute() || !QImageReader(source).canRead())
                return failure(error, "无法读取这张背景图片");
            args["chatBackground"] = QUrl::fromLocalFile(source).toString(QUrl::FullyEncoded);
        }
        const auto fieldCount = args.size();
        for (const auto &rule : refreshRules) {
            if (!args.contains(rule.field))
                continue;
            const auto interval = args.take(rule.field);
            if (!rule.accepts(interval))
                return failure(error, "刷新间隔超出可选范围");
            v[rule.field] = interval.toInt();
        }
        for (const auto &k : { "themeMode", "fontFamily", "fontSize", "accentColor", "chatBackground",
                 "backgroundOpacity", "backgroundBlur", "sidebarWidth", "sidebarCollapsed", "language", "closeAction" })
            if (args.contains(k))
                v[k] = args.take(k);
        if (fieldCount && args.isEmpty()) {
            // 外观与刷新设置只影响本范围，无须重新绑定监听端口或向邻居通告拓扑。
            config["local"] = v;
            if (!save(config, error))
                return false;
            refresh();
            return true;
        }
        for (const auto &k : { "name", "host", "port", "listen", "relay", "forwardAllow",
                 "whitelistEnabled", "whitelist", "networkHost", "networkPort", "forwardAny", "pairMode",
                 "allowIndirectTrust", "trustAllIndirect" })
            if (args.contains(k))
                v[k] = args.value(k);
        if (v.value("name").toString().trimmed().isEmpty() || v.value("name").toString().size() > 100
            || !validNumber(v.value("port"), 0, 65535) || QHostAddress(v.value("host").toString()).isNull())
            return failure(error, "请填写设备名、有效的监听 IP 和端口");
        const auto networkHost = v.value("networkHost").toString().trimmed();
        const QHostAddress ip(networkHost);
        if ((!networkHost.isEmpty() && (ip.isNull() || wildcard(ip) || ip.isMulticast() || ip.isBroadcast()))
            || !validNumber(v.value("networkPort", 0), 0, 65535))
            return failure(error, "请填写可供对方连接的网络 IP 和端口");
        // 配额在设置中按 MiB 输入，限制上界以便随后换算为 qint64 字节数。
        if (args.contains("quotaMiB")
            && !validNumber(args["quotaMiB"], 0, std::numeric_limits<qint64>::max() / 1048576))
            return failure(error, "暂存配额超出范围");
        for (const auto &g : v.value("forwardAllow").toList()) {
            auto r = g.toMap();
            auto a = r.value("from").toString(), b = r.value("to").toString();
            if (a == b || QUuid(a).isNull() || QUuid(b).isNull())
                return failure(error, "请选择两个不同的转发端点");
        }
        auto folder = localPath(args.value("inbox", m_transfer->inbox()).toString());
        if (args.contains("inbox") && (folder.isEmpty() || !QDir().mkpath(folder) || !QFileInfo(folder).isWritable()))
            return failure(error, "收件目录无法写入");
        // 用户可在初次监听失败后重试同一地址；编辑名称或授权不会触发重试。
        bool changed = v.value("host") != local().value("host") || v.value("port") != local().value("port")
            || v.value("listen") != local().value("listen");
        const bool retry = (args.contains("host") || args.contains("port") || args.contains("listen"))
            && v.value("listen").toBool() && !m_net->port();
        const auto previousStatus = m_listenStatus;
        if ((changed || retry) && !listen(v, error)) {
            if (m_net->port() || !local().value("listen").toBool())
                m_listenStatus = previousStatus;
            refresh();
            return false;
        }
        v["endpointHistory"] = endpointHistory(v, history);
        config["local"] = v;
        if (!save(config, error)) {
            // 若设置写盘失败，尝试恢复之前的监听参数，界面仍使用已保存的配置。
            if (changed) {
                QString ignored;
                listen(local(), &ignored);
            }
            return false;
        }
        if (args.contains("inbox") && !m_transfer->setInbox(folder, error))
            return false;
        if (changed || args.contains("networkHost") || args.contains("networkPort"))
            m_net->setAdvertisedEndpoint(advertisedAddress(v), quint16(v.value("networkPort").toUInt()));
        if (args.contains("quotaMiB"))
            m_transfer->setQuotaBytes(args.value("quotaMiB").toLongLong() * 1048576);
        // 把成功保存的白名单、转发授权和路由规则交给仍在运行的服务。
        m_net->setPairingPolicy(v.value("pairMode", "prompt").toString(), v.value("name").toString());
        m_net->setAllowlist(v.value("whitelistEnabled").toBool(), v.value("whitelist").toStringList());
        m_top->configure(v);
        m_router->configure(config.value("routes").toMap());
    } else if (action == "addChannel") {
        auto card = args.value("card").toString().trimmed();
        bool direct = args.value("direct", true).toBool();
        auto info = Transport::inspectCard(card, error);
        if (info.isEmpty())
            return false;
        if (info.value("scope") != m_scope)
            return failure(error, "身份卡属于另一个网络范围");
        auto host = args.value("host").toString().trimmed();
        auto port = args.value("port", 48320);
        if (!host.isEmpty() && !validNumber(port, 1, 65535))
            return failure(error, "请输入有效的对方监听端口");
        auto remote = info.value("id").toString();
        if (direct && !host.isEmpty()) {
            // 地址覆盖和固定公钥一起提交，输入有误时保留已有邻居配置。
            info["host"] = host;
            info["port"] = port;
            card = QString::fromUtf8(
                QJsonDocument(QJsonObject::fromVariantMap(info)).toJson(QJsonDocument::Compact));
        }
        // direct 决定是否同时创建邻居。只导入终端身份时，可经其他设备中继到达对方。
        if (!admit(remote) || !m_net->importCard(card, direct, error))
            return false;
        m_top->configure(local());
        if (direct)
            m_net->connectPeer(remote);
    } else if (action == "removeDevice") {
        return removeDevice(id, error);
    } else if (action == "removeChannel" || action == "blockChannel" || action == "saveChannel"
        || action == "saveChannelDefaults") {
        // 删除直接通道只交给连接层，传输库里的收件人、历史和回执按原设备 UUID 保留。
        if (action == "removeChannel") {
            if (!m_net->removeChannel(id, error))
                return false;
        }
        if (action == "blockChannel") {
            if (!m_net->setBlocked(id, args.value("blocked", true).toBool(), error))
                return false;
        }
        if (action == "saveChannel" || action == "saveChannelDefaults") {
            auto p = action == "saveChannel" ? m_net->policy(id) : v.value("channelDefaults").toMap();
            // 以现有策略为底，用本次请求带来的字段逐项覆盖，再验证整份配置。命令也接受局部更新。
            const auto edit = args.value("policy").toMap();
            for (auto i = edit.begin(); i != edit.end(); ++i)
                p[i.key()] = i.value();
            if (!QStringList { "keep", "poll", "demand" }.contains(p.value("strategy", "keep").toString())
                || !validNumber(p.value("pollSeconds", 300), 1, 86400))
                return failure(error, "请检查建连策略和轮询间隔");
            for (const auto &k : { "sendLimitMiB", "receiveLimitMiB", "sendRateKiB", "receiveRateKiB" })
                if (!validNumber(p.value(k, 0), 0, 2147483647))
                    return failure(error, "请输入非负的通道限额");
            for (const auto &k : { "sendLimitByKindMiB", "receiveLimitByKindMiB" }) {
                auto limits = p.value(k).toMap();
                for (auto it = limits.begin(); it != limits.end(); ++it)
                    if (!validNumber(it.value(), 0, 2147483647))
                        return failure(error, "分类限额超出范围");
            }
            if (action == "saveChannelDefaults") {
                // 自动接收逐台授权，通道默认模板不继承这项许可。
                p.remove("autoAccept");
                v["channelDefaults"] = p;
                config["local"] = v;
                if (!save(config, error))
                    return false;
                m_net->setChannelDefaults(p);
                refresh();
                return true;
            }
            if (!m_net->setPolicy(id, p, error))
                return false;
            if (edit.contains("autoAccept"))
                m_transfer->setAutoAccept(id, edit.value("autoAccept").toBool());
        }
        // 通道变更会改变图上可用的边，路由器随即复核正在使用的路径。
        m_top->configure(local());
        m_router->configure(config.value("routes").toMap());
    } else if (action == "setAutoAccept") {
        if (!known(id))
            return failure(error, "请先核对设备身份");
        m_transfer->setAutoAccept(id, args.value("allow").toBool());
    } else if (action == "testConnection")
        return m_net->testConnection(id, error);
    else if (action == "connectChannel")
        m_net->connectPeer(id);
    else if (action == "probe")
        return m_top->probe();
    else if (action == "saveRoute") {
        if (QUuid(id).isNull() || id == m_net->identity().id())
            return failure(error, "目标设备无效");
        // 检查的是中继 UUID 列表。源和目标由引擎补齐，因此最多再允许四个不同的中间节点。
        auto valid = [&](const QVariant &value) {
            auto ids = strings(value);
            return ids.size() <= 4 && !ids.contains(id) && !ids.contains(m_net->identity().id())
                && QSet<QString>(ids.begin(), ids.end()).size() == ids.size()
                && std::all_of(ids.begin(), ids.end(), [](const auto &s) { return !QUuid(s).isNull(); });
        };
        if (!valid(args["required"]))
            return failure(error, "必经路径包含无效或重复设备");
        auto prefs = args.value("preferred").toList();
        for (const auto &p : prefs)
            if (!valid(p))
                return failure(error, "偏好路径包含无效或重复设备");
        // 如果同时要求直连和必经中继，任何路径都无法满足，直接给出配置错误。
        if (args.value("directOnly").toBool() && !strings(args["required"]).isEmpty())
            return failure(error, "仅直连模式不能包含必经中继");
        auto rules = config.value("routes").toMap();
        args.remove("id");
        rules[id] = args;
        config["routes"] = rules;
        if (!save(config, error))
            return false;
        // 规则保存后先重查当前路径，再唤醒队列中的原任务。
        m_router->configure(rules);
        m_transfer->wake();
    } else if (action == "saveGroup" || action == "deleteGroup") {
        auto groups = config.value("groups").toMap();
        const auto gid = id.isEmpty() ? uuid() : id;
        if (action == "saveGroup") {
            // 设备组合是可编辑的通讯录。发件时另外保存当时的实际收件人名单。
            auto members = strings(args.value("members"));
            members.removeDuplicates();
            if (args.value("name").toString().trimmed().isEmpty() || members.isEmpty())
                return failure(error, "请填写组合名称并勾选设备");
            groups[gid] = QVariantMap { { "id", gid }, { "name", args.value("name").toString().trimmed() },
                { "members", members } };
        } else
            groups.remove(gid);
        config["groups"] = groups;
        if (!save(config, error))
            return false;
        refresh();
        return gid;
    } else if (action == "sendDraft") {
        const QString submission = args.value("submissionId").toString();
        // 进程可能在事务提交后、界面清空草稿前退出。先确认旧消息，避免重新创建长文本和发送任务。
        if (!submission.isEmpty()) {
            QString lookupError;
            if (m_transfer->draftSubmitted(submission, &lookupError))
                return true;
            if (!lookupError.isEmpty())
                return failure(error, lookupError);
        }
        // 收件人取自本次草稿。后续更改界面过滤器或设备组合不会改动已经排队的名单。
        auto targets = strings(args.value("recipients"));
        // 按设备 UUID 去重，同一设备出现在多个选项中也只建立一份投递。
        targets.removeDuplicates();
        for (const auto &n : targets)
            // 每个目标都要是有效 UUID，且不能把本机加进自己的发件任务。
            if (QUuid(n).isNull() || n == m_net->identity().id())
                return failure(error, "收件人编号无效");
            else if (m_net->isForgotten(n))
                return failure(error, "请先核对设备身份");
        QStringList paths;
        for (const auto &p : strings(args.value("files")))
            // 附件路径沿用用户的选择顺序，将 QML 的 file: URL 还原成可由 QFile 打开的路径。
            paths.append(localPath(p));
        auto text = args.value("text").toString();
        // QTemporaryFile 默认析构时删除。长文本在成功加入发件箱前仍是临时草稿。
        QTemporaryFile longText(m_dir + "/drafts/message-XXXXXX.txt");
        if (args.value("textAsFile").toBool() && !text.isEmpty()) {
            // 按 UTF-8 写出完整正文，后续摘要和文件大小都以这份字节内容为准。
            const auto bytes = text.toUtf8();
            if (!QDir().mkpath(m_dir + "/drafts") || !longText.open() || longText.write(bytes) != bytes.size()
                || !longText.flush())
                return failure(error, "无法保存待发的文本附件");
            // 把文本文件排在其他附件之前，清空正文后只投递一份内容。
            paths.prepend(longText.fileName());
            longText.close();
            text.clear();
        }
        // enqueue 返回消息编号表示本地发件箱已受理。远端送达要看该收件人的最终回执。
        if (m_transfer->enqueue(targets, text, paths, error, submission).isEmpty())
            return false;
        // 现在发件箱会继续从磁盘读这个文件，离开函数时要保留它。
        longText.setAutoRemove(false);
    } else if (action == "androidSubmissionStatus") {
        QString lookupError;
        const bool submitted = m_transfer->draftSubmitted(args.value("submissionId").toString(), &lookupError);
        if (!lookupError.isEmpty()) {
            *error = lookupError;
            return {}; // 原生层须保留待确认的提交号，稍后再查。
        }
        return submitted;
    } else if (action == "releaseAndroidSource")
        return m_transfer->releaseImportedSource(
            args.value("path").toString(), m_androidShareRoot, m_profileRoot, error);
    else if (action == "accept")
        m_transfer->decide(peer, id, args.value("allow").toBool());
    else if (action == "retry")
        m_transfer->retry(id, peer);
    else if (action == "pause")
        m_transfer->pause(id, peer);
    else if (action == "cancel")
        m_transfer->cancel(id, peer);
    else if (action == "forceDeleteMessage") {
        if (!m_transfer->forceDelete(args.value("sender").toString(), id, error))
            return false;
    } else if (action == "forceClearHistory") {
        if (!m_transfer->forceClear(error))
            return false;
    } else if (action == "scanInbox" || action == "flattenInbox") {
        m_transfer->scanInbox(action == "flattenInbox");
        return true;
    } else if (action == "clearHistory" || action == "removeReceived") {
        if (!m_transfer->cleanup(action, error))
            return false;
    } else if (action == "clearCache") {
        QSet<QString> keep;
        // 保留界面尚未发送的附件，按所在平台的文件名规则比较绝对路径。
        for (const auto &draft : strings(args.value("keep")))
            keep.insert(fileKey(localPath(draft)));
        for (const auto &entry : m_transfer->history())
            for (const auto &it : entry.toMap().value("items").toList()) {
                const auto path = it.toMap().value("path").toString();
                if (!path.isEmpty())
                    keep.insert(fileKey(path));
            }
        QDir drafts(m_dir + "/drafts");
        const QFileInfo cacheDir(drafts.absolutePath());
        if (cacheDir.isJunction() || cacheDir.isSymLink())
            return failure(error, "缓存目录已重定向，请检查资料目录");
        // 传输库仍引用的源文件也要保留，包括还没结束的任务。
        for (const auto &path : m_transfer->referencedFiles())
            keep.insert(fileKey(path));
        for (const auto &f :
            drafts.entryInfoList({ "clipboard-*.png", "message-*.txt" }, QDir::Files | QDir::NoSymLinks)) {
            if (!keep.contains(fileKey(f.absoluteFilePath())) && !QFile::remove(f.absoluteFilePath()))
                return failure(error, "部分缓存图片无法清理");
        }
    } else
        return failure(error, "未知操作 " + action);
    refresh();
    return true;
}

bool Engine::removeDevice(const QString &id, QString *error) {
    const auto peers = m_net->peers();
    if (id == m_net->identity().id() || std::none_of(peers.cbegin(), peers.cend(),
            [&](const QVariant &p) { return p.toMap().value("id").toString() == id; })) {
        *error = QStringLiteral("设备身份尚未导入");
        return false;
    }
    // 先撤回独立存储的授权，再提交身份删除。如果其中一项写入失败，设备仍在列表中，可以重试。
    if (!m_transfer->revokeDevice(id, error))
        return false;
    auto config = m_config, v = local();
    auto whitelist = v.value("whitelist").toStringList();
    if (whitelist.removeAll(id))
        v["whitelist"] = whitelist;
    auto grants = v.value("forwardAllow").toList();
    if (grants.removeIf([&](const QVariant &row) {
            const auto pair = row.toMap();
            return pair.value("from") == id || pair.value("to") == id;
        }))
        v["forwardAllow"] = grants;
    config["local"] = v;
    auto groups = config.value("groups").toMap();
    for (auto &entry : groups) {
        auto group = entry.toMap();
        auto members = group.value("members").toStringList();
        if (members.removeAll(id)) {
            group["members"] = members;
            entry = group;
        }
    }
    if (config.contains("groups"))
        config["groups"] = groups;
    auto routes = config.value("routes").toMap();
    routes.remove(id);
    for (auto &entry : routes) {
        auto rule = entry.toMap();
        auto preferred = rule.value("preferred").toList();
        // 其他收件人的必经链保持原约束，避免删除中继意外放开未授权的替代路径。
        if (preferred.removeIf([&](const QVariant &chain) { return chain.toStringList().contains(id); })) {
            rule["preferred"] = preferred;
            entry = rule;
        }
    }
    if (config.contains("routes"))
        config["routes"] = routes;
    auto icons = config.value("deviceIcons").toMap();
    const auto icon = deviceIconPath(m_dir, id, icons.take(id).toString());
    if (config.contains("deviceIcons"))
        config["deviceIcons"] = icons;
    if (config != m_config && !save(config, error))
        return false;
    const QFileInfo folder(m_dir + "/device-icons");
    if (!icon.isEmpty() && !folder.isSymLink() && !folder.isJunction())
        QFile::remove(icon);
    m_net->setAllowlist(v.value("whitelistEnabled").toBool(), whitelist);
    const bool removed = m_net->removeDevice(id, error);
    m_diagnostics.remove(id);
    m_top->configure(v);
    m_router->configure(routes);
    m_transfer->wake();
    refresh();
    return removed;
}

QVariantMap Engine::state() const {
    auto v = withRefreshDefaults(local());
    v["endpointHistory"] = endpointHistory(v, v.value("endpointHistory").toMap());
    auto self = m_net->identity().id();
    v["id"] = self;
    v["fingerprint"] = m_net->identity().fingerprint();
    v["actualPort"] = m_net->port();
    v["scope"] = m_scope;
    v["draftDirectory"] = m_dir + "/drafts";
    v["identityCard"] = m_net->card(v.value("name").toString(), v.value("host").toString());
    v["listenStatus"] = m_listenStatus;
    v["pairStatus"] = m_net->pairStatus();
    if (!v.contains("pairMode"))
        v["pairMode"] = "prompt";
    for (const auto &key : { "allowIndirectTrust", "trustAllIndirect" })
        v[key] = v.value(key, false).toBool();
    v["inbox"] = m_transfer->inbox();
    v["defaultInbox"] = QDir(m_dir).absoluteFilePath("Inbox");
    // 快照把字节换回 MiB，设置框可以直接显示和编辑。
    v["quotaMiB"] = m_transfer->quotaBytes() / 1048576;
    auto graph = m_top->graph(), known = m_top->known();
    QVariantMap devices;
    // 历次发现的成员可继续显示名称；是否出现在当前图与是否信任分别记录。
    for (auto it = known.begin(); it != known.end(); ++it) {
        auto n = it.value().toMap();
        devices[it.key()] = QVariantMap { { "id", it.key() }, { "name", n.value("name") },
            { "online", graph.contains(it.key()) }, { "direct", false }, { "trusted", false } };
    }
    QVariantList channels, edges;
    for (auto &entry : m_net->peers()) {
        auto p = entry.toMap();
        auto id = p.value("id").toString();
        p["trusted"] = true;
        p["autoAccept"] = m_transfer->autoAccept(id);
        auto policy = p.value("policy").toMap();
        policy["autoAccept"] = p["autoAccept"];
        p["policy"] = policy;
        // 对端声明来自该设备保存的拓扑记录；缺少声明时，生效规则会显示等待同步。
        auto remote = known.value(id).toMap().value("links").toMap().value(self).toMap();
        p["remotePolicy"] = remote;
        auto effective = [](const QVariantMap &from, const QVariantMap &to) {
            auto e = Routes::permission(from, to, "file", 0);
            return QVariantMap { { "allowed", e.allowed }, { "reason", e.reason },
                { "rateKiB", e.rate / 1024 }, { "limitMiB", e.limit / 1048576 } };
        };
        // 计算接收方向时交换双方，使用同一个权限函数核对各自的收、发设置。
        p["effective"]
            = QVariantMap { { "send", effective(policy, remote) }, { "receive", effective(remote, policy) } };
        if (!p.value("online").toBool() && m_diagnostics.contains(id))
            p["status"] = m_diagnostics[id];
        QStringList addresses;
        for (const auto &addr : p.value("endpoints").toList()) {
            const auto ep = addr.toMap();
            addresses.append(
                QStringLiteral("%1 · %2").arg(ep.value("host").toString(), ep.value("port").toString()));
        }
        p["endpoints"] = addresses;
        devices[id] = p;
    }
    devices[self] = QVariantMap { { "id", self }, { "name", v.value("name") }, { "online", true },
        { "trusted", true } };
    const auto icons = m_config.value("deviceIcons").toMap();
    const auto exchanges = m_top->indirectTrustStatus();
    for (auto it = devices.begin(); it != devices.end(); ++it) {
        auto device = it.value().toMap();
        if (it.key() != self && !device.value("direct").toBool()) {
            const auto member = graph.value(it.key()).toMap();
            device["forgotten"] = m_net->isForgotten(it.key());
            if (!device.value("trusted").toBool())
                device["fingerprint"] = member.value("fingerprint");
            device["canRequestIndirectTrust"] = !device.value("forgotten").toBool() && !device.value("blocked").toBool()
                && !member.value("fingerprint").toString().isEmpty();
            device["indirectTrust"] = exchanges.value(it.key()).toMap();
        }
        // 平台取自设备自己签署的拓扑快照。旧版本、未连接设备和未识别的声明使用通用图标。
        const auto platform = known.value(it.key()).toMap().value("platform").toString();
        device["platform"] = QStringList { "windows", "linux", "android" }.contains(platform)
            ? platform
            : QStringLiteral("unknown");
        const auto path = deviceIconPath(m_dir, it.key(), icons.value(it.key()).toString());
        device["customIcon"]
            = path.isEmpty() ? QString() : QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded);
        // 通道和收件人共用图标。通道先取直连状态，再为收件人计入经其他设备可达的情况。
        if (device.value("direct").toBool())
            channels.append(device);
        device["online"] = device.value("online").toBool() || graph.contains(it.key());
        it.value() = device;
    }
    for (auto it = graph.begin(); it != graph.end(); ++it) {
        auto a = it.key();
        auto links = it.value().toMap().value("links").toMap();
        for (auto j = links.begin(); j != links.end(); ++j) {
            auto b = j.key();
            // 按 UUID 排序只绘制每对设备一次，箭头方向随后按两端记录的拨号结果确定。
            if (a >= b)
                continue;
            auto l = j.value().toMap(), back = graph.value(b).toMap().value("links").toMap().value(a).toMap();
            if (back.isEmpty())
                continue;
            auto evidence = l.value("outEvidence").toString(), reverse = back.value("outEvidence").toString();
            bool ab = evidence.contains("成功"), ba = reverse.contains("成功");
            edges.append(QVariantMap { { "from", !ab && ba ? b : a }, { "to", !ab && ba ? a : b },
                { "both", ab && ba }, { "style", l.value("strategy", "keep") },
                { "detail",
                    QStringLiteral("%1 → %2：%3\n%2 → %1：%4")
                        .arg(devices[a].toMap().value("name").toString(),
                            devices[b].toMap().value("name").toString(), evidence, reverse) } });
        }
    }
    QVariantList messages, requests;
    for (const auto &entry : m_transfer->history()) {
        auto msg = entry.toMap();
        msg["sender"] = msg.value("senderId");
        msg["recipientIds"] = msg.value("recipients");
        msg["time"]
            = QDateTime::fromMSecsSinceEpoch(msg.value("createdMs").toLongLong()).toString("MM-dd HH:mm");
        auto items = msg.value("items").toList();
        for (auto &it : items) {
            auto f = it.toMap();
            // 先用图片头读取尺寸和格式，符合预览范围的文件才把路径交给 QML。
            if (f.value("kind") == "image" && !f.value("path").toString().isEmpty()) {
                QImageReader reader(f.value("path").toString());
                auto size = reader.size();
                if (size.isValid() && qint64(size.width()) * size.height() <= 16000000
                    && QList<QByteArray> { "png", "jpeg", "bmp", "webp" }.contains(reader.format()))
                    f["thumbnail"] = f.value("path");
            }
            it = f;
        }
        msg["items"] = items;
        QVariantList deliveries;
        for (auto &d : msg.value("deliveries").toList()) {
            auto row = d.toMap();
            row["peer"] = row.value("recipientId");
            row["detail"]
                = row.value("reason").toString().isEmpty() ? row.value("routeReason") : row.value("reason");
            // 保留机器可读的状态码供按钮判断，另存中文状态名供显示。
            row["code"] = row.value("state");
            row["state"] = stateName(row["code"].toString());
            // 历史队列也可能带有 1.2.0 保存的等待原因。先在原始快照中识别，再翻译显示文本。
            const QString detail = row.value("detail").toString();
            const auto target = devices.value(row.value("peer").toString()).toMap();
            row["needsIdentityTrust"] = !target.isEmpty() && !target.value("direct").toBool()
                && !target.value("blocked").toBool() && !target.value("forgotten").toBool()
                && (row.value("code") == "waiting" || row.value("code") == "pending")
                && (detail == QStringLiteral("等待核对终端身份卡") || detail == QStringLiteral("需双方核对终端身份卡")
                    || !target.value("trusted").toBool());
            if (!row.value("path").toString().isEmpty())
                row["path"] = row.value("path").toString().split(" → ");
            auto total = row.value("totalBytes").toLongLong();
            // 进度分子是对端已确认的字节数。总大小为零时，是否完成由回执状态表示。
            row["progress"] = total ? double(row.value("confirmedBytes").toLongLong()) / total : 0;
            deliveries.append(row);
        }
        msg["deliveries"] = deliveries;
        messages.append(msg);
        for (auto &r : msg.value("requests").toList()) {
            auto q = r.toMap();
            q["id"] = q.value("itemId");
            q["peer"] = q.value("senderId");
            requests.append(q);
        }
    }
    QVariantList pairing;
    for (const auto &p : m_net->pairRequests()) {
        auto r = p.toMap();
        // 界面用 peerId 展示对方身份，用 id 回复特定申请，两个编号用途不同。
        r["peerId"] = r.value("id");
        r["id"] = r.value("requestId");
        pairing.append(r);
    }
    return { { "local", v }, { "pairRequests", pairing }, { "indirectTrustRequests", m_top->indirectTrustRequests() },
        { "devices", devices.values() },
        { "channels", channels }, { "edges", edges }, { "messages", messages }, { "requests", requests },
        { "groups", m_config.value("groups").toMap().values() },
        { "routes", m_config.value("routes").toMap() }, { "probeStatus", m_top->status() } };
}
