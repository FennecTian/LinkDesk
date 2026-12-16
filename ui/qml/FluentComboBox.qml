// Basic ComboBox 管理弹出方向、键盘选取和鼠标激活。弹层留出的内边距让滚动的选项避开外框圆角。
import QtQuick
import QtQuick.Controls.Basic

ComboBox {
    id: box
    hoverEnabled: true
    background: Rectangle {
        implicitWidth: 140
        implicitHeight: 40
        radius: 6
        color: box.enabled && (box.down || box.hovered) ? box.palette.alternateBase : box.palette.base
        border.width: box.visualFocus ? 2 : 1
        border.color: box.visualFocus ? box.palette.highlight : box.palette.mid
    }

    popup: FluentChoicePopup {
        control: box
        contentItem: ListView {
            clip: true
            implicitHeight: contentHeight
            model: box.delegateModel
            currentIndex: box.highlightedIndex
            highlightMoveDuration: 0
            ScrollIndicator.vertical: ScrollIndicator {}
        }
    }

    delegate: FluentChoiceRow {
        required property int index
        required property var model
        required property var modelData
        normalWeight: box.font.weight
        hoverEnabled: box.hoverEnabled
        current: index === box.currentIndex
        highlighted: index === box.highlightedIndex
        enabled: box.enabled
        text: box.textRole ? (Array.isArray(box.model) ? modelData[box.textRole] : model[box.textRole]) : modelData
    }
}
