// SettingsPage.qml · 本机身份、配对和设备网络的设置页。
// Main 用 section 指定当前分区，并传入窗口对象 shell 和正在撰写的 draftFiles。
// 页面从 shell.snapshot 读取设备、通道和配对申请，把用户确认后的改动通过 shell.cmd 交给后端。
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic
import QtQuick.Dialogs as Native

Item {
    id: page
    required property var shell
    // 清理粘贴缓存时要用到会话页这份附件名单，以免删掉已粘贴但尚未发送的图片。
    property var draftFiles: []
    property string section: "identity"
    property var forwards: []
    property var listedIds: []
    readonly property string savedForwards: JSON.stringify(local.forwardAllow || [])
    readonly property string savedWhitelist: JSON.stringify(local.whitelist || [])
    onSavedForwardsChanged: forwards = JSON.parse(savedForwards)
    onSavedWhitelistChanged: listedIds = JSON.parse(savedWhitelist)
    readonly property var theme: shell.theme
    readonly property var local: shell.local
    readonly property bool externalInbox: shell.androidUi && !!local.defaultInbox && local.inbox !== local.defaultInbox
    readonly property bool storageAllowed: !!shell.androidDraft?.storageAllowed
    function storageBack() {
        if (!inboxPicker.visible) return false;
        inboxPicker.back();
        return true;
    }
    AndroidInboxPicker {
        id: inboxPicker
        objectName: "androidInboxPicker"
        shell: page.shell
    }
    onStorageAllowedChanged: if (!storageAllowed && inboxPicker.visible) inboxPicker.close()
    readonly property var peers: shell.peers
    readonly property var channels: shell.snapshot.channels || []
    // 没有直连通道的已信任设备仍可从卡片新建第一条通道。
    readonly property var channelDevices: Array.from(channels).concat(peers.filter(p => p.trusted && !channels.some(c => c.id === p.id)))
    // 白名单检查依据当前范围已生效的配置。只有开启白名单且该身份不在名单上时，才要求显式勾选准入。
    function needsAdmission(id) {
        return !!id && !!local.whitelistEnabled && (local.whitelist || []).indexOf(id) < 0;
    }
    function saveField(field, value) {
        const args = {};
        args[field] = value;
        return shell.cmd("saveLocal", args) !== false;
    }
    function saveForwards(list) {
        if (saveField("forwardAllow", list))
            forwards = list;
    }
    function saveInputs() {
        const changes = network.edits();
        if (changes === undefined)
            return;
        const inputs = [labelBox, inboxBox, quotaBox].filter(box => box.pending);
        for (const box of inputs)
            changes[box.field] = box.value();
        if (Object.keys(changes).length && shell.cmd("saveLocal", changes) !== false) {
            network.committed();
            for (const box of inputs) box.pending = false;
        }
    }
    component SettingInput: FluentTextField {
        required property string field
        required property string saved
        property bool pending: false
        function value() { return field === "quotaMiB" ? Number(text) : text.trim(); }
        function submit() {
            if (acceptableInput && text.trim() && page.saveField(field, value()))
                pending = false;
        }
        Component.onCompleted: if (!pending) text = saved
        onSavedChanged: if (!pending) text = saved
        onTextEdited: pending = true
        onAccepted: submit()
    }
    component LocalSwitch: FluentSwitch {
        required property string field
        property bool fallback: false
        // 窄屏大字号时允许开关说明换行，避免把同一列的刷新选项挤出卡片。
        Layout.minimumWidth: 0
        Layout.fillWidth: true
        checked: page.local[field] ?? fallback
        onClicked: if (!page.saveField(field, checked)) checked = Qt.binding(() => page.local[field] ?? fallback)
    }
    function editChannel(id) {
        const device = channelDevices.find(d => d.id === id);
        if (device)
            editor.edit(device);
    }
    function remove(device, path) {
        confirmDelete.device = device;
        confirmDelete.path = path;
        confirmDelete.open();
    }
    // 切换设置分区后等布局更新完成，将滚动位置移回顶部。
    onSectionChanged: Qt.callLater(function () {
        if (scroll.contentItem)
            scroll.contentItem.contentY = 0;
    })
    Native.FolderDialog {
        id: folder
        title: qsTr("选择收件目录")
        onAccepted: {
            inboxBox.text = selectedFolder.toString();
            inboxBox.pending = true;
            inboxBox.submit();
        }
    }
    // 页顶标题随 section 变化，下方滚动区只展示当前分区的配置卡片。
    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: page.shell.headerHeight
            color: page.theme.surface
            Rectangle {
                objectName: "settingsHeaderLine"
                anchors.bottom: parent.bottom
                width: parent.width
                height: 1
                color: page.theme.border
            }
            ColumnLayout {
                id: pageHeading
                anchors.left: parent.left
                anchors.leftMargin: page.shell.drawerLayout ? 60 : page.shell.narrow ? 16 : 30
                anchors.right: parent.right
                anchors.rightMargin: page.shell.narrow ? 16 : 30
                anchors.verticalCenter: parent.verticalCenter
                spacing: 2
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: section === "identity" ? qsTr("本机设置") : section === "channels" ? qsTr("设备与通道")
                        : section === "theme" ? qsTr("主题") : section === "about" ? qsTr("关于") : qsTr("设备网络")
                    font.pixelSize: page.theme.px(24)
                    font.weight: Font.DemiBold
                }

            }
        }
        // 每张卡片随窗口宽度排版；高度不足时由这一处滚动区承接整页内容。
        ScrollView {
            id: scroll
            objectName: "settingsScroll"
            Layout.fillHeight: true
            Layout.fillWidth: true
            clip: true
            contentWidth: availableWidth
            ColumnLayout {
                width: scroll.availableWidth
                spacing: 14
                Item {
                    Layout.preferredHeight: 2
                }
                // 打开主题页时才枚举系统字体，关闭后由 Loader 释放预览图片和对话框。
                Loader {
                    active: page.section === "theme"
                    visible: active
                    Layout.fillWidth: true
                    Layout.leftMargin: page.shell.narrow ? 10 : 24
                    Layout.rightMargin: Layout.leftMargin
                    sourceComponent: ThemePage { shell: page.shell }
                }
                Card {
                    visible: page.section === "about"
                    Loader {
                        Layout.fillWidth: true
                        active: page.section === "about"
                        sourceComponent: AboutPage { shell: page.shell }
                    }
                }
                // 本机设置分区先列待审批申请。申请编号指向本次握手，peerId 指向提出申请的设备。
                Repeater {
                    model: page.section === "identity" ? page.shell.approvalRequests : []
                    delegate: Card {
                        id: pairRow
                        required property var modelData
                        readonly property bool indirect: modelData.method === "indirect"
                        CardTitle {
                            text: pairRow.indirect ? qsTranslate("PairRequestDialog", "收到设备信任请求") : qsTr("收到配对申请")
                        }
                        // 展示对方名称、UUID 及完整公钥指纹，供双方通过可信渠道核对。
                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.WrapAnywhere
                            textFormat: Text.PlainText
                            text: (pairRow.modelData.name || qsTr("对方设备")) + "\nUUID  " + pairRow.modelData.peerId + qsTr("\n公钥指纹  ") + pairRow.modelData.fingerprint
                        }
                        // 拒绝和确认都用申请编号答复。启用白名单时，新身份还需要勾选“加入本范围白名单”。
                        GridLayout {
                            id: pairActions
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            columns: width >= rejectPair.implicitWidth + confirmPair.implicitWidth + columnSpacing ? 2 : 1
                            ActionButton {
                                id: rejectPair
                                Layout.fillWidth: page.shell.androidUi
                                text: qsTr("拒绝")
                                onClicked: page.shell.cmd(pairRow.indirect ? "answerIndirectTrust" : "answerPair", {
                                    id: pairRow.modelData.id,
                                    allow: false
                                })
                            }
                            ActionButton {
                                id: confirmPair
                                Layout.fillWidth: page.shell.androidUi
                                text: pairRow.indirect ? qsTranslate("PairRequestDialog", "信任该设备") : qsTr("确认指纹并配对")
                                primary: true
                                enabled: !page.needsAdmission(pairRow.modelData.peerId) || admitRequest.checked
                                onClicked: page.shell.cmd(pairRow.indirect ? "answerIndirectTrust" : "answerPair", {
                                    id: pairRow.modelData.id,
                                    allow: true,
                                    admit: admitRequest.checked
                                })
                            }
                        }
                        FluentSwitch {
                            id: admitRequest
                            visible: page.needsAdmission(pairRow.modelData.peerId)
                            text: qsTr("将此身份加入本范围白名单")
                        }
                    }
                }
                // 本机身份来自当前资料。UUID 用于关联设备记录，公钥指纹用于在对方机器上核对身份。
                Card {
                    visible: page.section === "identity"
                    CardTitle {
                        text: qsTr("设备身份")
                    }
                    Label {
                        text: "UUID   " + (page.local.id || qsTr("正在初始化"))
                        textFormat: Text.PlainText
                        Layout.fillWidth: true
                        wrapMode: Text.WrapAnywhere
                    }
                    Label {
                        text: qsTr("公钥指纹   ") + (page.local.fingerprint || qsTr("读取中"))
                        textFormat: Text.PlainText
                        Layout.fillWidth: true
                        wrapMode: Text.WrapAnywhere
                        color: page.theme.muted
                        font.pixelSize: page.theme.px(12)
                    }
                    // 让后端签发一次性邀请，成功取得邀请字符串后再复制到系统剪贴板。
                    ActionButton {
                        text: qsTr("复制一次性邀请（5 分钟）")
                        enabled: page.local.pairMode !== "manual" && !!page.local.actualPort
                        primary: true
                        symbol: "link"
                        onClicked: {
                            const invitation = page.shell.cmd("createInvite", {});
                            if (invitation && typeof invitation === "string") {
                                page.shell.cmd("copy", {
                                    text: invitation
                                });
                                page.shell.say(qsTr("已复制一次性邀请，请通过可信渠道交给对方"));
                            }
                        }
                    }
                    // 普通身份卡用于手动交换信任，直接复制当前快照中的 identityCard。
                    ActionButton {
                        text: qsTr("复制本机身份卡")
                        symbol: "device"
                        enabled: !!page.local.identityCard
                        onClicked: {
                            page.shell.cmd("copy", {
                                text: page.local.identityCard
                            });
                            page.shell.say(qsTr("已复制本机身份卡"));
                        }
                    }
                }
                Card {
                    visible: page.section === "identity"
                    CardTitle {
                        text: qsTr("本机配置")
                    }
                    // 复用通道编辑器，第二个参数 true 表示编辑新邻居的默认规则，后端会在新建通道时复制。
                    ActionButton {
                        text: qsTr("新通道默认规则")
                        onClicked: editor.edit({
                            policy: page.local.channelDefaults || {}
                        }, true)
                    }
                    // 显示当前网络范围。输入另一个范围名后打开新窗口，当前窗口继续使用原来的范围。
                    FormField {
                        Layout.fillWidth: true
                        label: qsTr("当前网络范围") + "  ·  " + String(page.local.scope || "")
                        RowLayout {
                            visible: !page.shell.androidUi
                            Layout.fillWidth: true
                            FluentTextField {
                                id: scopeName
                                onAccepted: if (openScopeButton.enabled) openScopeButton.clicked()
                                Layout.fillWidth: true
                                maximumLength: 64
                                placeholderText: qsTr("输入要打开的网络范围名称")
                            }
                            ActionButton {
                                id: openScopeButton
                                text: qsTr("在新窗口打开")
                                enabled: !!scopeName.text.trim() && scopeName.text.trim() !== page.local.scope
                                onClicked: page.shell.cmd("openScope", {
                                    scope: scopeName.text.trim()
                                })
                            }
                        }
                    }
                    FormField {
                        Layout.fillWidth: true
                        label: qsTr("设备名称")
                        SettingInput {
                            id: labelBox
                            objectName: "localDeviceName"
                            field: "name"
                            saved: page.local.name || ""
                            Layout.fillWidth: true
                            maximumLength: 64
                        }
                    }
                    // 监听开关、绑定地址和端口控制入站连接，下面的状态行显示实际监听结果。
                    LocalSwitch {
                        id: listening
                        objectName: "localListen"
                        field: "listen"
                        fallback: true
                        text: qsTr("启用 TCP 监听")
                    }
                    NetworkSettings {
                        id: network
                        shell: page.shell
                        Layout.fillWidth: true
                    }
                    RefreshInterval {
                        shell: page.shell
                        field: "statusRefreshMs"
                        label: qsTr("界面状态刷新间隔")
                        choices: [100, 200, 500, 1000, 2000]
                        fallback: 200
                        milliseconds: true
                    }
                    // Android 使用经过权限、存储卷及路径检查的目录，禁止直接输入任意系统路径。
                    FormField {
                        Layout.fillWidth: true
                        label: page.externalInbox ? qsTr("外部收件目录")
                            : page.shell.androidUi ? qsTr("应用私有收件目录") : qsTr("收件目录")
                        RowLayout {
                            Layout.fillWidth: true
                            SettingInput {
                                id: inboxBox
                                objectName: "localInbox"
                                field: "inbox"
                                saved: page.local.inbox || ""
                                readOnly: page.shell.androidUi
                                Layout.fillWidth: true
                                selectByMouse: true
                            }
                            ActionButton {
                                visible: !page.shell.androidUi
                                symbol: "folder"
                                hint: qsTr("选择收件目录")
                                onClicked: folder.open()
                            }
                        }
                        Label {
                            visible: page.shell.androidUi
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            color: page.theme.muted
                            text: page.storageAllowed ? qsTr("新收件会保存到当前目录，接收失败或取消后重试也使用此目录。已收文件留在原处。")
                                : page.shell.androidDraft?.storageLegacy ? qsTr("使用外部目录需授予存储读写权限。内置目录无需授权。")
                                : qsTr("使用外部目录需允许管理所有文件。内置目录无需授权。")
                        }
                        Flow {
                            visible: page.shell.androidUi
                            Layout.fillWidth: true
                            spacing: 6
                            ActionButton {
                                objectName: "grantStorageAccess"
                                visible: !page.storageAllowed
                                width: Math.min(implicitWidth, parent.width)
                                text: page.shell.androidDraft?.storageLegacy ? qsTr("授权访问存储") : qsTr("授权管理所有文件")
                                onClicked: page.shell.cmd("requestStoragePermission")
                            }
                            ActionButton {
                                objectName: "pickExternalInbox"
                                visible: page.storageAllowed
                                width: Math.min(implicitWidth, parent.width)
                                symbol: "folder"
                                text: qsTr("选择外部目录")
                                onClicked: inboxPicker.choose()
                            }
                            ActionButton {
                                objectName: "resetPrivateInbox"
                                visible: page.externalInbox
                                width: Math.min(implicitWidth, parent.width)
                                text: qsTr("切回内置目录")
                                onClicked: page.saveField("inbox", page.local.defaultInbox)
                            }
                        }
                    }
                    FormField {
                        Layout.fillWidth: true
                        label: page.shell.androidUi ? qsTr("收件与分享暂存配额（MiB）") : qsTr("未完成收件的空间配额（MiB）")
                        SettingInput {
                            id: quotaBox
                            objectName: "localQuota"
                            field: "quotaMiB"
                            saved: String(page.local.quotaMiB ?? 2048)
                            Layout.fillWidth: true
                            validator: IntValidator {
                                bottom: 1
                                top: 2147483647
                            }
                        }
                    }
                    FormField {
                        visible: !page.shell.androidUi
                        Layout.fillWidth: true
                        label: qsTr("关闭主窗口时")
                        FluentComboBox {
                            objectName: "closeActionPreference"
                            Layout.fillWidth: true
                            readonly property var modes: page.shell.trayAvailable ? ["ask", "quit", "tray"] : ["ask", "quit"]
                            model: page.shell.trayAvailable ? [qsTr("总是提示"), qsTr("总是关闭程序"), qsTr("总是最小化到托盘")] : [qsTr("总是提示"), qsTr("总是关闭程序")]
                            currentIndex: Math.max(0, modes.indexOf(page.local.closeAction || "ask"))
                            onActivated: index => {
                                if (!page.saveField("closeAction", modes[index]))
                                    currentIndex = Qt.binding(() => Math.max(0, modes.indexOf(page.local.closeAction || "ask")));
                            }
                        }
                    }
                    LocalSwitch {
                        objectName: "allowIndirectTrust"
                        field: "allowIndirectTrust"
                        text: qsTr("允许非直连设备信任本机")
                    }
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        color: page.theme.muted
                        text: qsTr("收到信任请求时自动回送本机身份卡。关闭后逐次询问。")
                    }
                    LocalSwitch {
                        objectName: "trustAllIndirect"
                        field: "trustAllIndirect"
                        text: qsTr("自动信任所有非直连设备")
                    }
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        color: page.theme.muted
                        text: qsTr("自动信任发来身份卡的设备，也会向允许共享身份卡的已发现和新设备索取身份卡。")
                    }
                    LocalSwitch {
                        id: whitelist
                        field: "whitelistEnabled"
                        text: qsTr("仅允许白名单设备")
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        visible: whitelist.checked
                        Label {
                            text: qsTr("允许接入的已核验身份")
                            color: page.theme.muted
                        }
                        Repeater {
                            model: page.peers.filter(d => d.trusted)
                            delegate: FluentSwitch {
                                required property var modelData
                                text: modelData.name || modelData.id
                                checked: page.listedIds.indexOf(modelData.id) >= 0
                                onClicked: {
                                    const ids = page.shell.toggle(page.listedIds, modelData.id);
                                    if (page.saveField("whitelist", ids)) page.listedIds = ids;
                                    else checked = Qt.binding(() => page.listedIds.indexOf(modelData.id) >= 0);
                                }
                            }
                        }
                    }
                    // 转发许可包含总开关和有方向的授权。每条授权分别记录原始来源 from 与最终目标 to。
                    LocalSwitch {
                        id: relay
                        objectName: "localRelay"
                        field: "relay"
                        text: qsTr("允许本机为已授权的设备转发")
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        visible: relay.checked
                        LocalSwitch {
                            id: forwardAny
                            field: "forwardAny"
                            objectName: "forwardAny"
                            text: qsTr("允许任何转发")
                        }
                        Label {
                            visible: !forwardAny.checked
                            text: qsTr("授权转发方向")
                            font.weight: Font.DemiBold
                        }
                        Repeater {
                            model: forwardAny.checked ? [] : page.forwards
                            delegate: RowLayout {
                                id: grant
                                required property var modelData
                                required property int index
                                Layout.fillWidth: true
                                Label {
                                    Layout.fillWidth: true
                                    elide: Text.ElideRight
                                    textFormat: Text.PlainText
                                    text: page.shell.peerName(grant.modelData.from) + " → " + page.shell.peerName(grant.modelData.to)
                                }
                                ActionButton {
                                    text: qsTr("移除")
                                    subtle: true
                                    onClicked: page.saveForwards(page.forwards.filter((x, i) => i !== grant.index))
                                }
                            }
                        }
                        // 两个下拉框分别选来源和目标。来源与目标必须不同，已经添加的同方向授权也会跳过。
                        RowLayout {
                            visible: !forwardAny.checked
                            Layout.fillWidth: true
                            FluentComboBox {
                                id: grantFrom
                                Layout.fillWidth: true
                                Layout.preferredWidth: 110
                                model: page.peers
                                textRole: "name"
                                valueRole: "id"
                                Accessible.name: qsTr("转发来源")
                            }
                            Label {
                                text: "→"
                            }
                            FluentComboBox {
                                id: grantTo
                                Layout.fillWidth: true
                                Layout.preferredWidth: 110
                                model: page.peers
                                textRole: "name"
                                valueRole: "id"
                                Accessible.name: qsTr("转发目标")
                            }
                            ActionButton {
                                symbol: "plus"
                                hint: qsTr("添加授权方向")
                                enabled: !!grantFrom.currentValue && !!grantTo.currentValue && grantFrom.currentValue !== grantTo.currentValue
                                onClicked: if (!page.forwards.some(g => g.from === grantFrom.currentValue && g.to === grantTo.currentValue))
                                    page.saveForwards(page.forwards.concat([
                                        {
                                            from: grantFrom.currentValue,
                                            to: grantTo.currentValue
                                        }
                                    ]))
                            }
                        }
                    }
                    ActionButton {
                        objectName: "saveLocalSettings"
                        text: qsTr("保存本机设置")
                        primary: true
                        enabled: !!labelBox.text.trim()
                                 && quotaBox.acceptableInput && !!inboxBox.text.trim()
                        onClicked: page.saveInputs()
                    }
                }
                // 本机存储提供三项独立操作，各自通过确认框说明影响范围。清除记录与删除已收文件可以分别执行。
                Card {
                    visible: page.section === "identity"
                    CardTitle {
                        text: qsTr("本机存储")
                    }
                    RefreshInterval {
                        shell: page.shell
                        field: "inboxScanSeconds"
                        label: qsTr("收件文件检查间隔")
                        choices: [0, 1, 5, 10, 30, 60, 300, 900, 3600]
                        fallback: 10
                        actionText: qsTr("立即检查")
                        onActionRequested: if (page.shell.cmd("scanInbox") === true)
                            page.shell.say(qsTr("已请求检查收件文件"))
                    }
                    ActionButton {
                        objectName: "openInbox"
                        enabled: !page.externalInbox || page.storageAllowed
                        text: qsTr("打开存储目录")
                        symbol: "folder"
                        onClicked: page.shell.cmd("openInbox")
                    }
                    Flow {
                        Layout.fillWidth: true
                        spacing: 6
                        ActionButton {
                            text: qsTr("清除聊天记录")
                            danger: true
                            onClicked: storageConfirm.ask("clearHistory", text, qsTr("清除当前范围内已结束任务的聊天记录。未完成任务会保留。"))
                        }
                        ActionButton {
                            objectName: "forceClearMessages"
                            text: qsTr("强制清空所有消息")
                            danger: true
                            onClicked: storageConfirm.ask("forceClearHistory", text,
                                qsTr("立即清空当前网络范围的全部收发记录并终止未完成的传输。已保存的收件文件会保留。此操作无法撤销。"))
                        }
                        ActionButton {
                            text: qsTr("整理旧版收件")
                            onClicked: storageConfirm.ask("flattenInbox", text,
                                qsTr("把旧版收件从各自的子文件夹移到原收件目录。重名文件自动编号，其他文件保留。"))
                        }
                        ActionButton {
                            text: qsTr("删除已收文件")
                            danger: true
                            onClicked: storageConfirm.ask("removeReceived", text, qsTr("永久删除当前范围内已登记的收件文件。删除后，可向发送设备重新索取。"))
                        }
                        ActionButton {
                            text: qsTr("清理粘贴缓存")
                            onClicked: storageConfirm.ask("clearCache", text, qsTr("清理本机已无引用的粘贴图片。草稿和投递任务正在使用的图片会保留。"))
                        }
                    }
                }
                Repeater {
                    model: page.section === "channels" ? page.channelDevices : []
                    delegate: Card {
                        id: deviceCard
                        required property var modelData
                        DeviceChannels {
                            Layout.fillWidth: true
                            shell: page.shell
                            device: deviceCard.modelData
                            onEditRequested: path => editor.editPath(deviceCard.modelData, path)
                            onRemoveAllRequested: page.remove(deviceCard.modelData, {})
                            onRemoveDeviceRequested: page.remove(deviceCard.modelData, null)
                        }
                    }
                }
                ActionButton {
                    objectName: "addDevice"
                    visible: page.section === "channels"
                    Layout.leftMargin: page.shell.narrow ? 10 : 24
                    text: qsTr("添加设备")
                    symbol: "plus"
                    primary: true
                    onClicked: addDevice.open()
                }
                // 网络面板发出 openChannel(id) 后，切换到通道分区查找该直接邻居；选本机则回到身份分区。
                NetworkPanel {
                    visible: page.section === "network"
                    Layout.fillWidth: true
                    shell: page.shell
                    onOpenChannel: function (id) {
                        page.section = "channels";
                        page.editChannel(id);
                    }
                    onOpenLocal: page.section = "identity"
                }
                Item {
                    Layout.preferredHeight: 14
                }
            }
        }
    }
    // 配置卡的内容放进内部 ColumnLayout，卡片按内容高度及两侧留白自动排版。
    component Card: Rectangle {
        default property alias form: content.data
        Layout.fillWidth: true
        Layout.leftMargin: page.shell.narrow ? 10 : 24
        Layout.rightMargin: Layout.leftMargin
        implicitHeight: content.implicitHeight + 32
        radius: 12
        border.color: page.theme.border
        color: page.theme.surface
        ColumnLayout {
            id: content
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 16
            spacing: 10
        }
    }
    component CardTitle: Label {
        font.pixelSize: page.theme.px(18)
        font.weight: Font.DemiBold
        color: page.theme.text
        Layout.fillWidth: true
    }
    // 所有邻居共用同一编辑弹窗，每次打开由 edit() 重新填写，草稿不会从上一条通道带入。
    ChannelEditor {
        id: editor
        objectName: "channelEditor"
        shell: page.shell
        onRemoveRequested: (device, path) => page.remove(device, path)
    }
    AddDeviceDialog {
        id: addDevice
        objectName: "addDeviceDialog"
        shell: page.shell
    }
    // 三个存储操作共用这一确认框，ask() 保存本次的动作名称和说明文字。
    Sheet {
        id: storageConfirm
        objectName: "storageConfirm"
        property string actionName: ""
        property string explanation: ""
        function ask(action, title, detail) {
            actionName = action;
            heading = title;
            explanation = detail;
            open();
        }
        // 清理粘贴缓存额外传入 draftFiles 的副本，后端据此保留仍在撰写区使用的文件。
        function execute() {
            const args = actionName === "clearCache" ? {
                keep: Array.from(page.draftFiles)
            } : {};
            if (page.shell.cmd(actionName, args) !== false)
                close();
        }
        contentItem: ColumnLayout {
            spacing: 12
            Label {
                Layout.fillWidth: true
                text: storageConfirm.explanation
                wrapMode: Text.Wrap
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                ActionButton {
                    text: qsTr("取消")
                    onClicked: storageConfirm.close()
                }
                ActionButton {
                    text: storageConfirm.heading
                    danger: storageConfirm.actionName !== "flattenInbox"
                    onClicked: storageConfirm.execute()
                }
            }
        }
    }
    // 单条通道、所有直接通道、整台设备共用确认弹窗。null 表示撤销设备配对。
    Sheet {
        id: confirmDelete
        objectName: "confirmChannelDeletion"
        property var device: ({})
        property var path: ({})
        heading: !path ? qsTr("删除设备") : path.channelId ? qsTr("删除通道") : qsTr("删除所有直接通道")
        contentItem: ColumnLayout {
            spacing: 14
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
                text: !confirmDelete.path
                    ? qsTr("删除「%1」并撤销本机配对及全部通道？未完成的收发将停止，历史消息和已接收的文件会保留。其他设备仍能探测到它时，设备网络会继续显示它。").arg(confirmDelete.device.name || confirmDelete.device.id)
                    : confirmDelete.path.channelId
                    ? qsTr("删除与「%1」的通道「%2」？已有收件和投递记录会保留。").arg(confirmDelete.device.name || confirmDelete.device.id).arg(confirmDelete.path.name || confirmDelete.path.remoteHost || qsTr("直连通道"))
                    : qsTr("删除与「%1」的所有直接通道？已有收件和投递记录会保留。").arg(confirmDelete.device.name || confirmDelete.device.id)
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                ActionButton {
                    text: qsTr("取消")
                    onClicked: confirmDelete.close()
                }
                ActionButton {
                    objectName: "confirmDeviceOrChannelDeletion"
                    text: !confirmDelete.path ? qsTr("删除设备") : qsTr("删除通道")
                    danger: true
                    onClicked: {
                        const ok = !confirmDelete.path ? page.shell.cmd("removeDevice", {id: confirmDelete.device.id})
                            : confirmDelete.path.channelId
                            ? page.shell.cmd("removeChannelPath", {id: confirmDelete.device.id, channelId: confirmDelete.path.channelId})
                            : page.shell.cmd("removeChannel", {id: confirmDelete.device.id});
                        if (ok !== false) {
                            if (!confirmDelete.path && page.shell.recipients.includes(confirmDelete.device.id)) {
                                // Android 也要更新持久草稿，避免进度刷新时恢复已删除的收件人。
                                const kept = page.shell.recipients.filter(id => id !== confirmDelete.device.id);
                                page.shell.choose(kept, kept.length ? page.shell.groupId : "");
                            }
                            confirmDelete.close();
                        }
                    }
                }
            }
        }
    }
}
