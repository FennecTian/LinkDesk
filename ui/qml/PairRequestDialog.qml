import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Sheet {
    id: dialog
    objectName: "pairRequestPrompt"
    required property var shell
    readonly property var pending: shell.approvalRequests[0]
    readonly property bool indirect: pending?.method === "indirect"
    readonly property bool needsAdmission: !!pending && shell.local.whitelistEnabled === true &&
                                          !(shell.local.whitelist || []).includes(pending.peerId)
    property string showingId: ""
    property string answeredId: ""
    heading: indirect ? qsTr("收到设备信任请求") : qsTr("收到通道请求")
    closePolicy: Popup.NoAutoClose
    // 后端快照也会随进度刷新。按请求编号切换弹窗，保留用户正在核对的指纹和勾选状态。
    function sync() {
        const id = pending ? pending.id : "";
        if (!id || id === answeredId) {
            close();
            return;
        }
        if (showingId !== id) {
            admit.checked = false;
            showingId = id;
        }
        if (!visible) {
            if (!shell.visible || shell.visibility === Window.Minimized)
                shell.showNormal();
            shell.requestActivate();
            open();
        }
    }
    onPendingChanged: Qt.callLater(sync)
    Component.onCompleted: Qt.callLater(sync)
    function answer(allow) {
        const id = showingId;
        const command = indirect ? "answerIndirectTrust" : "answerPair";
        if (pending && pending.id === id && shell.cmd(command, {id: id, allow: allow, admit: allow && admit.checked})) {
            answeredId = id;
            close();
        }
    }
    contentItem: ColumnLayout {
        spacing: 12
        ScrollView {
            id: detailsScroll
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.preferredHeight: Math.min(pairDetails.implicitHeight, Math.max(48, dialog.shell.contentItem.height
                                      - actions.implicitHeight - dialog.header.implicitHeight - dialog.topPadding - dialog.bottomPadding - 48))
            contentWidth: availableWidth
            contentHeight: pairDetails.implicitHeight
            clip: true
            ColumnLayout {
                id: pairDetails
                width: detailsScroll.availableWidth
                spacing: 12
                Label {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    wrapMode: Text.WrapAnywhere
                    textFormat: Text.PlainText
                    text: dialog.pending ? (dialog.indirect ? qsTr("%1 请求通过现有通道交换身份卡。")
                                                            : qsTr("%1 请求建立直接通道。")).arg(dialog.pending.name || dialog.pending.peerId) : ""
                }
                Label {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    wrapMode: Text.WrapAnywhere
                    textFormat: Text.PlainText
                    text: dialog.pending ? "UUID  " + dialog.pending.peerId + "\n" + qsTr("公钥指纹") + "  " + dialog.pending.fingerprint : ""
                }
                FluentCheckBox {
                    id: admit
                    visible: dialog.needsAdmission
                    Layout.maximumWidth: detailsScroll.availableWidth
                    text: qsTr("将此身份加入本范围白名单")
                }
            }
        }
        GridLayout {
            id: actions
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            columns: width >= reject.implicitWidth + approve.implicitWidth + columnSpacing ? 2 : 1
            ActionButton {
                id: reject
                objectName: "rejectPair"
                Layout.minimumWidth: dialog.shell.androidUi ? 48 : implicitWidth
                Layout.minimumHeight: dialog.shell.androidUi ? 48 : implicitHeight
                Layout.fillWidth: dialog.shell.androidUi
                text: qsTr("拒绝")
                onClicked: dialog.answer(false)
            }
            ActionButton {
                id: approve
                objectName: "approvePair"
                Layout.minimumWidth: dialog.shell.androidUi ? 48 : implicitWidth
                Layout.minimumHeight: dialog.shell.androidUi ? 48 : implicitHeight
                Layout.fillWidth: dialog.shell.androidUi
                text: dialog.indirect ? qsTr("信任该设备") : qsTr("同意建立通道")
                primary: true
                enabled: !dialog.needsAdmission || admit.checked
                onClicked: dialog.answer(true)
            }
        }
    }
}
