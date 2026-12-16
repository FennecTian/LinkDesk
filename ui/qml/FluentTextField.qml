// 沿用 Qt TextField 的光标、输入法、验证器和上下文菜单。让鼠标选择、键盘全选使用同一组前景与底色。
import QtQuick
import QtQuick.Controls.Basic

TextField {
    id: field
    hoverEnabled: true
    selectByMouse: true
    leftPadding: 11
    rightPadding: 11
    topPadding: 6
    bottomPadding: 7
    color: enabled ? palette.text : palette.placeholderText
    placeholderTextColor: palette.placeholderText
    selectionColor: palette.highlight
    selectedTextColor: palette.highlightedText
    background: FluentInputBackground { control: field }
}
