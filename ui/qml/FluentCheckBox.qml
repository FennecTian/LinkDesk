import QtQuick
import QtQuick.Controls.Basic

CheckBox {
    id: box
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    spacing: 8
    indicator: Rectangle {
        implicitWidth: 20
        implicitHeight: 20
        x: box.mirrored ? box.width - width - box.rightPadding : box.leftPadding
        anchors.verticalCenter: parent.verticalCenter
        radius: 5
        color: box.checked ? box.palette.highlight : box.hovered ? box.palette.alternateBase : box.palette.base
        border.width: box.visualFocus ? 2 : 1
        border.color: box.visualFocus ? box.palette.highlight : box.checked ? color : box.palette.placeholderText
        Glyph {
            anchors.centerIn: parent
            width: 16
            height: 16
            visible: box.checked
            symbol: "check"
            ink: box.palette.highlightedText
        }
    }
}
