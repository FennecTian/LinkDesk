// 只显示 Android 共享存储中的本机文件夹。确认时才更新收件设置，取消或返回不改变设置。
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

Sheet {
    id: picker
    required property var shell
    property var listing: ({})
    property string problem: ""
    readonly property string path: listing.path || ""
    heading: qsTr("选择收件目录")
    height: Math.min(shell.height - 24, 560)
    function browse(path) {
        const next = shell.cmd("listStorageFolders", {path: path});
        if (!next) {
            problem = shell.noticeText;
            return false;
        }
        listing = next;
        problem = "";
        childName.clear();
        folders.positionViewAtBeginning();
        return true;
    }
    function choose() {
        if (browse("")) open();
    }
    function back() {
        if (path) browse(listing.parent);
        else close();
    }
    function confirm() {
        const name = childName.text.trim();
        if (!path) return;
        if (name === "." || name === ".." || /[\\/:*?"<>|\x00-\x1f]/.test(name)) {
            problem = qsTr("文件夹名称无效");
            return;
        }
        if (shell.cmd("saveLocal", {inbox: name ? path + "/" + name : path}) === true)
            close();
        else
            problem = shell.noticeText;
    }
    onClosed: {
        listing = {};
        Qt.inputMethod.hide();
    }
    contentItem: ColumnLayout {
        spacing: 8
        RowLayout {
            Layout.fillWidth: true
            ActionButton {
                objectName: "storageUp"
                visible: !!picker.path
                symbol: "back"
                hint: qsTr("上一级")
                onClicked: picker.back()
            }
            Label {
                Layout.fillWidth: true
                text: picker.path || qsTr("存储设备")
                textFormat: Text.PlainText
                maximumLineCount: 2
                wrapMode: Text.WrapAnywhere
                elide: Text.ElideMiddle
            }
        }
        ListView {
            id: folders
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: picker.listing.folders || []
            ScrollBar.vertical: ScrollBar {}
            delegate: ActionButton {
                required property var modelData
                required property int index
                objectName: "storageFolder-" + index
                width: ListView.view.width
                symbol: "folder"
                text: modelData.name
                subtle: true
                onClicked: picker.browse(modelData.path)
            }
            Label {
                anchors.centerIn: parent
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                visible: !folders.count
                text: qsTr("此处没有子文件夹")
                wrapMode: Text.Wrap
                color: picker.shell.theme.muted
            }
        }
        FluentTextField {
            id: childName
            objectName: "storageChildName"
            visible: !!picker.path
            Layout.fillWidth: true
            Layout.minimumHeight: 48
            placeholderText: qsTr("新建子文件夹（可选）")
            onAccepted: Qt.inputMethod.hide()
        }
        Label {
            visible: !!text
            Layout.fillWidth: true
            text: picker.problem
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: picker.shell.theme.danger
        }
        RowLayout {
            Layout.fillWidth: true
            ActionButton {
                text: qsTr("取消")
                onClicked: picker.close()
            }
            ActionButton {
                objectName: "confirmStorageFolder"
                Layout.fillWidth: true
                primary: true
                text: qsTr("使用此目录")
                enabled: !!picker.path
                onClicked: picker.confirm()
            }
        }
    }
}
