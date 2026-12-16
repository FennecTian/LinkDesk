// FormField.qml · 设置页和编辑弹窗共用的一组“标题＋输入控件”。
// 调用处提供标题和控件，业务值仍由具体的文本框、选择框读写。
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

ColumnLayout {
    id: field
    // label 直接映射到标题文字，调用处可以写 label: qsTr(…)。
    property alias label: caption.text
    // 默认属性把调用处写入的子控件放进 body.data，使它们排在标题下方。
    default property alias controls: body.data
    spacing: 5
    // 标题按纯文本显示，字体样式在各个表单中保持一致。
    Label {
        id: caption
        color: palette.placeholderText
        font.pixelSize: Math.round((ApplicationWindow.window?.font.pixelSize || 14) * 12 / 14)
        textFormat: Text.PlainText
    }
    // 输入区既可以放一个控件，也可以放一行，例如收件目录输入框及浏览按钮。
    ColumnLayout {
        id: body
        Layout.fillWidth: true
        spacing: 4
    }
}
