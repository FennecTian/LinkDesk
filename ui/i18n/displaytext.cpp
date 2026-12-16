#include "displaytext.h"
#include <QCoreApplication>
#include <QHash>
#include <QRegularExpression>

namespace {
QString translated(const char *source) { return QCoreApplication::translate("Runtime", source); }

// 引擎和数据库保留可跨语言重放的原始状态。仅在 GUI 展示这些字段时使用翻译目录。
const QHash<QString, const char *> &runtimeMessages() {
    static const QHash<QString, const char *> messages = [] {
        static const char *const sources[] = {
#include "runtime_messages.inc"
        };
        QHash<QString, const char *> result;
        for (const auto *source : sources)
            result.insert(QString::fromUtf8(source), source);
        return result;
    }();
    return messages;
}

QString observation(const QString &source) {
    auto fields = source.split(QStringLiteral(" · "));
    if (fields.size() == 4 && (fields[0] == QStringLiteral("成功") || fields[0] == QStringLiteral("失败"))) {
        fields[0] = DisplayText::message(fields[0]);
        fields[2] = DisplayText::message(fields[2]);
        return fields.join(QStringLiteral(" · "));
    }
    return DisplayText::message(source);
}

template <typename F> void updateRows(QVariantMap &parent, const QString &key, F update) {
    auto rows = parent.value(key).toList();
    for (auto &row : rows) {
        auto map = row.toMap();
        update(map);
        row = map;
    }
    if (parent.contains(key))
        parent[key] = rows;
}

void fields(QVariantMap &record, std::initializer_list<QString> keys) {
    for (const auto &key : keys)
        if (record.contains(key))
            record[key] = DisplayText::message(record.value(key).toString());
}
}

QString DisplayText::languageTag(QString requested) {
    const auto parts = requested.trimmed().toLower().replace('_', '-').split('-');
    if (parts.first() == "en" || parts.first() == "ja")
        return parts.first();
    if (parts.first() == "zh" && (parts.contains("tw") || parts.contains("hant") || parts.contains("hk")
                                    || parts.contains("mo")))
        return QStringLiteral("zh-TW");
    return QStringLiteral("zh-CN");
}

QString DisplayText::message(const QString &source) {
    if (source.isEmpty())
        return source;
    const auto found = runtimeMessages().constFind(source);
    if (found != runtimeMessages().cend())
        return translated(found.value());
    for (const auto prefix : { "无法绑定通道本机地址或源端口：", "测速 TLS 协商失败，请核对对端版本和设备身份：",
             "无法读取文件：", "无法写入文件：" }) {
        const auto label = QString::fromUtf8(prefix);
        if (source.startsWith(label))
            return translated(prefix) + source.mid(label.size());
    }

    // 这些旧记录保存了填好占位符的提示。只提取已知格式的参数，地址、系统错误和文件路径保留原文。
    struct Form {
        QRegularExpression pattern;
        const char *format;
        bool localizeDirection = false;
    };
    static const Form forms[] = {
        { QRegularExpression(QStringLiteral("^正在监听 (.+) · TCP (\\d+)$")), "正在监听 %1 · TCP %2" },
        { QRegularExpression(QStringLiteral("^本轮 (\\d+) 台 · 已确认 (\\d+)/\\1$")), "本轮 %1 台 · 已确认 %2/%1" },
        { QRegularExpression(QStringLiteral("^探测完成 · (\\d+) 台已确认$")), "探测完成 · %1 台已确认" },
        { QRegularExpression(QStringLiteral("^(发送端|接收端)通道单项上限 (\\d+) MiB$")), "%1通道单项上限 %2 MiB", true },
        { QRegularExpression(QStringLiteral("^端到端 TLS 握手或数据核验失败（(.+)）$")), "端到端 TLS 握手或数据核验失败（%1）" },
        { QRegularExpression(QStringLiteral("^Windows 无法保护或读取设备密钥（错误 (\\d+)）$")), "Windows 无法保护或读取设备密钥（错误 %1）" },
        { QRegularExpression(QStringLiteral("^监听 (.+):(\\d+) 失败：(.+)$")), "监听 %1:%2 失败：%3" },
    };
    const auto separator = QStringLiteral("；恢复原监听失败：");
    const auto restore = source.indexOf(separator);
    if (restore >= 0)
        return message(source.left(restore)) + translated("；恢复原监听失败：") + source.mid(restore + separator.size());
    for (const auto &form : forms) {
        const auto match = form.pattern.match(source);
        if (!match.hasMatch())
            continue;
        auto first = match.captured(1);
        if (form.localizeDirection)
            first = message(first);
        const auto format = translated(form.format);
        if (match.lastCapturedIndex() == 1)
            return format.arg(first);
        if (match.lastCapturedIndex() == 2)
            return format.arg(first, match.captured(2));
        return format.arg(first, match.captured(2), match.captured(3));
    }
    for (const auto *prefix : { "无法读取附件 ", "未知操作 ", "无法删除收件文件，请关闭占用程序后重试：" }) {
        const auto key = QString::fromUtf8(prefix);
        if (source.startsWith(key))
            return translated(prefix) + source.mid(key.size());
    }
    return source;
}

QVariantMap DisplayText::snapshot(QVariantMap state) {
    auto local = state.value("local").toMap();
    const auto tag = languageTag(local.value("language").toString());
    if (tag == "zh-CN")
        return state;
    local["language"] = tag;
    fields(local, { "listenStatus", "pairStatus" });
    state["local"] = local;
    fields(state, { "probeStatus" });
    auto channel = [](QVariantMap &row) {
        fields(row, { "status" });
        if (row.contains("indirectTrust")) {
            auto exchange = row.value("indirectTrust").toMap();
            fields(exchange, { "detail" });
            row["indirectTrust"] = exchange;
        }
        updateRows(row, "paths", [](QVariantMap &path) { fields(path, { "speedError" }); });
        for (const auto &key : { "outEvidence", "inEvidence" })
            if (row.contains(key))
                row[key] = observation(row.value(key).toString());
        if (!row.contains("effective"))
            return;
        auto effective = row.value("effective").toMap();
        for (const auto &key : { "send", "receive" }) {
            auto direction = effective.value(key).toMap();
            fields(direction, { "reason" });
            effective[key] = direction;
        }
        row["effective"] = effective;
    };
    updateRows(state, "channels", channel);
    updateRows(state, "devices", channel);
    updateRows(state, "edges", [](QVariantMap &edge) {
        // 分隔符左侧是用户的设备名。只翻译每条连线右侧的拨号结果。
        auto lines = edge.value("detail").toString().split('\n');
        for (auto &line : lines) {
            static const QRegularExpression suffix(QStringLiteral("：(成功 · |失败 · |尚未测试$)"));
            const auto match = suffix.match(line);
            if (match.hasMatch())
                line = line.left(match.capturedStart()) + QStringLiteral(" · ") + observation(line.mid(match.capturedStart() + 1));
        }
        edge["detail"] = lines.join('\n');
    });
    updateRows(state, "messages", [](QVariantMap &row) {
        updateRows(row, "deliveries", [](QVariantMap &r) { fields(r, { "state", "detail", "reason", "routeReason" }); });
        updateRows(row, "items", [](QVariantMap &r) { fields(r, { "reason" }); });
    });
    return state;
}
