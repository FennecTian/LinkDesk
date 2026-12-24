// 直接邻居的连接入口。Engine 通过身份卡建立信任，通过 ready 和 received 接入拓扑与传输。
#pragma once

#include "identity.h"
#include "../protocol/ProtocolClock.h"
#include <QCborMap>
#include <QNetworkProxy>
#include <QObject>
#include <QVariantList>
#include <functional>
#include <memory>

// 身份、已确认的直接邻居、会话和拨号策略由本引擎线程统一管理。
class Transport : public QObject {
    Q_OBJECT
public:
    // 解析器只在启用了代理的路径上运行，可能由后台线程调用。结果不写入设备资料。
    using ProxyLookup = std::function<QList<QNetworkProxy>(const QNetworkProxyQuery &)>;
    explicit Transport(QObject *parent = nullptr, ProxyLookup lookup = QNetworkProxyFactory::systemProxyForQuery);
    ~Transport() override;
    // directory 是一个范围的资料目录，调用者持有引擎锁。多个范围可显式共用 identityDirectory。
    bool open(const QString &directory, QString *error, const QString &identityDirectory = { });
    // 在 open() 前指定网络范围。两个 socket 即使通过 TLS，也要在 HELLO 中核对相同的范围。
    void setScope(const QString &scope);
    // port 传 0 时由系统分配端口，port() 返回实际监听值。stopListening() 只停止接收新连接。
    bool listen(const QString &address, quint16 port, QString *error);
    void stopListening();
    void setAdvertisedEndpoint(const QString &host, quint16 port);
    quint16 port() const;
    const Identity &identity() const;
    // 通过可信渠道双向交换资料。direct=false 只固定终端身份，绝不新增拨号邻边。
    QString card(const QString &name, const QString &host = { }) const;
    // 从卡内证书重新计算 UUID 和公钥指纹。返回值供界面展示，双方使用者通过可信渠道核对完整指纹。
    static QVariantMap inspectCard(const QString &card, QString *error);
    // 邀请仅存在本机内存，有效期五分钟。发起者核对邀请指纹后申请，邀请方逐条核对、批准。
    QString createInvite(const QString &name, const QString &host, QString *error);
    // 申请方先固定邀请里的公钥，再连接邀请地址。返回 true 表示已开始拨号，审批结果随后到达。
    bool requestPair(const QString &invite, const QString &localName, QString *error);
    // 地址配对先建立只允许配对控制帧的 TLS 会话，批准前不会添加邻居或接收业务。
    void setPairingPolicy(const QString &mode, const QString &localName);
    bool pairAddress(const QString &host, quint16 port, QString *error);
    QString pairStatus() const;
    QVariantList pairRequests() const; // requestId, id, name, fingerprint, host
    // requestId 对应一条仍在等待审批的 TLS 连接。批准后，本机保存申请方的卡并给该连接回信。
    bool answerPair(const QString &requestId, bool allow, QString *error);
    bool importCard(const QString &card, bool direct, QString *error);
    // 删除直接通道会关闭相关连接、清理地址和方向记录，终端公钥仍可用于中继路径上的身份核验。
    bool removeChannel(const QString &id, QString *error);
    // 撤销本范围的配对及所有通道；只记已删除的 UUID，避免拓扑广播或自动审批恢复信任。
    bool removeDevice(const QString &id, QString *error);
    bool isForgotten(const QString &id) const;
    bool isDirect(const QString &id) const; // 包含已暂停的直邻，不能改走间接身份交换。
    // 普通路径使用源地址/端口绑定套接字。incomingOnly 仅接受已配对公钥的入站连接，可随时切换。
    bool savePath(const QString &id, const QString &channelId, const QVariantMap &changes, QString *error);
    bool removePath(const QString &id, const QString &channelId, QString *error);
    bool selectPath(const QString &id, const QString &channelId, QString *error);
    // 空 channelId 逐条测速并优选，跳过离线的仅连入路径。两个编号都空时遍历所有设备。
    bool testSpeed(const QString &id, const QString &channelId, QString *error);
    // 把这个地址放到下一轮拨号的首位。其余地址留作后续尝试，所有地址仍核对同一个公钥。
    bool setEndpoint(const QString &id, const QString &host, quint16 port, QString *error);
    // 封禁作用于设备身份。当前直连会立即关闭，此设备的证书也不再供新建终端会话使用。
    bool setBlocked(const QString &id, bool blocked, QString *error);
    // 名单按范围由调用者持久化；更新时立即使不再获准的已有信道失效。
    void setAllowlist(bool enabled, const QStringList &ids);
    // 创建直接通道时复制一份默认策略。调整默认值只影响之后新建或重新启用的通道。
    void setChannelDefaults(const QVariantMap &values);
    // 按本地封禁及白名单判断编号是否获准参与本范围，供中继判断远端终端使用。
    bool permitsIdentity(const QString &id) const;
    // 策略字段 strategy=keep/poll/demand, dial=bool, pollSeconds=int。其余字段原样保存。
    bool setPolicy(const QString &id, const QVariantMap &policy, QString *error);
    QVariantMap policy(const QString &id) const;
    // 返回 DER 证书，供上层验签或固定终端公钥。查不到可用证书时返回空字节串。
    QByteArray trustedCertificate(const QString &id) const;
    QVariantList peers() const; // 含 id, name, fingerprint, direct, online, blocked, policy, endpoints
    // neighbors() 列出允许直连的已配对设备，其中可能有离线设备。onlinePeers() 列出仲裁后有连接的设备。
    QStringList neighbors() const;
    QStringList onlinePeers() const;
    bool isOnline(const QString &id) const;
    // 只有已协商的单跳路径使用连接时钟。旧邻居和多跳路径都保留 UTC 到期时间。
    ProtocolClock::Reference outgoingClock(const QString &target) const;
    ProtocolClock::Reference incomingClock(const QString &peer) const;
    // 常规按需拨号遵守 dial；probe=true 用于主动实测已配置端点。
    void connectPeer(const QString &id, bool probe = false);
    bool testConnection(const QString &id, QString *error);
    // 多轮探测和文件任务分别持有信道；release 只移除对应占用。
    void hold(const QString &id, const QString &reason);
    void release(const QString &id, const QString &reason);
    // 只发往已认证直邻。发送队列满时返回 false，调用者保留原消息并等待 writable。
    bool send(const QString &id, const QCborMap &frame);
signals:
    // ready 在 TLS、HELLO 和重复连接仲裁全部通过后发出，此时可以向该邻居提交业务帧。
    void ready(const QString &id);
    // 空闲关闭且本机仍无占用时先通知 idleReleased，再通知 lost，拓扑层据此保留上轮确认结果。
    void idleReleased(const QString &id);
    void lost(const QString &id);
    // received 的 id 是实际交付本帧的邻居。中继帧中还可能带有路径另一端的设备号。
    void received(const QString &id, const QCborMap &frame);
    // writable 提醒等待中的发送方再试。重试时仍会重新检查队列余量。
    void writable(const QString &id);
    void changed();
    void pathPolicyChanged();
    void diagnostic(const QString &id, const QString &detail);

private:
    struct State;
    std::unique_ptr<State> d;
};
