// 控件自己的提示框跟随所在窗口的调色板。窗口失去悬停时由调用者关闭。
import QtQuick
import QtQuick.Controls.Basic

ToolTip {
    id: tip
    delay: 500
    margins: 6
    horizontalPadding: 11
    verticalPadding: 6
    contentItem: Text {
        text: tip.text
        font: tip.font
        color: tip.palette.toolTipText
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
    }
    background: Rectangle {
        radius: 7
        color: tip.palette.toolTipBase
        border.color: tip.palette.mid
    }
}
