// 多行框保留 TextArea 的原生选区与编辑菜单，放入 ScrollView 后由视口管理滚动范围。
import QtQuick
import QtQuick.Controls.Basic

TextArea {
    id: area
    hoverEnabled: true
    selectByMouse: true
    leftPadding: 11
    rightPadding: 11
    topPadding: 8
    bottomPadding: 9
    color: enabled ? palette.text : palette.placeholderText
    placeholderTextColor: palette.placeholderText
    selectionColor: palette.highlight
    selectedTextColor: palette.highlightedText
    background: FluentInputBackground { control: area }
}
