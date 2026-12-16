// ActionButton.qml · 窗口共用的操作按钮。
// 调用页面选择图标、文字和外观，在 onClicked 中处理实际操作。
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

Button {
    id: btn
    // symbol 对应 Glyph 中的图标名称。primary 用于主操作，subtle 用于轻量按钮，danger 标出删除等操作。
    property string symbol: ""
    property int glyphSize: 17
    property bool primary: false
    property bool subtle: false
    property bool danger: false
    property string hint: ""
    // active 由页面设置，例如表示过滤条件已生效。按下与悬停则由 Button 自身跟踪。
    property bool active: false
    readonly property color ink: primary ? palette.highlightedText : danger ? (ApplicationWindow.window?.theme.danger || palette.buttonText) : active ? palette.accent : palette.buttonText
    // StrongFocus 让使用鼠标及 Tab 键的用户都能聚焦按钮。
    focusPolicy: Qt.StrongFocus
    hoverEnabled: true
    readonly property real minimumTarget: ApplicationWindow.window?.androidUi ? 48 : 36
    implicitHeight: Math.max(minimumTarget, contentItem.implicitHeight + 12)
    // 按文字和图标的实际宽度加上内边距来估算按钮宽度。只有图标时使用较小留白。
    horizontalPadding: text.length ? 13 : 9
    implicitWidth: Math.max(minimumTarget, contentItem.implicitWidth + 2 * horizontalPadding)
    // 只有图标时用 hint 作为读屏名称；鼠标悬停半秒后显示相同的提示。
    Accessible.name: text || hint
    AppToolTip { text: btn.hint; visible: btn.hovered && btn.hint.length > 0 }
    opacity: enabled ? 1 : 0.48
    // 主按钮根据按下、悬停和普通状态取色。键盘焦点用独立描边标出。
    background: Rectangle {
        radius: 8
        color: btn.primary ? (btn.down ? Qt.darker(btn.palette.highlight, 1.16) : btn.hovered ? Qt.lighter(btn.palette.highlight, 1.06) : btn.palette.highlight) : btn.active ? (btn.ApplicationWindow.window?.theme.selected || btn.palette.alternateBase) : btn.hovered || btn.down ? btn.palette.alternateBase : btn.subtle ? "transparent" : btn.palette.base
        border.width: btn.visualFocus ? 2 : btn.subtle || btn.primary || btn.active ? 0 : 1
        border.color: btn.visualFocus ? btn.palette.accent : btn.palette.mid
    }
    // 用文字的自然宽度计算按钮所需空间，父布局给定宽度后再对标题省略。纯图标按钮保持居中。
    contentItem: Item {
        id: face
        readonly property int gap: btn.text && btn.symbol ? 7 : 0
        readonly property real iconWidth: btn.symbol ? btn.glyphSize : 0
        implicitWidth: iconWidth + gap + caption.implicitWidth
        implicitHeight: Math.max(iconWidth, caption.implicitHeight)
        Row {
            anchors.centerIn: parent
            spacing: face.gap
            Glyph {
                visible: !!btn.symbol
                symbol: btn.symbol
                ink: btn.ink
                width: face.iconWidth
                height: width
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                id: caption
                visible: !!btn.text
                width: Math.max(0, Math.min(implicitWidth, face.width - face.iconWidth - face.gap))
                anchors.verticalCenter: parent.verticalCenter
                text: btn.text
                textFormat: Text.PlainText
                font: btn.font
                color: btn.ink
                elide: Text.ElideRight
            }
        }
    }
}
