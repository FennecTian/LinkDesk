import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Sheet {
    id: dialog
    objectName: "closePrompt"
    required property var shell
    heading: qsTr("关闭文件互传")
    onAboutToShow: remember.checked = false
    function choose(action) {
        if (remember.checked && !shell.cmd("saveLocal", {closeAction: action}))
            return;
        close();
        shell.finishClose(action);
    }
    contentItem: ColumnLayout {
        spacing: 12
        Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            text: dialog.shell.trayAvailable ? qsTr("最小化到托盘后，文件可以继续收发。关闭程序将停止本次运行。") : qsTr("关闭程序将停止本次运行。")
        }
        FluentCheckBox { id: remember; objectName: "rememberClose"; text: qsTr("不再提示") }
        Flow {
            Layout.fillWidth: true
            spacing: 8
            ActionButton { text: qsTr("取消"); onClicked: dialog.close() }
            ActionButton { text: qsTr("关闭程序"); onClicked: dialog.choose("quit") }
            ActionButton {
                text: qsTr("最小化到系统托盘")
                visible: dialog.shell.trayAvailable
                primary: true
                onClicked: dialog.choose("tray")
            }
        }
    }
}
