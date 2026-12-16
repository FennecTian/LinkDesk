// 单行与多行输入共用一层圆角底色和底边。底边沿同一个圆角轮廓收尾，键盘聚焦时加粗并使用主题色。
import QtQuick

Rectangle {
    id: frame
    required property var control
    readonly property bool readOnly: control.readOnly === true || control.editable === false
    readonly property bool focused: control.enabled && control.activeFocus
    implicitWidth: 160
    implicitHeight: 36
    radius: 6
    // 卡片和弹窗都使用 base。指针移入后填中性灰；光标仍在框内时，移开指针只改变填色。
    color: !control.enabled || readOnly ? control.palette.window
        : control.hovered ? control.palette.alternateBase : control.palette.base
    border.color: control.enabled ? control.palette.mid : control.palette.alternateBase

    // 从同样的圆角轮廓截取底部一条，直接盖住原边框，焦点线上方不会再露出一条灰边。
    Item {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: frame.focused ? 2 : 1
        clip: true
        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: frame.height
            radius: frame.radius
            color: frame.focused ? frame.control.palette.highlight
                : !frame.control.enabled || frame.readOnly ? frame.control.palette.mid : frame.control.palette.placeholderText
        }
    }
}
