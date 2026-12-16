import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ColumnLayout {
    id: page
    required property var shell
    readonly property var theme: shell.theme
    spacing: 12

    RowLayout {
        Layout.fillWidth: true
        spacing: 12
        Rectangle {
            Layout.preferredWidth: page.theme.px(46)
            Layout.preferredHeight: Layout.preferredWidth
            radius: 11
            color: page.theme.accent
            Accessible.ignored: true
            Glyph {
                anchors.centerIn: parent
                width: parent.width * .62
                height: width
                symbol: "transfer"
                ink: page.theme.accentText
            }
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2
            Label {
                objectName: "aboutProduct"
                text: "LinkDesk"
                font.pixelSize: page.theme.px(22)
                font.weight: Font.DemiBold
            }
            Label {
                objectName: "aboutVersion"
                text: qsTr("版本 %1").arg(Qt.application.version)
                color: page.theme.muted
            }
        }
    }
    Rectangle {
        Layout.fillWidth: true
        implicitHeight: 1
        color: page.theme.border
    }
    RowLayout {
        Layout.fillWidth: true
        Label {
            id: licenseHeading
            Layout.fillWidth: true
            text: qsTr("许可证")
            font.pixelSize: page.theme.px(18)
            font.weight: Font.DemiBold
        }
        ActionButton {
            objectName: "copyLicense"
            symbol: feedback.deadlines.license ? "check" : "copy"
            hint: qsTr("复制许可证")
            subtle: true
            enabled: license.text.length > 0
            onClicked: if (page.shell.cmd("copy", {text: license.text}) === true)
                feedback.confirm("license")
        }
    }
    CopyFeedback { id: feedback }
    TextArea {
        id: license
        objectName: "aboutLicense"
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Layout.preferredWidth: 0
        padding: 0
        readOnly: true
        selectByMouse: true
        activeFocusOnTab: true
        textFormat: TextEdit.PlainText
        wrapMode: TextEdit.Wrap
        text: page.shell.backend.licenseText
        color: page.theme.text
        selectionColor: page.theme.accent
        selectedTextColor: page.theme.accentText
        Accessible.name: licenseHeading.text
        background: null
    }
}
