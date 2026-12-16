// PolicySummary.qml · 单条通道设置弹窗中的规则对照表。
// SettingsPage 传入通道快照。表内并列显示双方的声明和后端计算的生效结果。
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

ColumnLayout {
    id: panel
    required property var channel
    // local 和 remote 的发送、接收字段分别从各自设备看。effective 的 send 和 receive 都从本机看。
    readonly property var local: channel.policy || ({})
    readonly property var remote: channel.remotePolicy || ({})
    readonly property var effective: channel.effective || ({})
    spacing: 4

    // 禁止传输时先显示“禁止”。其余情况显示速率（KiB/s）和单项大小（MiB），零上限表示不限。
    function describe(allowed, rate, limit) {
        if (allowed === false)
            return qsTr("禁止");
        return [rate > 0 ? rate + " KiB/s" : qsTr("不限速"), limit > 0 ? limit + " MiB" : qsTr("不限单项大小")].join(" · ");
    }
    // 缺少对端声明时显示“等待同步”，与已经声明的无限制规则区分开。
    function policyLine(p, send) {
        if (!p || !Object.keys(p).length)
            return qsTr("等待同步");
        return send ? describe(p.allowSend, p.sendRateKiB, p.sendLimitMiB) : describe(p.allowReceive, p.receiveRateKiB, p.receiveLimitMiB);
    }
    // 按本机的发送或接收方向取合并值；后端给出原因时附在值旁，方便追查限制。
    function result(direction) {
        const e = effective[direction];
        if (!e || !Object.keys(e).length)
            return qsTr("等待同步");
        const description = describe(e.allowed, e.rateKiB, e.limitMiB);
        return e.reason ? description + " · " + e.reason : description;
    }
    Label {
        text: qsTr("已保存的通道规则")
        font.weight: Font.DemiBold
    }
    // 三列依次为规则来源、本机发出和本机收到。
    GridLayout {
        Layout.fillWidth: true
        columns: 3
        columnSpacing: 8
        rowSpacing: 5
        Item {
            Layout.preferredWidth: 66
        }
        Value {
            text: qsTr("本机 → 邻居")
            font.weight: Font.DemiBold
        }
        Value {
            text: qsTr("邻居 → 本机")
            font.weight: Font.DemiBold
        }
        Label {
            text: qsTr("本机规则")
            font.pixelSize: Math.round((ApplicationWindow.window?.font.pixelSize || 14) * 12 / 14)
        }
        Value {
            text: panel.policyLine(panel.local, true)
        }
        Value {
            text: panel.policyLine(panel.local, false)
        }
        // 本机发出受对端接收规则约束，所以左列取 remote 的接收字段，右列取发送字段。
        Label {
            text: qsTr("对端声明")
            font.pixelSize: Math.round((ApplicationWindow.window?.font.pixelSize || 14) * 12 / 14)
        }
        Value {
            text: panel.policyLine(panel.remote, false)
        }
        Value {
            text: panel.policyLine(panel.remote, true)
        }
        // 最后一行显示后端合并的通用文件规则。按类型设置的大小上限可在通道编辑器查看。
        Label {
            text: qsTr("生效规则")
            font.pixelSize: Math.round((ApplicationWindow.window?.font.pixelSize || 14) * 12 / 14)
        }
        Value {
            text: panel.result("send")
        }
        Value {
            text: panel.result("receive")
        }
    }
    // 两列规则共用的文字控件；较长原因换行后仍和上方方向对齐。
    component Value: Label {
        Layout.fillWidth: true
        Layout.preferredWidth: 160
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        font.pixelSize: Math.round((ApplicationWindow.window?.font.pixelSize || 14) * 12 / 14)
        color: palette.placeholderText
    }
}
