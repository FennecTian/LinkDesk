// 一台设备的连接信息与所有本地通道。接口使用设备 UUID 和持久化的通道编号。
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

ColumnLayout {
    id: card
    required property var shell
    required property var device
    readonly property var paths: device.paths || []
    readonly property var selectedPath: paths.find(p => p.selected) || paths[0]
    readonly property bool testing: paths.some(p => p.speedStatus === "running")
    signal editRequested(var path)
    signal removeAllRequested()
    signal removeDeviceRequested()
    spacing: 8
    activeFocusOnTab: true
    function endpoint(host, port) {
        const ip = host && host.includes(":") ? "[" + host + "]" : host;
        return (ip || qsTr("自动")) + ":" + (port || qsTr("自动"));
    }
    Keys.onPressed: event => {
        if (event.key === Qt.Key_Menu || (event.key === Qt.Key_F10 && event.modifiers & Qt.ShiftModifier)) {
            actions.popup();
            event.accepted = true;
        }
    }
    RowLayout {
        Layout.fillWidth: true
        DeviceIcon {
            objectName: "channelIcon-" + card.device.id
            Layout.preferredWidth: card.shell.theme.px(24)
            Layout.preferredHeight: Layout.preferredWidth
            platform: card.device.platform || "unknown"
            customIcon: card.device.customIcon || ""
            ink: card.shell.theme.accent
        }
        Label {
            Layout.fillWidth: true
            text: card.device.name || card.shell.peerName(card.device.id)
            textFormat: Text.PlainText
            wrapMode: Text.WrapAnywhere
            font.pixelSize: card.shell.theme.px(18)
            font.weight: Font.DemiBold
        }
        Label {
            text: card.device.blocked ? qsTranslate("SettingsPage", "已封禁")
                : card.device.online ? qsTranslate("SettingsPage", "已连接") : qsTranslate("SettingsPage", "未连接")
            color: card.device.online && !card.device.blocked ? card.shell.theme.online : card.shell.theme.offline
        }
        ActionButton {
            id: actionsButton
            objectName: "deviceActions-" + card.device.id
            text: "⋯"
            Accessible.name: qsTr("设备操作")
            hint: Accessible.name
            subtle: true
            onClicked: actions.popup(actionsButton, 0, actionsButton.height)
        }
    }
    Label {
        Layout.fillWidth: true
        text: "UUID  " + card.device.id
        textFormat: Text.PlainText
        wrapMode: Text.WrapAnywhere
        color: card.shell.theme.muted
        font.pixelSize: card.shell.theme.px(12)
    }
    Label {
        Layout.fillWidth: true
        visible: !!card.device.direct || card.paths.length > 0
        text: qsTranslate("SettingsPage", "本机拨出：%1").arg(card.device.outEvidence || qsTranslate("SettingsPage", "尚未测试"))
            + "\n" + qsTranslate("SettingsPage", "邻居拨入：%1").arg(card.device.inEvidence || qsTranslate("SettingsPage", "尚未测试"))
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        color: card.shell.theme.muted
        font.pixelSize: card.shell.theme.px(12)
    }
    Label {
        Layout.fillWidth: true
        visible: !!text
        text: card.device.status || ""
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        color: card.shell.theme.muted
    }
    FluentSwitch {
        objectName: "autoReceiveDevice-" + card.device.id
        text: qsTranslate("ChannelEditor", "自动接收此设备发送的附件")
        checked: !!card.device.autoAccept
        onToggled: {
            card.shell.cmd("setAutoAccept", {id: card.device.id, allow: checked});
            checked = Qt.binding(() => !!card.device.autoAccept);
        }
    }
    Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: card.shell.theme.border }
    Repeater {
        model: card.paths
        delegate: RowLayout {
            id: row
            required property var modelData
            Layout.fillWidth: true
            spacing: 8
            RadioButton {
                id: radio
                objectName: "selectPath-" + row.modelData.channelId
                Accessible.name: qsTr("选用通道 %1").arg(row.modelData.name || row.modelData.remoteHost || "")
                Accessible.description: pathStatus.text
                autoExclusive: false
                enabled: !card.device.blocked
                checked: !!row.modelData.selected
                onClicked: {
                    if (!row.modelData.selected)
                        card.shell.cmd("selectChannelPath", {id: card.device.id, channelId: row.modelData.channelId});
                    checked = Qt.binding(() => !!row.modelData.selected);
                }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Label {
                    Layout.fillWidth: true
                    text: row.modelData.name || qsTr("未命名通道")
                    textFormat: Text.PlainText
                    wrapMode: Text.WrapAnywhere
                    font.weight: Font.DemiBold
                }
                Label {
                    Layout.fillWidth: true
                    text: !card.shell.incomingPath(row.modelData) ? card.endpoint(row.modelData.localHost, row.modelData.localPort)
                            + " → " + card.endpoint(row.modelData.remoteHost, row.modelData.remotePort) : qsTr("仅接受对方连入")
                    textFormat: Text.PlainText
                    wrapMode: Text.WrapAnywhere
                    color: card.shell.theme.muted
                    font.pixelSize: card.shell.theme.px(12)
                }
                ChannelSpeedLabel {
                    id: pathStatus
                    objectName: "pathStatus-" + row.modelData.channelId
                    Layout.fillWidth: true
                    path: row.modelData
                    color: card.shell.theme.muted
                    font.pixelSize: card.shell.theme.px(12)
                }
            }
            ActionButton {
                objectName: "configurePath-" + row.modelData.channelId
                symbol: "settings"
                hint: qsTr("配置通道 %1").arg(row.modelData.name || row.modelData.remoteHost || "")
                subtle: true
                onClicked: card.editRequested(row.modelData)
            }
        }
    }
    Label {
        visible: !card.paths.length
        text: qsTr("尚无直接通道")
        color: card.shell.theme.muted
    }
    Flow {
        Layout.fillWidth: true
        spacing: 8
        ActionButton {
            objectName: "addPath-" + card.device.id
            text: qsTr("添加通道")
            symbol: "plus"
            enabled: !card.device.blocked
            onClicked: card.editRequested({})
        }
        ActionButton {
            objectName: "testAllPaths-" + card.device.id
            text: card.testing ? qsTr("测速中…") : qsTr("测试通道")
            hint: qsTr("逐条测速，自动选用最快的可用通道")
            enabled: !card.testing && !card.device.blocked && card.paths.some(p => card.shell.canMeasurePath(p))
            onClicked: card.shell.cmd("testAllChannelSpeeds", {id: card.device.id})
        }
    }
    TapHandler { acceptedButtons: Qt.RightButton; onTapped: actions.popup() }
    component DeviceAction: MenuItem {
        id: action
        property bool destructive: false
        hoverEnabled: true
        leftPadding: 12
        rightPadding: 12
        topPadding: 7
        bottomPadding: 7
        contentItem: Text {
            text: action.text
            font: action.font
            textFormat: Text.PlainText
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
            color: !action.enabled ? card.shell.theme.muted : action.destructive ? card.shell.theme.danger : card.shell.theme.text
        }
        background: Rectangle {
            implicitHeight: 34
            radius: 5
            color: action.enabled && (action.highlighted || action.down || action.hovered) ? card.shell.theme.selected : "transparent"
            border.width: action.visualFocus ? 1 : 0
            border.color: card.shell.theme.accent
        }
    }
    Menu {
        id: actions
        objectName: "deviceActionsMenu-" + card.device.id
        padding: 5
        margins: 6
        implicitWidth: Math.max(card.shell.theme.px(154), testAction.implicitWidth, blockAction.implicitWidth,
            removeChannelsAction.implicitWidth, removeDeviceAction.implicitWidth) + leftPadding + rightPadding
        background: Rectangle {
            radius: 9
            color: card.shell.theme.surface
            border.color: card.shell.theme.border
        }
        DeviceAction {
            id: testAction
            objectName: "testConnection-" + card.device.id
            text: qsTranslate("SettingsPage", "检测连接")
            enabled: !card.device.blocked && !!card.selectedPath && !card.shell.incomingPath(card.selectedPath)
            onTriggered: card.shell.cmd("testConnection", {id: card.device.id})
        }
        DeviceAction {
            id: blockAction
            text: card.device.blocked ? qsTranslate("SettingsPage", "解除封禁") : qsTranslate("SettingsPage", "封禁")
            onTriggered: card.shell.cmd("blockChannel", {id: card.device.id, blocked: !card.device.blocked})
        }
        DeviceAction {
            id: removeChannelsAction
            text: qsTr("删除所有直接通道…")
            enabled: card.paths.length > 0
            onTriggered: card.removeAllRequested()
        }
        DeviceAction {
            id: removeDeviceAction
            objectName: "removeDevice-" + card.device.id
            text: qsTr("删除设备…")
            destructive: true
            onTriggered: card.removeDeviceRequested()
        }
    }
}
