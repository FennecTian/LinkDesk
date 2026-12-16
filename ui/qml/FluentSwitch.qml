// 设置项共用同一圆角开关。保留 Qt Switch 的拖动、空格键和读屏状态。
import QtQuick
import QtQuick.Controls.Basic

Switch {
    id: toggle
    focusPolicy: Qt.StrongFocus
    hoverEnabled: true
    spacing: 10
    padding: 3
    implicitWidth: leftPadding + Math.max(indicator.implicitWidth, contentItem.implicitWidth) + rightPadding
    implicitHeight: Math.max(32, contentItem.implicitHeight + topPadding + bottomPadding)
    indicator: Rectangle {
        implicitWidth: 40
        implicitHeight: 20
        x: toggle.mirrored ? toggle.width - width - toggle.rightPadding : toggle.leftPadding
        y: Math.round((toggle.height - height)/2)
        radius: height/2
        color: toggle.checked ? toggle.palette.highlight : toggle.hovered ? toggle.palette.alternateBase : toggle.palette.base
        border.color: toggle.visualFocus ? toggle.palette.text : toggle.checked ? toggle.palette.highlight : toggle.palette.placeholderText
        border.width: toggle.visualFocus ? 2 : 1
        Rectangle {
            width: toggle.down ? 15 : toggle.hovered ? 14 : 12
            height: width
            radius: width/2
            // visualPosition 已按书写方向和鼠标拖动进度换算成从左到右的位置。
            x: 4 + toggle.visualPosition * (parent.width - width - 8)
            anchors.verticalCenter: parent.verticalCenter
            color: toggle.checked ? toggle.palette.highlightedText : toggle.palette.placeholderText
            Behavior on x { enabled: !toggle.down; NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        }
    }
    contentItem: Text {
        leftPadding: !toggle.mirrored && toggle.text ? toggle.indicator.implicitWidth + toggle.spacing : 0
        rightPadding: toggle.mirrored && toggle.text ? toggle.indicator.implicitWidth + toggle.spacing : 0
        text: toggle.text
        textFormat: Text.PlainText
        font: toggle.font
        color: toggle.palette.windowText
        verticalAlignment: Text.AlignVCenter
        wrapMode: Text.Wrap
    }
}
