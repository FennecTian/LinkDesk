// MessageTile.qml · ChatPage 时间线中的一条消息气泡。
// record 是该条消息的正文、附件和逐收件人结果。shell 提供设备显示名、文件地址和命令入口。
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

FocusScope {
    id: tile
    required property var shell
    required property var record
    required property CopyFeedback copyFeedback
    readonly property string copyKey: record.sender + "/" + record.id
    // expanded 管理这条气泡的展开状态。查看逐台回执时发出 detailsRequested，由 ChatPage 打开详情。
    property bool expanded: false
    signal detailsRequested
    // 分子只统计后端标为“已送达”的记录。群发的分母是发送时保存的目标数。
    readonly property var deliveries: record.deliveries || []
    readonly property int delivered: deliveries.filter(d => d.code === "delivered").length
    readonly property var attachments: record.items || []
    readonly property bool individualCopy: !!record.text || attachments.length > 1
    readonly property int actionSize: shell.androidUi ? 48 : 30
    // 使用附件的实际路径，收件尚未落盘或已清理时禁用。父目录由平台端解析。
    component FolderButton: ActionButton {
        required property var attachment
        implicitWidth: tile.actionSize
        implicitHeight: tile.actionSize
        enabled: !!attachment?.path
        symbol: "folder"
        subtle: true
        hint: qsTr("打开所在文件夹")
        Accessible.name: attachment?.name ? hint + " · " + attachment.name : hint
        onClicked: tile.shell.cmd("openContainingFolder", {path: attachment.path})
    }
    function copyLabel(kind) {
        return kind === "image" ? qsTr("复制图片") : qsTr("复制文件");
    }
    function copyFiles(items) {
        return tile.shell.cmd("copyAttachments", {items: items.map(item => ({path: item.path, kind: item.kind}))});
    }
    function localStatus(state) {
        switch (state) {
        case "renamed": return qsTr("已重命名");
        case "deleted": return qsTr("已删除");
        case "modified": return qsTr("已修改");
        case "unavailable": return qsTr("暂不可用");
        case "received": return qsTr("已接收");
        default: return "";
        }
    }
    // 协议上的拒收也包括校验或落盘失败。按收件端记录的决定区分，避免依赖翻译后的原因。
    function receiveFailed(item) {
        return item.state === "failed" || (item.state === "rejected" && !item.declined);
    }
    function attachmentStatus(item) {
        if (receiveFailed(item))
            return qsTr("接收失败");
        return item.state === "rejected" ? qsTr("已拒绝") : localStatus(item.state);
    }
    // 收件的文字抵达后即落库；有附件时，以各项接收、校验和保存的实际阶段显示状态。
    function incomingStatus() {
        if (attachments.some(item => receiveFailed(item)))
            return qsTr("接收失败");
        if (attachments.some(item => item.state === "rejected"))
            return qsTr("已拒绝");
        if (attachments.some(item => item.state === "cancelled"))
            return qsTr("已取消");
        if (attachments.some(item => item.state === "removed" || item.state === "removing"))
            return qsTr("已清理");
        if (attachments.some(item => item.state === "ask"))
            return qsTr("等待接收");
        for (const state of ["unavailable", "deleted", "modified"]) {
            if (attachments.some(item => item.state === state))
                return localStatus(state);
        }
        if (attachments.some(item => !item.ready))
            return qsTr("接收中");
        if (attachments.some(item => item.state === "renamed"))
            return localStatus("renamed");
        return qsTr("已接收");
    }
    height: Math.max(bubble.height, messageFolder.visible ? messageFolder.y + messageFolder.height : 0)
    activeFocusOnTab: true
    // 聚焦发件后，可按菜单键或 Shift+F10 查看回执，和右键及气泡上的回执按钮走同一路径。
    Keys.onPressed: function (event) {
        if (record.outgoing && (event.key === Qt.Key_Menu || (event.key === Qt.Key_F10 && event.modifiers & Qt.ShiftModifier))) {
            detailsRequested();
            event.accepted = true;
        }
    }
    // 气泡向列表内侧预留一列按钮的位置，窄窗口中图标和日期也能完整显示。
    Rectangle {
        id: bubble
        objectName: "bubble"
        readonly property real headerWidth: senderLabel.implicitWidth + timestamp.implicitWidth + header.spacing * 3
            + (tile.record.outgoing ? receiptButton.implicitWidth : receivedStatus.implicitWidth)
        width: Math.max(1, Math.min(tile.width - messageCopy.width - 4, tile.width * .88,
                                   Math.max(178, Math.min(525, Math.max(content.implicitWidth, headerWidth) + 24))))
        height: content.implicitHeight + 18
        anchors.right: tile.record.outgoing ? parent.right : undefined
        anchors.left: tile.record.outgoing ? undefined : parent.left
        color: tile.record.outgoing ? tile.shell.theme.selected : tile.shell.theme.surface
        radius: 12
        border.color: tile.activeFocus ? tile.shell.theme.accent : tile.shell.theme.border
        ColumnLayout {
            id: content
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.margins: 12
            anchors.verticalCenter: parent.verticalCenter
            spacing: 5
            // 状态紧随发件人名称。保留群发的逐台回执入口；日期始终靠标题右侧。
            RowLayout {
                id: header
                Layout.fillWidth: true
                spacing: 4
                Label {
                    id: senderLabel
                    objectName: "senderLabel"
                    Layout.minimumWidth: 0
                    Layout.maximumWidth: Math.max(tile.shell.theme.px(12), header.width - timestamp.implicitWidth
                        - (tile.record.outgoing ? receiptButton.implicitWidth : receivedStatus.implicitWidth) - header.spacing * 3)
                    text: tile.record.outgoing ? qsTr("我") : tile.shell.peerName(tile.record.sender)
                    textFormat: Text.PlainText
                    color: tile.shell.theme.muted
                    font.bold: true
                    font.pixelSize: tile.shell.theme.px(12)
                    elide: Text.ElideRight
                }
                ActionButton {
                    id: receiptButton
                    objectName: "deliveryStatus"
                    visible: !!tile.record.outgoing
                    subtle: true
                    implicitHeight: Math.max(20, contentItem.implicitHeight + 2)
                    horizontalPadding: 3
                    font.pixelSize: tile.shell.theme.px(11)
                    palette.buttonText: tile.shell.theme.muted
                    text: tile.deliveries.length === 1 ? tile.deliveries[0].state || qsTr("收件详情")
                        : tile.deliveries.length ? tile.delivered + "/" + tile.deliveries.length + qsTr(" 已送达") : qsTr("收件详情")
                    hint: qsTr("查看逐台回执")
                    onClicked: tile.detailsRequested()
                }
                ActionButton {
                    id: receivedStatus
                    subtle: true
                    horizontalPadding: 3
                    implicitHeight: Math.max(20, contentItem.implicitHeight + 2)
                    hint: qsTr("收件详情")
                    onClicked: tile.detailsRequested()
                    objectName: "receivedStatus"
                    visible: !tile.record.outgoing
                    text: tile.incomingStatus()
                    font.pixelSize: tile.shell.theme.px(11)
                    palette.buttonText: tile.shell.theme.muted
                }
                Item { Layout.fillWidth: true }
                Label {
                    id: timestamp
                    objectName: "timestamp"
                    text: String(tile.record.time || "")
                    textFormat: Text.PlainText
                    font.pixelSize: tile.shell.theme.px(11)
                    color: tile.shell.theme.muted
                }
            }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 1
                color: tile.shell.theme.mix(bubble.color, tile.shell.theme.text, .22)
            }
            // 正文按纯文本排版。折叠时最多显示六行；若确实截断，底部才显示展开入口。
            Label {
                id: body
                text: tile.record.text || ""
                visible: !!text
                Layout.fillWidth: true
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                maximumLineCount: tile.expanded ? 2147483647 : 6
                elide: Text.ElideRight
            }
            // 每份附件生成一个文件行。只有记录提供 thumbnail 时才加载缩略图。
            Repeater {
                model: SnapshotListModel { id: attachmentRows; rows: tile.attachments }
                delegate: ColumnLayout {
                    id: fileRow
                    required property string rowKey
                    objectName: "attachmentRow-" + rowKey
                    readonly property var modelData: attachmentRows.records.get(rowKey) || ({})
                    Layout.fillWidth: true
                    spacing: 4
                    // 将后端给出的本地路径转换成文件 URL，异步读取，要求按 240 × 180 以内的尺寸加载预览。
                    Image {
                        objectName: "attachmentPreview"
                        visible: !!fileRow.modelData.thumbnail
                        Layout.preferredHeight: visible ? 90 : 0
                        Layout.preferredWidth: 145
                        source: fileRow.modelData.thumbnail ? tile.shell.localUrl(fileRow.modelData.thumbnail) : ""
                        fillMode: Image.PreserveAspectFit
                        horizontalAlignment: Image.AlignLeft
                        asynchronous: true
                        sourceSize: Qt.size(240, 180)
                        // 点击缩略图打开 path 所指的原文件。
                        TapHandler {
                            onTapped: if (fileRow.modelData.path)
                                tile.shell.cmd("openFile", {
                                    path: fileRow.modelData.path
                                })
                        }
                    }
                    // 文件行显示附件名和字节数，取得本地路径后才允许点击或拖出。
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 3
                        ItemDelegate {
                            id: fileLink
                            objectName: "fileLink"
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Layout.minimumHeight: tile.actionSize
                            implicitWidth: Math.min(310, fileLabel.implicitWidth + 58)
                            enabled: !!fileRow.modelData.path
                            contentItem: RowLayout {
                                spacing: 8
                                Glyph {
                                    symbol: fileRow.modelData.kind === "image" ? "image" : "file"
                                    ink: tile.shell.theme.accent
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 1
                                    Label {
                                        id: fileLabel
                                        textFormat: Text.PlainText
                                        text: fileRow.modelData.name || qsTr("附件")
                                        Layout.fillWidth: true
                                        elide: Text.ElideMiddle
                                    }
                                    Label {
                                        readonly property string status: !tile.record.outgoing && tile.attachments.length > 1
                                            ? tile.attachmentStatus(fileRow.modelData) : ""
                                        text: tile.shell.bytes(fileRow.modelData.size) + (status ? " · " + status : "")
                                        Layout.fillWidth: true
                                        elide: Text.ElideRight
                                        color: tile.shell.theme.muted
                                        font.pixelSize: tile.shell.theme.px(11)
                                    }
                                }
                            }
                            background: Rectangle {
                                radius: 6
                                color: fileLink.hovered ? tile.shell.theme.hover : tile.shell.theme.inset
                            }
                            // 普通点击交给系统打开文件；拖动手势激活期间把操作留给拖出处理。
                            onClicked: if (!fileDrag.active)
                                tile.shell.cmd("openFile", {
                                    path: fileRow.modelData.path
                                })
                            // target 为空使气泡保持原位。系统接收 text/uri-list，可把文件复制到资源管理器等目标位置。
                            DragHandler {
                                id: fileDrag
                                target: null
                                enabled: !!fileRow.modelData.path
                                acceptedButtons: Qt.LeftButton
                            }
                            Drag.active: fileDrag.active
                            Drag.dragType: Drag.Automatic
                            Drag.supportedActions: Qt.CopyAction
                            Drag.mimeData: ({
                                    "text/uri-list": tile.shell.localUrl(fileRow.modelData.path)
                                })
                        }
                        // 正文混发或有多份附件时，每份附件各自提供复制和打开所在文件夹的入口。
                        ColumnLayout {
                            visible: tile.individualCopy
                            spacing: 2
                            ActionButton {
                                objectName: "attachmentCopy"
                                readonly property string copyKey: tile.copyKey + "/" + fileRow.modelData.id
                                enabled: !!fileRow.modelData.path
                                symbol: tile.copyFeedback.deadlines[copyKey] ? "check" : "copy"
                                subtle: true
                                implicitWidth: tile.actionSize
                                implicitHeight: tile.actionSize
                                hint: tile.copyLabel(fileRow.modelData.kind)
                                Accessible.name: hint + " · " + fileRow.modelData.name
                                onClicked: if (tile.copyFiles([fileRow.modelData]) === true)
                                    tile.copyFeedback.confirm(copyKey)
                            }
                            FolderButton {
                                objectName: "attachmentFolder"
                                attachment: fileRow.modelData
                            }
                        }
                    }
                    Label {
                        objectName: "attachmentError"
                        Layout.fillWidth: true
                        visible: !!text
                        text: !tile.record.outgoing && tile.receiveFailed(fileRow.modelData)
                            ? (fileRow.modelData.reason || "") : ""
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        color: tile.shell.theme.danger
                        font.pixelSize: tile.shell.theme.px(12)
                    }
                }
            }
            ActionButton {
                visible: body.truncated || tile.expanded
                text: tile.expanded ? qsTr("收起") : qsTr("展开")
                subtle: true
                implicitHeight: 25
                onClicked: tile.expanded = !tile.expanded
            }
        }
        // 右键发件触发 detailsRequested，与键盘入口共用详情窗口。
        TapHandler {
            acceptedButtons: Qt.RightButton
            onTapped: if (tile.record.outgoing)
                tile.detailsRequested()
        }
    }
    // 发件的复制键在「我」左侧，来件的在时间右侧。单个附件也可直接在此复制。
    ActionButton {
        id: messageCopy
        objectName: "messageCopy"
        x: tile.record.outgoing ? bubble.x - width - 4 : bubble.x + bubble.width + 4
        y: Math.max(0, content.y + header.y + (header.height - height) / 2)
        width: tile.actionSize
        height: tile.actionSize
        symbol: tile.copyFeedback.deadlines[tile.copyKey] ? "check" : "copy"
        subtle: true
        enabled: !!tile.record.text || (tile.attachments.length > 0 && tile.attachments.every(item => !!item.path))
        hint: tile.record.text ? qsTr("复制文字") : tile.attachments.length === 1
            ? tile.copyLabel(tile.attachments[0].kind) : qsTr("复制附件")
        onClicked: {
            const success = tile.record.text ? tile.shell.cmd("copy", {text: tile.record.text})
                                             : tile.copyFiles(tile.attachments);
            if (success === true)
                tile.copyFeedback.confirm(tile.copyKey);
        }
    }
    FolderButton {
        id: messageFolder
        objectName: "messageFolder"
        visible: !tile.individualCopy && tile.attachments.length === 1
        attachment: tile.attachments[0]
        anchors.horizontalCenter: messageCopy.horizontalCenter
        anchors.top: messageCopy.bottom
        anchors.topMargin: 2
    }
}
