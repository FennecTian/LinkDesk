import QtQuick
import QtQuick.Controls.Basic

Popup {
    id: popup
    required property var control
    y: control.height
    width: control.width
    height: Math.min(implicitHeight, Math.max(0, control.Window.height - topMargin - bottomMargin))
    topMargin: 6
    bottomMargin: 6
    padding: 5
    font: control.font
    palette: control.palette
    background: Rectangle {
        radius: 9
        color: popup.palette.base
        border.color: popup.palette.mid
    }
}
