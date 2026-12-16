// 可编辑地址列表与普通下拉框共享同一组选中、悬停和键盘焦点样式。
import QtQuick
import QtQuick.Controls.Basic

ItemDelegate {
    id: row
    required property bool current
    property int normalWeight: Font.Normal
    readonly property bool emphasized: highlighted || down
    width: ListView.view.width
    leftPadding: 12
    rightPadding: 12
    topPadding: 6
    bottomPadding: 6
    font.weight: current ? Font.DemiBold : normalWeight
    Accessible.selectable: true
    Accessible.selected: current
    hoverEnabled: true
    contentItem: Text {
        text: row.text
        textFormat: Text.PlainText
        font: row.font
        elide: Text.ElideRight
        verticalAlignment: Text.AlignVCenter
        horizontalAlignment: row.mirrored ? Text.AlignRight : Text.AlignLeft
        color: !row.enabled ? row.palette.active.placeholderText
                            : row.emphasized ? row.palette.highlightedText : row.palette.windowText
    }
    background: Rectangle {
        implicitHeight: 32
        radius: 5
        color: !row.enabled ? row.palette.base : row.emphasized ? row.palette.highlight
                              : row.hovered ? row.palette.midlight : row.palette.base
        // 轮廓跟随行的圆角；高对比配色下移动方向键时，边线和文字均使用高亮前景色。
        border.width: row.enabled && (row.highlighted || row.visualFocus) ? 1 : 0
        border.color: row.emphasized ? row.palette.highlightedText : row.palette.highlight
        // 方向键移动的是高亮行。已保存的当前项保留粗体和竖线，直到使用者确认新选择。
        Rectangle {
            visible: row.current
            anchors.verticalCenter: parent.verticalCenter
            x: row.mirrored ? parent.width - width - 3 : 3
            width: 3
            height: Math.min(parent.height - 8, 16)
            radius: 1.5
            color: !row.enabled ? row.palette.active.placeholderText
                                : row.emphasized ? row.palette.highlightedText : row.palette.highlight
        }
    }
}
