// Sheet.qml · 供设置表单、收件详情和操作确认共用的模态弹窗。
// 调用页面传入 heading 和 contentItem，再由各自的确认按钮保存表单或执行命令。
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

Dialog {
    id: sheet
    property string heading
    // 弹窗打开后取得焦点，背后的页面暂时不可操作。Overlay 属于当前窗口，可覆盖侧栏和内容区。
    modal: true
    focus: true
    parent: Overlay.overlay
    anchors.centerIn: parent
    // 宽窗口内最多取 620 像素；窄窗口内给两侧各留 18 像素。
    width: Math.min(parent ? parent.width - 36 : 620, 620)
    padding: 22
    topPadding: 12
    bottomPadding: 20
    // Esc 可直接关闭弹窗。关闭动作本身不会执行调用页的确认命令。
    closePolicy: Popup.CloseOnEscape
    // 标题使用固定的留白和字号，正文由调用页自己的控件或列表填充。
    header: Label {
        text: sheet.heading
        textFormat: Text.PlainText
        font.pixelSize: Math.round((sheet.ApplicationWindow.window?.font.pixelSize || 14) * 22 / 14)
        font.weight: Font.DemiBold
        color: sheet.palette.windowText
        leftPadding: 22
        topPadding: 20
        bottomPadding: 4
    }
    background: Rectangle {
        radius: 14
        color: sheet.palette.base
        border.color: sheet.palette.mid
    }
    // 遮罩颜色在此定义，遮挡背后界面和拦截输入由 Qt 的模态弹窗机制负责。
    Overlay.modal: Rectangle {
        color: Qt.rgba(0, 0, 0, .4)
    }
}
