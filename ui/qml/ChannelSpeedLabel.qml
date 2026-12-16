// 设备卡片和通道编辑共用连接状态与测速结果。离线时只显示配置，在线时显示实际连接方式。
import QtQuick
import QtQuick.Controls.Basic

Label {
    required property var path
    function rate(bytes) {
        if (bytes >= 1048576)
            return (bytes / 1048576).toLocaleString(Qt.locale(), "f", 1) + " MiB/s";
        return (bytes / 1024).toLocaleString(Qt.locale(), "f", 1) + " KiB/s";
    }
    readonly property string speedText: path.speedStatus === "running" ? qsTr("测速中…")
        : path.speedStatus === "success" ? qsTr("实测 %1").arg(rate(path.speedBps))
        : path.speedStatus === "failed" ? qsTr("测速失败") : qsTr("尚未测速")
    readonly property bool incomingOnly: path.incomingOnly ?? !path.remoteHost
    readonly property string connectionText: {
        if (!path.online)
            return incomingOnly ? "" : path.useSystemProxy ? qsTranslate("ChannelEditor", "使用系统代理") : qsTr("直连");
        if (path.connectionMode === "incoming")
            return qsTr("对方连入");
        if (path.connectionMode === "direct")
            return path.useSystemProxy && !path.pendingReconnect ? qsTr("系统选择直连") : qsTr("直连");
        if (path.connectionMode !== "http" && path.connectionMode !== "socks5")
            return "";
        const mode = qsTr("%1 代理").arg(path.connectionMode === "http" ? "HTTP" : "SOCKS5");
        // 仅接收独立的主机和端口字段，不展示含凭据的代理 URL。
        const host = (path.proxyHost || "").trim();
        if (!host || /[@/?#]/.test(host))
            return mode;
        const address = host.includes(":") && !host.startsWith("[") ? "[" + host + "]" : host;
        return mode + " · " + address + (path.proxyPort ? ":" + path.proxyPort : "");
    }
    readonly property string waitingReason: path.pendingReconnect
        ? qsTr("当前任务结束后，将按新设置重连。")
        : incomingOnly && !path.online ? qsTranslate("Runtime", "仅接受对方连入的通道需要连接后才能测速") : ""
    text: (path.online ? qsTranslate("SettingsPage", "已连接") : qsTranslate("SettingsPage", "未连接"))
          + " · " + speedText + (connectionText ? "\n" + connectionText : "") + (waitingReason ? "\n" + waitingReason : "")
    textFormat: Text.PlainText
    wrapMode: Text.Wrap
}
