// GroupEditor.qml · 在本机创建、编辑和移除收件人组合。
// 已有组合分别保存名称和成员，新建组合在名称和成员完整后创建。
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

Sheet {
    id: dlg
    objectName: "recipientGroupEditor"
    required property var shell
    // 已有组合用稳定编号关联。新建时编号为空，由后端在保存时分配。
    property string groupId: ""
    property string savedName: ""
    property var members: []
    heading: groupId ? qsTr("编辑收件人组合") : qsTr("新建收件人组合")
    // 每次打开都复制名称和成员数组，取消后再次打开会读回已保存的组合。
    function edit(group) {
        groupId = group ? group.id : "";
        savedName = group ? group.name : "";
        nameBox.text = savedName;
        members = group ? Array.from(group.members) : [];
        open();
        nameBox.forceActiveFocus();
    }
    function setMembers(ids) {
        if (groupId && shell.cmd("saveGroup", {id: groupId, name: savedName, members: ids}) === false)
            return false;
        members = ids;
        if (groupId && shell.groupId === groupId) shell.choose(members, groupId);
        return true;
    }
    contentItem: ColumnLayout {
        spacing: 10
        // 名称供侧栏显示，成员关系使用设备编号记录。
        FormField {
            label: qsTr("组合名称")
            Layout.fillWidth: true
            FluentTextField {
                id: nameBox
                objectName: "recipientGroupName"
                onAccepted: {
                    if (!groupId) {
                        if (saveButton.enabled) saveButton.clicked();
                    } else if (text.trim() && shell.cmd("saveGroup", {id: groupId, name: text.trim(), members: dlg.members}) !== false)
                        dlg.savedName = text.trim();
                }
                Layout.fillWidth: true
                maximumLength: 48
                placeholderText: qsTr("例如，办公室")
            }
        }
        Label {
            text: qsTr("收件设备")
            font.bold: true
        }
        // 列表来自本机已知设备；成员数组里包含该设备编号时，勾选框显示为选中。
        ListView {
            objectName: "recipientGroupMembers"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(250, contentHeight)
            clip: true
            model: dlg.shell.peers
            delegate: FluentSwitch {
                required property var modelData
                objectName: "groupMember-" + modelData.id
                width: ListView.view.width
                height: Math.max(38, implicitHeight)
                text: modelData.name
                checked: dlg.members.indexOf(modelData.id) >= 0
                // toggle 返回新数组。重新赋值会刷新勾选状态及保存按钮。
                onClicked: if (!dlg.setMembers(dlg.shell.toggle(dlg.members, modelData.id)))
                    checked = Qt.binding(() => dlg.members.indexOf(modelData.id) >= 0)
            }
        }
        RowLayout {
            Layout.fillWidth: true
            // 删除成功后，若该组合正用于撰写，清空下一条消息的收件人选择。
            ActionButton {
                visible: !!dlg.groupId
                text: qsTr("移除组合")
                danger: true
                onClicked: {
                    if (dlg.shell.cmd("deleteGroup", {
                        id: dlg.groupId
                    }) === false)
                        return;
                    if (dlg.shell.groupId === dlg.groupId)
                        dlg.shell.choose([], "");
                    dlg.close();
                }
            }
            Item {
                Layout.fillWidth: true
            }
            // 关闭时丢弃未确认的名称或尚未创建的组合。
            ActionButton {
                text: dlg.groupId ? qsTr("关闭") : qsTr("取消")
                onClicked: dlg.close()
            }
            // 保存需要非空名称和至少一名成员。写入遇到错误时保留表单供修改。
            ActionButton {
                id: saveButton
                text: qsTr("保存组合")
                primary: true
                enabled: !!nameBox.text.trim() && dlg.members.length > 0
                onClicked: {
                    const result = dlg.shell.cmd("saveGroup", {
                        id: dlg.groupId,
                        name: nameBox.text.trim(),
                        members: dlg.members
                    });
                    if (result === false)
                        return;
                    // 保存后把当前收件人切换到这个组合。已有组合沿用原编号，新组合优先使用后端刚分配的编号。
                    const group = dlg.shell.groups.find(g => g.name === nameBox.text.trim() && g.members.length === dlg.members.length && g.members.every(x => dlg.members.indexOf(x) >= 0));
                    dlg.shell.choose(dlg.members, dlg.groupId || (typeof result === "string" ? result : (group ? group.id : "")));
                    dlg.close();
                }
            }
        }
    }
}
