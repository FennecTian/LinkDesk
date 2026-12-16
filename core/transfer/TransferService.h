#pragma once

#include <QCborMap>
#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <memory>

// Engine 在自己的工作线程创建 TransferService，窗口操作经 Engine 转成发件或收件命令。
// 每个实例独占本机一份收发数据库。路由器取走 outgoing 帧、把已认证终端的回复交给 receive。
// 下列方法均在服务所属线程调用。整份文件的 SHA-256 由线程池计算，完成后由服务线程更新数据库。
class TransferService final : public QObject {
    Q_OBJECT
public:
    explicit TransferService(QObject *parent = nullptr);
    ~TransferService() override;

    // 调用方先锁定资料目录 dataDir。open 将数据库绑定到本机 UUID，恢复上次中断的摘要和提交。
    // 返回 true 后可发送或处理来件。失败返回 false，error 非空时接收错误原因。
    bool open(QString dataDir, QString selfId, QString *error = nullptr);
    // recipients 存设备 UUID，text 按 UTF-8 计长，filePaths 指向本机源文件。
    // 消息、各单项与收件人名单在一次事务里保存。成功返回消息 UUID，失败返回空串并填写 error。
    // 持久草稿可提供自己的提交 UUID。重启后用同一编号重试时返回已入库消息，不再投递第二份。
    QString enqueue(QStringList recipients, QString text, QStringList filePaths, QString *error = nullptr,
        const QString &submissionId = { });
    bool draftSubmitted(const QString &submissionId, QString *error) const;
    // 原生层释放草稿引用后，在引擎线程检查本资料的各范围，回收应用私有目录中指定的一份源文件。
    bool releaseImportedSource(const QString &sourcePath, const QString &sourceRoot,
        const QString &profileRoot, QString *error) const;
    // 生成界面的时间线快照，按本机首次入库顺序排列。每条发件汇总原名单中各设备的已确认字节数和状态。
    QVariantList history() const;
    // clearHistory 隐藏已结束的消息，removeReceived 删除已登记的收件文件。两者均保留去重记录。
    // 数据库或文件操作失败时返回 false，具体原因写入 error。再次执行可从已记录的状态继续。
    bool cleanup(QString action, QString *error = nullptr);
    // 强删立即隐藏本机同一来源的消息并终止未完投递；已发布收件由单独的文件清理功能管理。
    bool forceDelete(QString origin, QString messageId, QString *error = nullptr);
    bool forceClear(QString *error = nullptr);
    // 草稿缓存清理需保留已入库且仍可查看或重试的出站附件。
    QStringList referencedFiles() const;
    // 已校验的附件平铺在收件根目录。切换目录后，旧记录仍关联原目录。
    QString inbox() const;
    bool setInbox(QString path, QString *error = nullptr);
    void setRefreshIntervals(int statusRefreshMs, int inboxScanSeconds);
    // 异步复核本地文件。只有明确请求整理时，才把旧版收件移到各自的收件根目录。
    void scanInbox(bool flattenLegacy = false, bool manual = true);
    // 返回暂存配额，单位为字节，0 表示仅按磁盘可用空间检查。
    qint64 quotaBytes() const;
    // senderId 是最终发件设备的 UUID。该设置控制以后抵达的附件是否直接进入空间检查。
    bool autoAccept(QString senderId) const;

public slots:
    // 路由器核验端点身份后传入 senderId。receive 以这个 UUID 查找来件或出站投递的收件人。
    void receive(QString senderId, QCborMap frame);
    // 回复某个待确认附件。allow 为 true 时仍需通过磁盘与配额检查，重复点击以数据库现状为准。
    void decide(QString senderId, QString itemId, bool allow);
    // 重新调度原消息发给指定设备的未送达单项。文件先复核原摘要，过了重试期须新建消息。
    void retry(QString messageId, QString recipientId);
    // 暂停指定投递的后续调度；在途块仍可落盘。重启保留暂停，retry 从接收端前缀继续。
    void pause(QString messageId, QString recipientId);
    // 先记下取消意图，再通知指定终端。断线时定时器补发。若对方已经收件，最终回执仍有效。
    void cancel(QString messageId, QString recipientId);
    // 按逻辑发送方保存自动接收选择。中继设备不会成为这项设置的对象。
    void setAutoAccept(QString senderId, bool enabled);
    // 撤回该设备的自动接收及未完成的双向传输，保留历史、已收文件和其他群发收件人。
    bool revokeDevice(const QString &peer, QString *error);
    // bytes 以字节为单位。此设置在新接单时生效，已开始的收件继续使用原路径。
    void setQuotaBytes(qint64 bytes);
    // 路由器报告此收件人、此单项的路径及选路原因，供用户查看实际投递经过的设备。
    void routeStatus(QString itemId, QString recipientId, QString reason, QString path);
    // 有邻居上线或本机新建任务时提前检查队列，正在等待确认的窗口仍遵守原来的重试间隔。
    void wake();

signals:
    // recipientId 标识最终对端，Router 决定下一跳。dataBytes 是本地已知的正文块长度，控制帧为 0。
    void outgoing(QString recipientId, QCborMap frame, qint64 dataBytes = 0);
    // 状态已刷新。界面接到经 Engine 合并的通知后重新读取快照。
    void changed();
    void inboxChecked(bool organized);
    // 定时任务和无返回值槽遇到的错误经此信号交回 Engine。
    void problem(QString detail);

private:
    class State;
    std::unique_ptr<State> d;
};
