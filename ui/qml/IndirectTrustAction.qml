import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// 设备图和投递详情使用相同的目标 UUID。信任操作始终与这台终端绑定。
ColumnLayout {
    id: action
    required property var shell
    required property var device
    required property string buttonName
    property bool forReceipt: false
    readonly property var exchange: device.indirectTrust || ({})
    readonly property var pending: (shell.snapshot.indirectTrustRequests || []).find(r => r.peerId === device.id)
    readonly property bool needsAdmission: shell.local.whitelistEnabled === true && !(shell.local.whitelist || []).includes(device.id)
    readonly property bool mutual: exchange.code === "mutual" && device.trusted === true
    readonly property string targetId: device.id || ""
    spacing: 4
    onTargetIdChanged: if (admit) admit.checked = false
    Label {
        Layout.fillWidth: true
        visible: !action.forReceipt && !!action.device.fingerprint
        text: qsTranslate("PairRequestDialog", "公钥指纹") + "  " + (action.device.fingerprint || "")
        textFormat: Text.PlainText
        wrapMode: Text.WrapAnywhere
        color: action.shell.theme.muted
    }
    Label {
        Layout.fillWidth: true
        visible: !!text
        text: action.exchange.detail || (!action.device.canRequestIndirectTrust && !action.device.trusted
              ? qsTr("等待设备上线，可在设备网络中重新探测。") : "")
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        color: action.shell.theme.muted
    }
    FluentCheckBox {
        id: admit
        visible: action.needsAdmission && action.device.canRequestIndirectTrust === true
        text: qsTranslate("PairRequestDialog", "将此身份加入本范围白名单")
    }
    ActionButton {
        objectName: action.buttonName
        visible: !action.mutual || action.forReceipt
        text: !action.forReceipt && action.device.trusted && !action.pending ? qsTr("重新交换身份卡") : qsTranslate("PairRequestDialog", "信任该设备")
        enabled: action.device.canRequestIndirectTrust === true && action.exchange.code !== "requesting"
                 && (!action.needsAdmission || admit.checked)
        onClicked: {
            if (action.pending)
                action.shell.cmd("answerIndirectTrust", {id: action.pending.requestId, allow: true});
            else
                action.shell.cmd("requestIndirectTrust", {id: action.device.id, admit: admit.checked});
        }
    }
}
