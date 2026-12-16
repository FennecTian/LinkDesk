// 按本机范围保存一项刷新间隔。命令行保存的自定义数值也在列表中显示。
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

GridLayout {
    id: row
    required property var shell
    required property string field
    required property string label
    required property var choices
    required property int fallback
    property bool milliseconds: false
    property string actionText: ""
    signal actionRequested
    readonly property int saved: shell.local[field] ?? fallback
    readonly property var values: choices.includes(saved) ? choices : choices.concat([saved]).sort((a, b) => a - b)
    readonly property int selectorWidth: shell.theme.px(148)
    Layout.fillWidth: true
    columns: width >= caption.implicitWidth + selectorWidth + columnSpacing
             + (actionText ? action.implicitWidth + columnSpacing : 0) ? 3 : 1
    Label {
        id: caption
        text: row.label
        Layout.fillWidth: true
        wrapMode: Text.Wrap
    }
    FluentComboBox {
        objectName: row.field
        Accessible.name: row.label
        Layout.fillWidth: row.columns === 1
        Layout.preferredWidth: row.selectorWidth
        Layout.minimumWidth: 0
        Layout.minimumHeight: row.shell.androidUi ? 48 : implicitHeight
        model: row.values.map(value => !value ? qsTr("关闭")
            : row.milliseconds ? qsTr("%1 毫秒").arg(value)
            : value % 60 === 0 ? qsTr("%1 分钟").arg(value / 60) : qsTr("%1 秒").arg(value))
        currentIndex: row.values.indexOf(row.saved)
        onActivated: index => {
            const change = {};
            change[row.field] = row.values[index];
            if (row.shell.cmd("saveLocal", change) === false)
                currentIndex = Qt.binding(() => row.values.indexOf(row.saved));
        }
    }
    ActionButton {
        id: action
        objectName: row.field + "Action"
        visible: !!row.actionText
        Layout.fillWidth: row.columns === 1
        text: row.actionText
        onClicked: row.actionRequested()
    }
}
