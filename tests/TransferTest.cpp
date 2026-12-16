// 用两份临时 SQLite 数据库模拟收发两端。测试在业务帧交接处截取或丢弃帧，观察重启后可恢复到哪一步。
#include "core/transfer/TransferService.h"

#include <QCryptographicHash>
#include <QDirIterator>
#include <QFile>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>
#include <QtEndian>
#include <QtTest>
#ifdef Q_OS_LINUX
#include <sys/stat.h>
#endif

namespace {
QByteArray read(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return { };
    return f.readAll();
}
bool write(const QString &path, const QByteArray &data) {
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
}
QVariantMap message(const TransferService &t) { return t.history().value(0).toMap(); }
QVariantMap receipt(const TransferService &t) { return message(t)["deliveries"].toList().value(0).toMap(); }
using Inspect = std::function<bool(const QCborMap &)>;
void link(TransferService &from, const QString &id, TransferService &to, Inspect inspect = { }) {
    QObject::connect(
        &from, &TransferService::outgoing, &to, [&, id, inspect](QString, const QCborMap &frame) {
            if (inspect && !inspect(frame))
                return;
            QTimer::singleShot(0, &to, [&to, id, frame] { to.receive(id, frame); });
        });
}

// 用最小容器结构测试轨道判定，测试套件无需编码器或外部媒体素材。
QByteArray box(const QByteArray &type, const QByteArray &payload, bool extended = false) {
    QByteArray header(extended ? 16 : 8, '\0');
    qToBigEndian<quint32>(extended ? 1 : 8 + payload.size(), header.data());
    header.replace(4, 4, type);
    if (extended)
        qToBigEndian<quint64>(16 + payload.size(), header.data() + 8);
    return header + payload;
}
QByteArray track(const QByteArray &handler) {
    const auto description = QByteArray(8, '\0') + handler + QByteArray(12, '\0');
    return box("trak", box("mdia", box("hdlr", description)));
}
QByteArray brand(const QByteArray &name) {
    return box("ftyp", name + QByteArray(4, '\0') + "isommp42");
}
}

class TransferTest : public QObject {
    Q_OBJECT
private slots:
    void groupReceiptAndConsent();
    void m4aRecordings();
    void m4aInvalid_data();
    void m4aInvalid();
    void resumeAfterRestartAndReplay();
    void pipelinedBatchesResumeFromDurablePrefix();
    void zeroByteAndQuota();
    void sourceChangedAndDedup();
    void sharedDraftSurvivesRetry();
    void importedSourceReferencesAcrossScopes();
    void pauseOneRecipientAcrossRestart();
    void expiryRequiresNewMessageId();
    void cleanupKeepsReceiptsAndPending();
    void retryHiddenAttachmentInNewInbox();
    void inboxNameByteLimit_data();
    void inboxNameByteLimit();
    void flatInboxTracksFiles();
    void organizeLegacyInbox();
    void offlineCancellationSurvivesRestart();
    void forceDeletePendingGroupSurvivesRestart();
    void forceDeleteAfterLostReceipt();
    void forceClearReceiverStopsPausedSender();
    void migratePendingFromVersionOne();
    void recoverFinalRename_data();
    void recoverFinalRename();
#ifdef Q_OS_LINUX
    void recoverSharedStorageCopy_data();
    void recoverSharedStorageCopy();
#endif
};

// 同一提交可在进程重启后重放；之前失败的事务和另一次主动发送各自独立。
void TransferTest::sharedDraftSurvivesRetry() {
    QTemporaryDir tmp;
    const QString submission = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString path = tmp.filePath("photo.jpg");
    QString error;
    {
        TransferService t;
        QVERIFY(t.open(tmp.path(), "A", &error));
        QVERIFY(t.enqueue({ "B" }, "photo", { path }, &error, submission).isEmpty());
        QVERIFY(!t.draftSubmitted(submission, &error));
        QVERIFY(write(path, "original"));
        QCOMPARE(t.enqueue({ "B" }, "photo", { path }, &error, submission), submission);
    }
    TransferService t;
    QVERIFY(t.open(tmp.path(), "A", &error));
    QVERIFY(t.draftSubmitted(submission, &error));
    QCOMPARE(t.enqueue({ }, { }, { }, &error, submission), submission);
    QCOMPARE(t.history().size(), 1);
    const QString again = t.enqueue({ "B" }, "photo", { path }, &error);
    QVERIFY(!again.isEmpty() && again != submission);
    QVERIFY(t.forceDelete("A", submission, &error));
    QVERIFY(t.draftSubmitted(submission, &error));
    QVERIFY(t.enqueue({ "B" }, "photo", { }, &error, "not-a-uuid").isEmpty());
}

void TransferTest::importedSourceReferencesAcrossScopes() {
    QTemporaryDir tmp;
    const QString profile = tmp.filePath("profile");
    const QString root = tmp.filePath("share-sources");
    const QString folder = QDir(root).filePath(QUuid::createUuid().toString(QUuid::WithoutBraces));
    QVERIFY(QDir().mkpath(folder));
    const QString file = folder + "/note.txt";
    QVERIFY(write(file, "shared bytes"));
    TransferService primary, other;
    QString error;
    QVERIFY(primary.open(profile, "A", &error));
    QVERIFY(other.open(profile + "/scopes/second", "A", &error));
    const QString first = primary.enqueue({ "B" }, { }, { file }, &error);
    const QString second = other.enqueue({ "C" }, { }, { file }, &error);
    QVERIFY(!first.isEmpty() && !second.isEmpty());
    QVERIFY(!primary.releaseImportedSource(file, root, profile, &error));
    QVERIFY(primary.forceDelete("A", first, &error));
    QVERIFY(!primary.releaseImportedSource(file, root, profile, &error));
    QVERIFY(QFileInfo::exists(file));
    QVERIFY(other.forceDelete("A", second, &error));
    QVERIFY(primary.releaseImportedSource(file, root, profile, &error));
    QVERIFY(!QFileInfo::exists(folder));
    QVERIFY(primary.releaseImportedSource(file, root, profile, &error));
    const QString outside = tmp.filePath("keep.txt");
    QVERIFY(write(outside, "keep"));
    QVERIFY(!primary.releaseImportedSource(outside, root, profile, &error));
    QCOMPARE(read(outside), QByteArray("keep"));
}

void TransferTest::groupReceiptAndConsent() {
    QTemporaryDir tmp;
    const auto path = tmp.filePath("笔记.txt");
    QVERIFY(write(path, "hello"));
    TransferService a, b;
    QString why;
    QVERIFY2(a.open(tmp.filePath("a"), "A", &why), qPrintable(why));
    QVERIFY2(b.open(tmp.filePath("b"), "B", &why), qPrintable(why));
    // C 离线；原消息始终保留两位收件人，仅向 B 投递。
    connect(&a, &TransferService::outgoing, &b, [&](QString target, QCborMap frame) {
        if (target == "B")
            QTimer::singleShot(0, &b, [&, frame] { b.receive("A", frame); });
    });
    link(b, "B", a);
    QVERIFY2(!a.enqueue({ "B", "C" }, "开会", { path }, &why).isEmpty(), qPrintable(why));
    QTRY_COMPARE(message(b)["requests"].toList().size(), 1);
    QTRY_COMPARE(message(b)["text"].toString(), QString("开会"));
    const auto request = message(b)["requests"].toList().first().toMap();
    QCOMPARE(request["senderId"].toString(), QString("A"));
    b.decide("A", request["itemId"].toString(), true);
    QTRY_COMPARE(receipt(a)["state"].toString(), QString("delivered"));
    QCOMPARE(message(a)["recipients"].toStringList(), QStringList({ "B", "C" }));
    QCOMPARE(message(a)["deliveries"].toList()[1].toMap()["state"].toString(), QString("pending"));
    QCOMPARE(message(b)["items"].toList().size(), 1);
    QCOMPARE(read(message(b)["items"].toList()[0].toMap()["path"].toString()), QByteArray("hello"));
}

void TransferTest::m4aRecordings() {
    QTemporaryDir tmp;
    const auto one = tmp.filePath("录音机-20261215-1641.m4a"), two = tmp.filePath("录音机-20261215-1034.M4A");
    // 第一份把轨道信息放在较大的媒体数据之后，第二份用扩展长度的 moov 和延伸到文件尾的 mdat。
    const auto first = brand("mp42") + box("mdat", QByteArray(300000, 'x')) + box("moov", track("soun"));
    const auto second = brand("isom") + box("moov", track("soun") + track("meta"), true)
        + QByteArray(4, '\0') + "mdatdata";
    QVERIFY(write(one, first));
    QVERIFY(write(two, second));
    TransferService a, b;
    QVERIFY(a.open(tmp.filePath("a"), "A"));
    QVERIFY(b.open(tmp.filePath("b"), "B"));
    b.setAutoAccept("A", true);
    link(a, "A", b);
    link(b, "B", a);
    QVERIFY(!a.enqueue({"B"}, {}, {one, two}).isEmpty());
    QTRY_COMPARE(receipt(a)["state"].toString(), "delivered");
    QCOMPARE(receipt(a)["confirmedBytes"].toLongLong(), first.size() + second.size());
    const auto items = message(b)["items"].toList();
    QCOMPARE(items.size(), 2);
    for (const auto &item : items) {
        const auto record = item.toMap();
        QCOMPARE(record["kind"].toString(), "audio");
        QCOMPARE(record["state"].toString(), "received");
        QCOMPARE(read(record["path"].toString()), read(tmp.filePath(record["name"].toString())));
    }
}

void TransferTest::m4aInvalid_data() {
    QTest::addColumn<QByteArray>("bytes");
    QTest::addColumn<bool>("tamper");
    const auto prefix = brand("M4A ") + box("mdat", "data");
    const auto sound = track("soun");
    QTest::newRow("video-only") << prefix + box("moov", track("vide")) << false;
    QTest::newRow("video-after-audio") << prefix + box("moov", sound + track("vide")) << false;
    QTest::newRow("metadata-only") << prefix + box("moov", track("meta")) << false;
    QTest::newRow("no-track") << brand("3gp4") + box("mdat", box("moov", sound)) << false;
    QTest::newRow("no-media") << brand("mp42") + box("moov", sound) << false;
    QTest::newRow("truncated") << prefix + box("moov", sound).chopped(1) << false;
    QTest::newRow("oversized-child") << prefix + box("moov", sound + QByteArray::fromHex("ffffffff7472616b")) << false;
    QTest::newRow("overflow") << prefix + box("moov", sound)
        + QByteArray::fromHex("0000000166726565ffffffffffffffff") << false;
    QTest::newRow("text") << QByteArray("not an audio recording") << false;
    QTest::newRow("wrong-digest") << prefix + box("moov", sound) << true;
}

void TransferTest::m4aInvalid() {
    QFETCH(QByteArray, bytes);
    QFETCH(bool, tamper);
    QTemporaryDir tmp;
    const auto source = tmp.filePath("recording.m4a");
    QVERIFY(write(source, bytes));
    TransferService a, b;
    QVERIFY(a.open(tmp.filePath("a"), "A"));
    QVERIFY(b.open(tmp.filePath("b"), "B"));
    b.setAutoAccept("A", true);
    connect(&a, &TransferService::outgoing, &b, [&](QString, QCborMap frame) {
        if (tamper && frame.value("op") == "OFFER")
            frame.insert(QStringLiteral("hash"), QByteArray(32, 'x'));
        QTimer::singleShot(0, &b, [&, frame] { b.receive("A", frame); });
    });
    link(b, "B", a);
    QVERIFY(!a.enqueue({"B"}, {}, {source}).isEmpty());
    QTRY_COMPARE(receipt(a)["state"].toString(), "failed");
    const auto item = message(b)["items"].toList().first().toMap();
    QCOMPARE(item["state"].toString(), "rejected");
    QVERIFY(item["reason"].toString().contains(tamper ? "SHA-256" : "文件头"));
    QVERIFY(item["path"].toString().isEmpty());
    QVERIFY(QDir(b.inbox()).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot));
}

void TransferTest::resumeAfterRestartAndReplay() {
    QTemporaryDir tmp;
    const auto source = tmp.filePath("波形.dat");
    QByteArray input(1400000, Qt::Uninitialized);
    for (qsizetype i = 0; i < input.size(); ++i)
        input[i] = char((i * 17 + 3) % 251);
    QVERIFY(write(source, input));
    const auto out = tmp.filePath("a"), in = tmp.filePath("b");
    qint64 prefix = 0;
    QString task;
    {
        TransferService a, b;
        QVERIFY(a.open(out, "A"));
        QVERIFY(b.open(in, "B"));
        b.setAutoAccept("A", true);
        // 只让 256 KiB 以前的数据块到达 B。接下来等 B 回报已经提交的前缀，再析构双方。
        link(a, "A", b, [&](const QCborMap &f) {
            return f.value("op").toString() != "DATA" || f.value("at").toInteger() < 262144;
        });
        link(b, "B", a, [&](const QCborMap &f) {
            if (f.value("op").toString() == "RESUME")
                prefix = f.value("at").toInteger();
            return true;
        });
        task = a.enqueue({ "B" }, { }, { source });
        QVERIFY(!task.isEmpty());
        QTRY_COMPARE(prefix, 262144);
    }
    QCborMap replay;
    qint64 firstOffset = -1;
    bool lost = false;
    TransferService a, b;
    QVERIFY(a.open(out, "A"));
    QVERIFY(b.open(in, "B"));
    QVERIFY(b.autoAccept("A"));
    // 重启后抓取第一块 DATA 的偏移，并留下原 OFFER，用于模拟最终回执丢失后的重发。
    link(a, "A", b, [&](const QCborMap &f) {
        if (f.value("op").toString() == "OFFER")
            replay = f;
        if (f.value("op").toString() == "DATA" && firstOffset < 0)
            firstOffset = f.value("at").toInteger();
        return true;
    });
    link(b, "B", a, [&](const QCborMap &f) {
        if (f.value("op").toString() == "RECEIPT" && !lost) {
            lost = true;
            return false;
        }
        return true;
    });
    QTRY_VERIFY(lost);
    // 新一轮首块必须从旧前缀开始，消息编号也要沿用，两个断言分别检查续传与去重。
    QCOMPARE(firstOffset, prefix);
    QCOMPARE(message(a)["id"].toString(), task);
    QCOMPARE(message(b)["items"].toList().size(), 1);
    // B 已经保存文件，再次收到同一 OFFER 时应补回执，历史里仍只有一条消息。
    b.receive("A", replay);
    QTRY_COMPARE(receipt(a)["state"].toString(), QString("delivered"));
    QCOMPARE(b.history().size(), 1);
    const auto result = message(b)["items"].toList().first().toMap()["path"].toString();
    const auto hash = QCryptographicHash::hash(input, QCryptographicHash::Sha256).toHex();
    QCOMPARE(QCryptographicHash::hash(read(result), QCryptographicHash::Sha256).toHex(), hash);
    qInfo().noquote() << "复用已确认前缀" << prefix << "字节，源与收件 SHA-256" << hash;
}

void TransferTest::pipelinedBatchesResumeFromDurablePrefix() {
    QTemporaryDir tmp;
    const auto source = tmp.filePath("pipeline.bin"), out = tmp.filePath("a"), in = tmp.filePath("b");
    QByteArray input(24 * 1024 * 1024 + 37, Qt::Uninitialized);
    for (qsizetype i = 0; i < input.size(); ++i)
        input[i] = char((i * 17 + 3) % 251);
    QVERIFY(write(source, input));
    qint64 durable = 0;
    QString task;
    {
        TransferService a, b;
        QVERIFY(a.open(out, "A"));
        QVERIFY(b.open(in, "B"));
        b.setAutoAccept("A", true);
        QList<QCborMap> data;
        QCborMap resume;
        link(a, "A", b, [&](const QCborMap &f) {
            if (f.value("op").toString() != "DATA")
                return true;
            data.append(f);
            return false;
        });
        link(b, "B", a, [&](const QCborMap &f) {
            if (f.value("op").toString() == "RESUME")
                resume = f;
            return false;
        });
        task = a.enqueue({ "B" }, {}, { source });
        QVERIFY(!task.isEmpty());
        QTRY_VERIFY(!resume.isEmpty());
        QCOMPARE(resume.value("at").toInteger(), 0);
        auto endOf = [](const QCborMap &f) { return f.value("at").toInteger() + f.value("data").toByteArray().size(); };

        // 先将 DATA 存在测试链路里，再迅速确认上一轮已经发出的末尾。收件盘的刷写速度不参与窗口训练。
        QCborMap ack = resume;
        qsizetype firstMarker = -1;
        for (int turn = 0; turn < 16 && firstMarker < 0; ++turn) {
            const auto before = data.size();
            ack.insert(QStringLiteral("at"), before ? endOf(data.last()) : 0);
            QTest::qSleep(2); // 让发送端按毫秒采样的速率有正的时间间隔。
            a.receive("B", ack);
            QVERIFY(data.size() > before);
            qsizetype candidate = -1;
            for (auto i = before; i < data.size(); ++i) {
                if (data[i].value("checkpoint").toBool()) {
                    if (candidate >= 0) {
                        firstMarker = candidate;
                        break;
                    }
                    candidate = i;
                }
            }
        }
        QVERIFY2(firstMarker >= 0, "One cumulative ACK must release two independently marked batches");
        const auto emitted = data.size();
        a.receive("B", ack);
        a.receive("B", resume); // 再重放最初的零前缀。
        QCOMPARE(data.size(), emitted);

        // 让真实接收端刷完第一批，再只交付第二批的一块。此时重建两个实例，链路队列和未刷的块均遗失。
        for (qsizetype i = 0; i <= firstMarker; ++i) {
            QCOMPARE(data[i].value("at").toInteger(), i ? endOf(data[i - 1]) : 0);
            b.receive("A", data[i]);
        }
        durable = endOf(data[firstMarker]);
        QCOMPARE(resume.value("at").toInteger(), durable);
        const auto &partial = data[firstMarker + 1];
        QCOMPARE(partial.value("at").toInteger(), durable);
        QVERIFY(!partial.value("checkpoint").toBool());
        b.receive("A", partial);
        QCOMPARE(message(b)["items"].toList().first().toMap()["confirmedBytes"].toLongLong(), durable);
        QVERIFY(endOf(data.last()) > endOf(partial));
    }
    TransferService a, b;
    QVERIFY(a.open(out, "A"));
    QVERIFY(b.open(in, "B"));
    qint64 firstOffset = -1;
    int finishes = 0, receipts = 0;
    link(a, "A", b, [&](const QCborMap &f) {
        const auto op = f.value("op").toString();
        if (op == "DATA" && firstOffset < 0)
            firstOffset = f.value("at").toInteger();
        if (op == "FINISH")
            ++finishes;
        return true;
    });
    link(b, "B", a, [&](const QCborMap &f) {
        if (f.value("op").toString() == "RECEIPT")
            ++receipts;
        // 最后一个 RESUME 重复到达时，发送端也只应发一次 FINISH。
        if (f.value("op").toString() == "RESUME" && f.value("at").toInteger() == input.size())
            QTimer::singleShot(0, &a, [&, f] { a.receive("B", f); });
        return true;
    });
    QTRY_COMPARE(receipt(a)["state"].toString(), QString("delivered"));
    QCOMPARE(firstOffset, durable);
    QCOMPARE(finishes, 1);
    QCOMPARE(receipts, 1);
    QCOMPARE(message(a)["id"].toString(), task);
    QCOMPARE(b.history().size(), 1);
    const auto items = message(b)["items"].toList();
    QCOMPARE(items.size(), 1);
    QCOMPARE(read(items.first().toMap()["path"].toString()), input);
}

void TransferTest::zeroByteAndQuota() {
    QTemporaryDir tmp;
    const auto path = tmp.filePath("空.dat");
    QVERIFY(write(path, { }));
    TransferService a, b;
    QVERIFY(a.open(tmp.filePath("a"), "A"));
    QVERIFY(b.open(tmp.filePath("b"), "B"));
    b.setAutoAccept("A", true);
    b.setQuotaBytes(1);
    link(a, "A", b);
    link(b, "B", a);
    QVERIFY(!a.enqueue({ "B" }, { }, { path }).isEmpty());
    QTRY_COMPARE(receipt(a)["state"].toString(), QString("delivered"));
    QVERIFY(QFileInfo::exists(message(b)["items"].toList().first().toMap()["path"].toString()));
    const auto path2 = tmp.filePath("超过配额.dat");
    QVERIFY(write(path2, "123"));
    QVERIFY(!a.enqueue({ "B" }, { }, { path2 }).isEmpty());
    auto last = [&] { return a.history().last().toMap()["deliveries"].toList().first().toMap(); };
    QTRY_COMPARE(last()["state"].toString(), QString("failed"));
    QVERIFY(last()["reason"].toString().contains("配额"));
    QCOMPARE(last()["confirmedBytes"].toLongLong(), 0);
    b.setQuotaBytes(1024);
    a.retry(a.history().last().toMap()["id"].toString(), "B");
    QTRY_COMPARE(last()["state"].toString(), QString("delivered"));
}

void TransferTest::sourceChangedAndDedup() {
    QTemporaryDir tmp;
    const auto source = tmp.filePath("sample.bin");
    QVERIFY(write(source, "aaaa"));
    TransferService a, b;
    QVERIFY(a.open(tmp.filePath("a"), "A"));
    QVERIFY(b.open(tmp.filePath("b"), "B"));
    link(a, "A", b);
    link(b, "B", a);
    QVERIFY(!a.enqueue({ "B" }, { }, { source }).isEmpty());
    QTRY_COMPARE(message(b)["requests"].toList().size(), 1);
    QVERIFY(write(source, "different"));
    b.decide("A", message(b)["requests"].toList().first().toMap()["itemId"].toString(), true);
    QTRY_COMPARE(receipt(a)["state"].toString(), QString("failed"));
    QVERIFY(receipt(a)["reason"].toString().contains("源文件"));
    QCOMPARE(message(b)["items"].toList().first().toMap()["ready"].toBool(), false);
    QVERIFY(write(source, "aaaa"));
    a.retry(message(a)["id"].toString(), "B");
    QTRY_COMPARE(receipt(a)["state"].toString(), QString("delivered"));
}

void TransferTest::recoverFinalRename_data() {
    QTest::addColumn<bool>("renamed");
    QTest::addColumn<bool>("modified");
    QTest::addColumn<bool>("flat");
    QTest::newRow("before-rename") << false << false << false;
    QTest::newRow("after-rename-before-receipt") << true << false << false;
    QTest::newRow("changed-same-size-before-recovery") << true << true << false;
    QTest::newRow("flat-after-rename-before-receipt") << true << false << true;
    QTest::newRow("flat-changed-same-size-before-recovery") << true << true << true;
}

void TransferTest::recoverFinalRename() {
    QFETCH(bool, renamed);
    QFETCH(bool, modified);
    QFETCH(bool, flat);
    QTemporaryDir tmp;
    const auto source = tmp.filePath("sample.bin"), dest = tmp.filePath("b");
    const QByteArray bytes("0123456789");
    QVERIFY(write(source, bytes));
    QString itemId, final;
    {
        TransferService a, b;
        QVERIFY(a.open(tmp.filePath("a"), "A"));
        QVERIFY(b.open(dest, "B"));
        b.setAutoAccept("A", true);
        // 截住 FINISH，使全部字节已写盘，收件端还没有进入正常的校验与改名流程。
        link(a, "A", b, [](const QCborMap &f) { return f.value("op").toString() != "FINISH"; });
        link(b, "B", a);
        QVERIFY(!a.enqueue({ "B" }, { }, { source }).isEmpty());
        QTRY_COMPARE(receipt(a)["confirmedBytes"].toLongLong(), qint64(bytes.size()));
        itemId = message(b)["items"].toList().first().toMap()["id"].toString();
    }
    // 在真实已刷盘的数据上重建两个关机位置：已登记提交意图、已同卷改名。
    const auto connection = QUuid::createUuid().toString();
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
        db.setDatabaseName(QDir(dest).filePath("transfer.sqlite"));
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec("UPDATE items SET phase='committing'"));
        QVERIFY(q.exec("SELECT path FROM items"));
        QVERIFY(q.next());
        final = q.value(0).toString();
        if (flat) {
            q.finish();
            QVERIFY(q.prepare("UPDATE items SET target=?"));
            q.addBindValue(dest + "/Inbox/sample(1).bin");
            QVERIFY(q.exec());
        }
    }
    QSqlDatabase::removeDatabase(connection);
    const auto stage = QDir(QFileInfo(final).absolutePath()).filePath(".incoming-part");
    if (flat)
        final = dest + "/Inbox/sample(1).bin";
    if (renamed)
        QVERIFY(QFile::rename(stage, final));
    // 内容换成等长字节，排除只比较长度也能通过的情况。重启应靠摘要识别变更。
    if (modified)
        QVERIFY(write(final, "abcdefghij"));
    TransferService b;
    QVERIFY(b.open(dest, "B"));
    auto single = [&] { return message(b)["items"].toList().first().toMap(); };
    const QString expected = modified ? "rejected" : flat ? "renamed" : "received";
    QTRY_COMPARE(single()["state"].toString(), expected);
    QCOMPARE(single()["ready"].toBool(), !modified);
    if (!modified)
        QCOMPARE(read(single()["path"].toString()), bytes);
    QCOMPARE(b.history().size(), 1);
}

#ifdef Q_OS_LINUX
void TransferTest::recoverSharedStorageCopy_data() {
    QTest::addColumn<QByteArray>("prefix");
    QTest::addColumn<bool>("conflict");
    QTest::newRow("created") << QByteArray() << false;
    QTest::newRow("partial") << QByteArray("01234") << false;
    QTest::newRow("flushed") << QByteArray("0123456789") << false;
    QTest::newRow("edited") << QByteArray("abcd") << true;
}

void TransferTest::recoverSharedStorageCopy() {
    QFETCH(QByteArray, prefix);
    QFETCH(bool, conflict);
    QTemporaryDir tmp;
    const QString source = tmp.filePath("tablet.bin"), dest = tmp.filePath("b");
    const QByteArray bytes("0123456789");
    QVERIFY(write(source, bytes));
    {
        TransferService a, b;
        QVERIFY(a.open(tmp.filePath("a"), "A"));
        QVERIFY(b.open(dest, "B"));
        b.setAutoAccept("A", true);
        link(a, "A", b, [](const QCborMap &f) { return f.value("op").toString() != "FINISH"; });
        link(b, "B", a);
        QVERIFY(!a.enqueue({ "B" }, {}, { source }).isEmpty());
        QTRY_COMPARE(receipt(a)["confirmedBytes"].toLongLong(), qint64(bytes.size()));
    }
    // 构造复制中断后的真实磁盘状态。即使测试卷本身支持原子改名，也要走同一条恢复路径。
    const auto target = dest + "/Inbox/tablet.bin";
    QVERIFY(write(target, prefix));
    struct stat st {};
    QVERIFY(::lstat(QFile::encodeName(target).constData(), &st) == 0);
    const auto fileId = QString("%1:%2:%3").arg(qulonglong(st.st_dev)).arg(qulonglong(st.st_ino))
        .arg(QFileInfo(target).birthTime().toMSecsSinceEpoch());
    const auto connection = QUuid::createUuid().toString();
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
        db.setDatabaseName(dest + "/transfer.sqlite");
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.prepare("UPDATE items SET phase='committing',local_state='copying',target=?,file_key=?"));
        q.addBindValue(target);
        q.addBindValue(fileId);
        QVERIFY(q.exec());
    }
    QSqlDatabase::removeDatabase(connection);
    TransferService b;
    QVERIFY(b.open(dest, "B"));
    auto single = [&] { return message(b)["items"].toList().first().toMap(); };
    QTRY_VERIFY(single()["ready"].toBool());
    QCOMPARE(single()["path"].toString(), conflict ? dest + "/Inbox/tablet(1).bin" : target);
    QCOMPARE(read(single()["path"].toString()), bytes);
    QCOMPARE(read(target), conflict ? prefix : bytes);
    QVERIFY(QDir(b.inbox()).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty());
}
#endif

void TransferTest::pauseOneRecipientAcrossRestart() {
    QTemporaryDir tmp;
    const auto out = tmp.filePath("a");
    QString msg;
    {
        TransferService a;
        QVERIFY(a.open(out, "A"));
        msg = a.enqueue({ "B", "C" }, "保留草稿内容及原名单", { });
        QVERIFY(!msg.isEmpty());
        a.pause(msg, "B");
        QCOMPARE(receipt(a)["state"].toString(), QString("paused"));
        QCOMPARE(message(a)["deliveries"].toList().last().toMap()["state"].toString(), QString("pending"));
    }
    TransferService a, b;
    QVERIFY(a.open(out, "A"));
    QVERIFY(b.open(tmp.filePath("b"), "B"));
    QCOMPARE(receipt(a)["state"].toString(), QString("paused"));
    int toB = 0;
    connect(&a, &TransferService::outgoing, &b, [&](QString target, QCborMap frame) {
        if (target != "B")
            return;
        ++toB;
        QTimer::singleShot(0, &b, [&, frame] { b.receive("A", frame); });
    });
    link(b, "B", a);
    a.wake();
    QCOMPARE(toB, 0);
    a.retry(msg, "B");
    QTRY_COMPARE(receipt(a)["state"].toString(), QString("delivered"));
    QCOMPARE(message(a)["id"].toString(), msg);
}

void TransferTest::expiryRequiresNewMessageId() {
    QTemporaryDir tmp;
    QString msg;
    {
        TransferService a;
        QVERIFY(a.open(tmp.path(), "A"));
        msg = a.enqueue({ "B" }, "已过期", { });
        QVERIFY(!msg.isEmpty());
    }
    const auto connection = QUuid::createUuid().toString();
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
        db.setDatabaseName(tmp.filePath("transfer.sqlite"));
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec("UPDATE messages SET created=created-8*24*3600*1000"));
    }
    QSqlDatabase::removeDatabase(connection);
    TransferService a;
    QVERIFY(a.open(tmp.path(), "A"));
    QSignalSpy sent(&a, &TransferService::outgoing);
    a.wake();
    QCOMPARE(receipt(a)["state"].toString(), QString("expired"));
    a.retry(msg, "B");
    QCOMPARE(receipt(a)["state"].toString(), QString("expired"));
    QCOMPARE(sent.count(), 0);
    const auto newMsg = a.enqueue({ "B" }, "已过期", { });
    QVERIFY(!newMsg.isEmpty() && newMsg != msg);
}

void TransferTest::cleanupKeepsReceiptsAndPending() {
    QTemporaryDir tmp;
    const auto src = tmp.filePath("需保留的源文件.bin");
    QVERIFY(write(src, "contents"));
    TransferService a, b;
    QVERIFY(a.open(tmp.filePath("a"), "A"));
    QVERIFY(b.open(tmp.filePath("b"), "B"));
    b.setAutoAccept("A", true);
    QCborMap replay;
    link(a, "A", b, [&](const QCborMap &f) {
        if (f.value("op").toString() == "OFFER" && f.value("kind").toString() != "text")
            replay = f;
        return true;
    });
    link(b, "B", a);
    QVERIFY(!a.enqueue({ "B" }, "已完成", { src }).isEmpty());
    QTRY_COMPARE(receipt(a)["state"].toString(), QString("delivered"));
    const auto dest = message(b)["items"].toList().first().toMap()["path"].toString();
    QVERIFY(QFile::exists(dest));
    QString why;
    // 收件端先隐藏消息，再清理实际文件。重放 OFFER 仍取得回执，终端不再创建收件。
    QVERIFY2(b.cleanup("clearHistory", &why), qPrintable(why));
    QVERIFY(b.history().isEmpty());
    QVERIFY(QFile::exists(dest));
    QVERIFY2(b.cleanup("removeReceived", &why), qPrintable(why));
    QVERIFY2(b.cleanup("removeReceived", &why), qPrintable(why));
    QVERIFY(!QFile::exists(dest));
    QVERIFY(QFile::exists(src));
    QSignalSpy replies(&b, &TransferService::outgoing);
    b.receive("A", replay);
    QCOMPARE(replies.count(), 1);
    QCOMPARE(replies.first()[1].value<QCborMap>().value("op").toString(), QString("RECEIPT"));
    QVERIFY(b.history().isEmpty());
    const auto queued = a.enqueue({ "offline" }, "待投递", { src });
    QVERIFY(!queued.isEmpty());
    a.pause(queued, "offline");
    QVERIFY2(a.cleanup("clearHistory", &why), qPrintable(why));
    QCOMPARE(a.history().size(), 1);
    QCOMPARE(message(a)["id"], queued);
    QVERIFY(a.referencedFiles().contains(src));
}

void TransferTest::retryHiddenAttachmentInNewInbox() {
    QTemporaryDir tmp;
    const auto source = tmp.filePath("附件.bin"), dest = tmp.filePath("b"), inbox = tmp.filePath("新目录");
    QVERIFY(write(source, "resend"));
    TransferService a, b;
    QVERIFY(a.open(tmp.filePath("a"), "A"));
    QVERIFY(b.open(dest, "B"));
    link(a, "A", b);
    link(b, "B", a);
    const auto msg = a.enqueue({ "B" }, {}, { source });
    QVERIFY(!msg.isEmpty());
    QTRY_COMPARE(message(b)["requests"].toList().size(), 1);
    const auto item = message(b)["requests"].toList().first().toMap()["itemId"].toString();
    b.decide("A", item, false);
    QTRY_COMPARE(receipt(a)["state"].toString(), "failed");
    QVERIFY(b.cleanup("clearHistory"));
    QVERIFY(b.history().isEmpty());

    // 旧版在提交失败时可能已经登记候选路径。重试不应复用旧路径，也不能改动后来放入的文件。
    const auto oldFile = b.inbox() + "/附件.bin";
    QVERIFY(write(oldFile, "keep"));
    const auto connection = QUuid::createUuid().toString();
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
        db.setDatabaseName(dest + "/transfer.sqlite");
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec("SELECT path FROM items WHERE phase='rejected'"));
        QVERIFY(q.next());
        const auto oldDir = QFileInfo(q.value(0).toString()).absoluteDir();
        q.finish();
        QVERIFY(q.prepare("UPDATE items SET target=? WHERE phase='rejected'"));
        q.addBindValue(oldFile);
        QVERIFY(q.exec());
        QVERIFY(b.setInbox(inbox));
        a.retry(msg, "B");
        QTRY_COMPARE(message(b)["requests"].toList().size(), 1);
        QCOMPARE(message(b)["id"].toString(), msg);
        QCOMPARE(message(b)["requests"].toList().first().toMap()["itemId"].toString(), item);
        QVERIFY(q.exec("SELECT path,target,prefix FROM items WHERE phase='ask'"));
        QVERIFY(q.next());
        const auto dir = QFileInfo(q.value(0).toString()).absoluteDir();
        QCOMPARE(QFileInfo(dir.absolutePath()).absolutePath(), inbox);
        QVERIFY(!QUuid(dir.dirName()).isNull());
        QVERIFY(dir.dirName() != oldDir.dirName());
        QVERIFY(q.value(1).isNull());
        QCOMPARE(q.value(2).toLongLong(), 0);
    }
    QSqlDatabase::removeDatabase(connection);
    b.decide("A", item, true);
    QTRY_COMPARE(receipt(a)["state"].toString(), "delivered");
    QCOMPARE(b.history().size(), 1);
    const auto saved = message(b)["items"].toList().first().toMap();
    QCOMPARE(saved["id"].toString(), item);
    QCOMPARE(saved["path"].toString(), inbox + "/附件.bin");
    QCOMPARE(read(saved["path"].toString()), QByteArray("resend"));
    QCOMPARE(read(oldFile), QByteArray("keep"));
}

void TransferTest::inboxNameByteLimit_data() {
    QTest::addColumn<QString>("offered");
    QTest::addColumn<QString>("first");
    QTest::addColumn<QString>("second");
    const QString stem(83, u'图');
    const auto name = stem + ".bin", numbered = stem.chopped(1) + "(1).bin";
    QTest::newRow("253-bytes") << name << name << numbered;
    QTest::newRow("255-bytes") << stem + "ab.bin" << stem + "ab.bin" << numbered;
    const auto emoji = stem.chopped(1) + "📁.bin";
    QTest::newRow("four-byte-character") << emoji << emoji << numbered;
    QTest::newRow("legacy-oversize") << QString(100, u'图') + ".bin" << name << numbered;
}

void TransferTest::inboxNameByteLimit() {
    QFETCH(QString, offered);
    QFETCH(QString, first);
    QFETCH(QString, second);
    QTemporaryDir tmp;
    TransferService a, b;
    QVERIFY(a.open(tmp.filePath("a"), "A"));
    QVERIFY(b.open(tmp.filePath("b"), "B"));
    b.setAutoAccept("A", true);
    // 在 OFFER 上模拟旧版发件端，超长文件名无需先在测试机文件系统上创建。
    connect(&a, &TransferService::outgoing, &b, [&](QString, QCborMap frame) {
        if (frame.value("op").toString() == "OFFER")
            frame.insert(QStringLiteral("name"), offered);
        QTimer::singleShot(0, &b, [&, frame] { b.receive("A", frame); });
    });
    link(b, "B", a);
    for (const auto &name : { first, second }) {
        const auto source = tmp.filePath(name == first ? "first.bin" : "second.bin");
        QVERIFY(write(source, name.toUtf8()));
        QVERIFY(!a.enqueue({ "B" }, {}, { source }).isEmpty());
        QTRY_COMPARE(a.history().last().toMap()["deliveries"].toList().first().toMap()["state"].toString(),
            "delivered");
        const auto saved = b.history().last().toMap()["items"].toList().first().toMap();
        QCOMPARE(saved["name"].toString(), name);
        QCOMPARE(saved["path"].toString(), b.inbox() + "/" + name);
        QVERIFY(name.toUtf8().size() <= 255);
    }
    QCOMPARE(read(b.inbox() + "/" + first), first.toUtf8());
    QCOMPARE(read(b.inbox() + "/" + second), second.toUtf8());
}

void TransferTest::flatInboxTracksFiles() {
    QTemporaryDir tmp;
    const auto dest = tmp.filePath("b"), source = tmp.filePath("图纸.v2.stl");
    const auto inbox = tmp.filePath("共享目录");
    const auto existing = inbox + "/图纸.v2.stl", one = inbox + "/图纸.v2(1).stl",
               two = inbox + "/图纸.v2(2).stl", renamed = inbox + "/改名.stl";
    const QByteArray data("solid example\nendsolid example");
    QVERIFY(write(source, data));
    {
        TransferService a,b;
        QVERIFY(a.open(tmp.filePath("a"), "A"));
        QVERIFY(b.open(dest, "B"));
        QVERIFY(b.setInbox(inbox));
        b.setAutoAccept("A", true);
        link(a, "A", b);
        link(b, "B", a);
        QVERIFY(write(existing, "preexisting"));
        for (int i = 0; i < 2; ++i) {
            QVERIFY(!a.enqueue({ "B" }, {}, {source}).isEmpty());
            QTRY_COMPARE(a.history().last().toMap()["deliveries"].toList().first().toMap()["state"].toString(),
                QString("delivered"));
        }
        QCOMPARE(read(existing), QByteArray("preexisting"));
        QCOMPARE(read(one), data);
        QCOMPARE(read(two), data);
        QCOMPARE(QDir(inbox).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden).size(), 3);
        QCOMPARE(message(b)["items"].toList().first().toMap()["state"].toString(), "renamed");
    }
    QVERIFY(QFile::rename(one, renamed));
    QVERIFY(QFile::remove(two));
    TransferService b;
    QVERIFY(b.open(dest, "B"));
    auto attachment = [&](int i) { return b.history().at(i).toMap()["items"].toList().first().toMap(); };
    QTRY_COMPARE(attachment(0)["path"].toString(), renamed);
    QCOMPARE(attachment(0)["name"].toString(), "改名.stl");
    QCOMPARE(attachment(0)["originalName"].toString(), "图纸.v2.stl");
    QTRY_COMPARE(attachment(1)["state"].toString(), "deleted");
    QVERIFY(!attachment(1)["ready"].toBool());
    QVERIFY(attachment(1)["path"].toString().isEmpty());
    QVERIFY(write(two, "replacement"));
    b.setRefreshIntervals(100, 1);
    QVERIFY(write(renamed, "user edit"));
    QTRY_COMPARE(attachment(0)["state"].toString(), "modified");
    b.setRefreshIntervals(100, 0);
    QVERIFY(b.cleanup("removeReceived"));
    QCOMPARE(read(renamed), QByteArray("user edit"));
    QCOMPARE(read(two), QByteArray("replacement"));
    QCOMPARE(read(existing), QByteArray("preexisting"));
    QVERIFY(write(renamed, data));
    b.scanInbox();
    QTRY_COMPARE(attachment(0)["state"].toString(), "renamed");
    QVERIFY(b.cleanup("removeReceived"));
    QVERIFY(!QFile::exists(renamed));
    QCOMPARE(read(two), QByteArray("replacement"));
    QVERIFY(QFileInfo(inbox).isDir());
}

void TransferTest::organizeLegacyInbox() {
    QTemporaryDir tmp;
    const auto dest = tmp.filePath("b"), source = tmp.filePath("sample.bin");
    const auto inbox = dest + "/Inbox", oldDir = inbox + "/" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto old = oldDir + "/sample.bin", saved = inbox + "/sample.bin";
    const QByteArray data("old contents");
    QVERIFY(write(source, data));
    {
        TransferService a, b;
        QVERIFY(a.open(tmp.filePath("a"), "A"));
        QVERIFY(b.open(dest, "B"));
        b.setAutoAccept("A", true);
        link(a, "A", b);
        link(b, "B", a);
        QVERIFY(!a.enqueue({ "B" }, {}, {source}).isEmpty());
        QTRY_COMPARE(receipt(a)["state"].toString(), QString("delivered"));
    }
    QVERIFY(QDir().mkpath(oldDir));
    QVERIFY(QFile::rename(saved, old));
    QVERIFY(write(oldDir + "/mine.txt", "mine"));
    QVERIFY(write(saved, "existing"));
    const auto connection = QUuid::createUuid().toString();
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
        db.setDatabaseName(dest + "/transfer.sqlite");
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec("SELECT saved_name,sha256 FROM inbox_files"));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(), "sample.bin");
        QCOMPARE(q.value(1).toByteArray(), QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
        q.finish();
        QVERIFY(q.prepare("UPDATE items SET path=?,modified=NULL"));
        q.addBindValue(old);
        QVERIFY(q.exec());
        QVERIFY(q.exec("DROP VIEW inbox_files"));
        for (const auto column : {"file_key","target","local_state","local_name"})
            QVERIFY(q.exec("ALTER TABLE items DROP COLUMN " + QString(column)));
        QVERIFY(q.exec("PRAGMA user_version=2"));
    }
    QSqlDatabase::removeDatabase(connection);
    TransferService b;
    QVERIFY(b.open(dest, "B"));
    const auto attachment = [&] { return message(b)["items"].toList().first().toMap(); };
    QCOMPARE(attachment()["path"].toString(), old);
    b.scanInbox(true); // 与启动复核并发时也必须执行整理。
    QTRY_COMPARE(attachment()["path"].toString(), inbox + "/sample(1).bin");
    QCOMPARE(read(attachment()["path"].toString()), data);
    QCOMPARE(attachment()["state"].toString(), "renamed");
    QVERIFY(!QFile::exists(old));
    QCOMPARE(read(oldDir + "/mine.txt"), QByteArray("mine"));
    QCOMPARE(read(saved), QByteArray("existing"));
}

void TransferTest::offlineCancellationSurvivesRestart() {
    QTemporaryDir tmp;
    const auto path = tmp.filePath("attachment.bin");
    QVERIFY(write(path, "contents"));
    TransferService b;
    QVERIFY(b.open(tmp.filePath("b"), "B"));
    QString msg;
    {
        TransferService a;
        QVERIFY(a.open(tmp.filePath("a"), "A"));
        bool online = true;
        link(a, "A", b, [&](const QCborMap &) { return online; });
        link(b, "B", a);
        msg = a.enqueue({ "B" }, { }, { path });
        QTRY_COMPARE(message(b)["requests"].toList().size(), 1);
        online = false;
        a.cancel(msg, "B");
        QCOMPARE(receipt(a)["state"].toString(), QString("cancelled"));
    }
    TransferService a;
    QVERIFY(a.open(tmp.filePath("a"), "A"));
    link(a, "A", b);
    link(b, "B", a);
    a.wake();
    QTRY_COMPARE(receipt(a)["reason"].toString(), QString("对端已确认取消"));
    QVERIFY(message(b)["requests"].toList().isEmpty());
    QCOMPARE(message(b)["items"].toList().first().toMap()["state"].toString(), QString("cancelled"));
}

void TransferTest::forceDeletePendingGroupSurvivesRestart() {
    QTemporaryDir tmp;
    const auto source = tmp.filePath("report.bin");
    QVERIFY(write(source, "retained file contents"));
    TransferService b;
    QVERIFY(b.open(tmp.filePath("b"), "B"));
    b.setAutoAccept("A", true);
    QCborMap oldOffer;
    QString msg, received;
    {
        TransferService a;
        QVERIFY(a.open(tmp.filePath("a"), "A"));
        connect(&a, &TransferService::outgoing, &b, [&](QString peer, QCborMap f) {
            if (peer == "B") {
                QTimer::singleShot(0, &b, [&, f] { b.receive("A", f); });
            } else if (f.value("op") == "OFFER") {
                oldOffer = f; // C 离线，OFFER 在链路中滞留。
            }
        });
        link(b, "B", a);
        msg = a.enqueue({ "B", "C" }, { }, { source });
        QTRY_VERIFY(!oldOffer.isEmpty() && receipt(a)["state"] == "delivered");
        received = message(b)["items"].toList().first().toMap()["path"].toString();
        a.cancel(msg, "C");
        QVERIFY(a.cleanup("clearHistory"));
        QCOMPARE(a.history().size(), 1);
        QVERIFY(!a.forceDelete("B", msg));
        QVERIFY(a.forceDelete("A", msg));
        QVERIFY(a.forceDelete("A", msg));
        QVERIFY(a.history().isEmpty());
        QVERIFY(a.referencedFiles().isEmpty());
    }
    TransferService a;
    QVERIFY(a.open(tmp.filePath("a"), "A"));
    QSignalSpy out(&a, &TransferService::outgoing);
    a.wake();
    QCOMPARE(out.size(), 1);
    const auto cancel = out.first()[1].value<QCborMap>();
    QCOMPARE(out.first()[0].toString(), QString("C"));
    QCOMPARE(cancel.value("op").toString(), QString("CANCEL"));
    QVERIFY(cancel.value("terminal").toBool());
    QCborMap ack;
    {
        TransferService c;
        QVERIFY(c.open(tmp.filePath("c"), "C"));
        QSignalSpy replies(&c, &TransferService::outgoing);
        c.receive("A", cancel);
        ack = replies.takeFirst()[1].value<QCborMap>();
        QCOMPARE(ack.value("op").toString(), QString("CANCELLED"));
        QVERIFY(c.history().isEmpty());
    }
    TransferService c;
    QVERIFY(c.open(tmp.filePath("c"), "C"));
    QSignalSpy rejected(&c, &TransferService::outgoing);
    oldOffer.insert(QStringLiteral("attempt"), QUuid::createUuid().toString(QUuid::WithoutBraces));
    c.receive("A", oldOffer); // 乱序、重启与旧的人工重试都不能复活消息。
    QCOMPARE(rejected.takeFirst()[1].value<QCborMap>().value("op").toString(), QString("REJECT"));
    QVERIFY(c.history().isEmpty());
    a.receive("C", ack);
    out.clear();
    a.retry(msg, "C");
    a.wake();
    QCOMPARE(out.size(), 0);
    QVERIFY(a.history().isEmpty());
    QVERIFY(QFile::exists(source));
    QCOMPARE(read(received), read(source));
    QCOMPARE(b.history().size(), 1);
}

void TransferTest::forceClearReceiverStopsPausedSender() {
    QTemporaryDir tmp;
    const auto source = tmp.filePath("file.bin");
    const QByteArray payload(700000, 'x');
    QVERIFY(write(source, payload));
    TransferService a;
    QVERIFY(a.open(tmp.filePath("a"), "A"));
    auto b = std::make_unique<TransferService>();
    QVERIFY(b->open(tmp.filePath("b"), "B"));
    b->setAutoAccept("A", true);
    bool interrupt = false, online = true;
    QCborMap oldOffer;
    connect(&a, &TransferService::outgoing, b.get(), [&](QString peer, QCborMap f) {
        if (peer != "B" || !online)
            return;
        if (f.value("op") == "OFFER")
            oldOffer = f;
        if (interrupt && f.value("op") == "DATA" && f.value("at").toInteger() > 0)
            return;
        QTimer::singleShot(0, b.get(), [&, f] { b->receive("A", f); });
    });
    link(*b, "B", a, [&](const QCborMap &) { return online; });
    QVERIFY(!a.enqueue({ "B" }, { }, { source }).isEmpty());
    QTRY_VERIFY(receipt(a)["state"] == "delivered");
    const auto saved = message(*b)["items"].toList().first().toMap()["path"].toString();
    interrupt = true;
    const auto msg = a.enqueue({ "B", "C" }, { }, { source });
    QTRY_VERIFY(b->history().size() == 2
        && b->history().last().toMap()["items"].toList().first().toMap()["confirmedBytes"].toLongLong() > 0);
    a.pause(msg, "B");
    online = false;
    QVERIFY(b->forceClear());
    QVERIFY(b->forceClear()); // 幂等，已保存文件在原目录。
    QVERIFY(b->history().isEmpty());
    QCOMPARE(read(saved), payload);
    QDirIterator parts(
        b->inbox(), { ".incoming-part" }, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    QVERIFY(!parts.hasNext());
    b.reset();
    b = std::make_unique<TransferService>();
    QVERIFY(b->open(tmp.filePath("b"), "B"));
    QVERIFY(b->history().isEmpty());
    connect(&a, &TransferService::outgoing, b.get(), [&](QString peer, QCborMap f) {
        if (peer == "B")
            QTimer::singleShot(0, b.get(), [&, f] { b->receive("A", f); });
    });
    link(*b, "B", a);
    b->wake();
    auto delivery = [&](const QString &peer) {
        for (const auto &entry : a.history().last().toMap()["deliveries"].toList())
            if (entry.toMap()["recipientId"] == peer)
                return entry.toMap();
        return QVariantMap { };
    };
    QTRY_COMPARE(delivery("B")["reason"].toString(), QString("对端已确认取消"));
    a.retry(msg, "B");
    QCOMPARE(delivery("B")["state"].toString(), QString("cancelled"));
    QVERIFY(delivery("B")["finalCancellation"].toBool());
    QCOMPARE(delivery("C")["state"].toString(), QString("pending"));
    oldOffer.insert(QStringLiteral("item"), QUuid::createUuid().toString(QUuid::WithoutBraces));
    oldOffer.insert(QStringLiteral("attempt"), QUuid::createUuid().toString(QUuid::WithoutBraces));
    b->receive("A", oldOffer); // 同一消息里第一次抵达的附件也会被拒绝。
    QVERIFY(b->history().isEmpty());
    QCOMPARE(read(saved), payload);
    QVERIFY(!a.enqueue({ "B" }, "new message", { }).isEmpty());
    QTRY_COMPARE(message(*b)["text"].toString(), QString("new message"));
}

void TransferTest::forceDeleteAfterLostReceipt() {
    QTemporaryDir tmp;
    const auto path = tmp.filePath("keep.bin");
    QVERIFY(write(path, "already committed before cancellation"));
    TransferService b;
    QVERIFY(b.open(tmp.filePath("b"), "B"));
    b.setAutoAccept("A", true);
    bool dropped = false;
    {
        TransferService a;
        QVERIFY(a.open(tmp.filePath("a"), "A"));
        link(a, "A", b);
        link(b, "B", a, [&](const QCborMap &f) {
            if (f.value("op") == "RECEIPT") {
                dropped = true;
                return false;
            }
            return true;
        });
        const auto msg = a.enqueue({ "B" }, { }, { path });
        QTRY_VERIFY(dropped);
        QVERIFY(a.forceDelete("A", msg));
        QVERIFY(a.history().isEmpty());
    }
    TransferService a;
    QVERIFY(a.open(tmp.filePath("a"), "A"));
    QSignalSpy frames(&a, &TransferService::outgoing);
    a.wake();
    QCOMPARE(frames.size(), 1);
    const auto cancel = frames.first()[1].value<QCborMap>();
    QCOMPARE(cancel.value("op").toString(), QString("CANCEL"));
    QSignalSpy replies(&b, &TransferService::outgoing);
    b.receive("A", cancel);
    const auto ack = replies.takeLast()[1].value<QCborMap>();
    QCOMPARE(ack.value("op").toString(), QString("RECEIPT"));
    a.receive("B", ack);
    QVERIFY(a.history().isEmpty());
    QCOMPARE(read(message(b)["items"].toList().first().toMap()["path"].toString()), read(path));
}

void TransferTest::migratePendingFromVersionOne() {
    QTemporaryDir tmp;
    QString msg;
    {
        TransferService a;
        QVERIFY(a.open(tmp.path(), "A"));
        msg = a.enqueue({ "B" }, "旧版队列", { });
    }
    const auto name = QUuid::createUuid().toString();
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", name);
        db.setDatabaseName(tmp.filePath("transfer.sqlite"));
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec("ALTER TABLE deliveries DROP COLUMN final_cancel"));
        QVERIFY(q.exec("DROP TABLE deleted_messages"));
        QVERIFY(q.exec("DROP TABLE cancelled_items"));
        QVERIFY(q.exec("PRAGMA user_version=1"));
    }
    QSqlDatabase::removeDatabase(name);
    TransferService a;
    QVERIFY(a.open(tmp.path(), "A"));
    QCOMPARE(message(a)["id"].toString(), msg);
    QVERIFY(a.forceDelete("A", msg));
    QVERIFY(a.history().isEmpty());
}

QTEST_GUILESS_MAIN(TransferTest)
#include "TransferTest.moc"
