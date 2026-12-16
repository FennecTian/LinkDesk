import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ColumnLayout {
    id: form
    required property var shell
    function edits() {
        const args = {};
        for (const box of [listenHost, listenPort, publicHost, publicPort]) {
            if (!box.editing) continue;
            const value = box.validated();
            if (value === undefined) return undefined;
            args[box.field] = box.isPort ? Number(value) : value;
        }
        return args;
    }
    function committed() {
        for (const box of [listenHost, listenPort, publicHost, publicPort])
            if (box.editing) box.committed(box.editText.trim());
    }
    GridLayout {
        columns: form.width >= 300 ? 2 : 1
        Layout.fillWidth: true
        columnSpacing: 10
        FormField {
            id: hostField
            Layout.fillWidth: true
            Layout.preferredWidth: 210
            label: qsTr("监听地址")
            EndpointCombo { id: listenHost; shell: form.shell; field: "host"; label: hostField.label; Layout.fillWidth: true }
        }
        FormField {
            id: portField
            Layout.fillWidth: true
            Layout.preferredWidth: 105
            label: qsTr("TCP 端口")
            EndpointCombo { id: listenPort; shell: form.shell; field: "port"; label: portField.label; Layout.fillWidth: true }
        }
        FormField {
            id: networkHostField
            Layout.fillWidth: true
            label: qsTr("网络 IP（对外公布）")
            EndpointCombo {
                id: publicHost
                objectName: "networkHost"; shell: form.shell; field: "networkHost"; label: networkHostField.label
                automaticLabel: qsTr("自动选择地址"); Layout.fillWidth: true
            }
        }
        FormField {
            id: networkPortField
            Layout.fillWidth: true
            label: qsTr("对外端口")
            EndpointCombo {
                id: publicPort
                objectName: "networkPort"; shell: form.shell; field: "networkPort"; label: networkPortField.label
                automaticLabel: qsTr("同监听端口"); Layout.fillWidth: true
            }
        }
    }
    Label {
        visible: !!text
        text: form.shell.local.listenStatus || ""
        textFormat: Text.PlainText
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        color: form.shell.theme.muted
    }
}
