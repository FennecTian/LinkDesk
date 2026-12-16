// 当前值只在提交成功后改变。快照中的传输进度更新不会覆盖正在输入的地址。
import QtQuick
import QtQuick.Controls.Basic

FocusScope {
    id: box
    required property var shell
    required property string field
    required property string label
    property string automaticLabel
    readonly property bool isPort: field === "networkPort" || field === "port"
    readonly property string selected: {
        const value = shell.local[field];
        return value === undefined || (field === "networkPort" && !Number(value)) ? "" : String(value);
    }
    readonly property var choices: shell.local.endpointHistory?.[field] || (selected ? [selected] : [])
    property bool editing: false
    property alias editText: input.text
    implicitWidth: 180
    implicitHeight: Math.max(38, input.implicitHeight)
    Accessible.role: Accessible.ComboBox
    Accessible.name: label
    function selectValue(value) {
        const args = {};
        args[field] = isPort ? Number(value) : value;
        if (shell.cmd("saveLocal", args) !== false) {
            committed(value);
            menu.close();
        }
    }
    function committed(value) {
        input.text = isPort && value ? String(Number(value)) : value;
        editing = false;
    }
    function validated() {
        const value = input.text.trim();
        if (isPort && value && (!/^\d+$/.test(value) || Number(value) > 65535
                || (field === "networkPort" && Number(value) < 1))) {
            shell.say(qsTr("请输入有效的 TCP 端口"));
            return;
        }
        if (field === "port" && !value) {
            shell.say(qsTr("监听端口填 0 时自动分配"));
            return;
        }
        return value;
    }
    function submit() {
        const value = validated();
        if (value !== undefined) selectValue(value);
    }
    function openChoices() {
        if (menu.opened) { menu.close(); return; }
        menu.open();
        rows.currentIndex = Math.max(0, rows.model.indexOf(selected));
        rows.forceActiveFocus();
    }
    Component.onCompleted: input.text = selected
    onSelectedChanged: if (input && !editing) {
        input.text = selected;
        editing = false;
    }
    FluentTextField {
        id: input
        objectName: box.field + "Input"
        anchors.fill: parent
        rightPadding: 42
        selectByMouse: true
        Accessible.name: box.label
        placeholderText: box.automaticLabel
        onTextEdited: box.editing = text.trim() !== box.selected
        onAccepted: box.submit()
        Keys.onDownPressed: box.openChoices()
        Keys.onEscapePressed: { text = box.selected; box.editing = false; }
    }
    ActionButton {
        objectName: box.field + "AcceptOrExpand"
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        width: 36
        height: parent.height - 4
        subtle: true
        symbol: box.editing ? "check" : "chevronDown"
        hint: box.editing ? qsTr("接受输入") : qsTr("选择已保存的值")
        onClicked: box.editing ? box.submit() : box.openChoices()
    }
    FluentChoicePopup {
        id: menu
        control: input
        objectName: box.field + "Popup"
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        contentItem: ListView {
            id: rows
            implicitHeight: contentHeight
            highlightMoveDuration: 0
            clip: true
            model: box.automaticLabel && !box.choices.includes("") ? [""].concat(Array.from(box.choices)) : Array.from(box.choices)
            Keys.onReturnPressed: if (currentIndex >= 0) box.selectValue(model[currentIndex])
            Keys.onEnterPressed: if (currentIndex >= 0) box.selectValue(model[currentIndex])
            ScrollIndicator.vertical: ScrollIndicator {}
            delegate: FluentChoiceRow {
                id: row
                required property string modelData
                required property int index
                normalWeight: input.font.weight
                current: modelData === box.selected
                onHoveredChanged: if (hovered) rows.currentIndex = index
                highlighted: ListView.isCurrentItem
                text: modelData || box.automaticLabel
                rightPadding: forget.visible ? 40 : 12
                onClicked: box.selectValue(modelData)
                ActionButton {
                    id: forget
                    objectName: "forget-" + box.field + "-" + modelData
                    visible: !!modelData && !(box.field === "host" && modelData === "0.0.0.0")
                             && !(box.field === "port" && modelData === "0")
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    width: 32
                    height: parent.height
                    palette.buttonText: hovered || down ? input.palette.windowText : row.contentItem.color
                    subtle: true
                    symbol: "close"
                    hint: qsTr("移除这个值")
                    onClicked: if (box.shell.cmd("removeEndpointChoice", {field: box.field, value: modelData}) !== false)
                        menu.close()
                }
            }
        }
    }
}
