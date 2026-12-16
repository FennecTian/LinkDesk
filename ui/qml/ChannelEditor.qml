// ChannelEditor.qml · 编辑一条直接通道，或编辑以后新建通道时复制的默认规则。
// 已有通道和默认规则逐字段提交。新通道需在端点完整后创建。
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

Sheet {
    id: dlg
    required property var shell
    // 表单草稿按打开时的已保存值填充。测速与连接状态从最新快照取，后台刷新不会覆盖编辑中的文字。
    property var channel: ({})
    property var path: ({})
    property var initialPolicy: ({})
    property var outgoingDraft: ({})
    property bool defaults: false
    readonly property bool creating: !defaults && !path.channelId
    readonly property bool incomingOnly: !defaults && incoming.checked
    readonly property bool savedIncoming: !defaults && !creating && shell.incomingPath(path)
    readonly property bool remoteReady: !!remoteHost.text.trim() && remotePort.acceptableInput && Number(remotePort.text) > 0
    readonly property var livePeer: (shell.snapshot.channels || []).find(d => d.id === channel.id) || channel
    readonly property var livePath: (livePeer.paths || []).find(p => p.channelId === path.channelId) || path
    readonly property bool endpointChanged: localHost.text.trim() !== (path.localHost || "")
        || incomingOnly !== savedIncoming
        || (!incomingOnly && (Number(localPort.text) !== Number(path.localPort || 0)
            || remoteHost.text.trim() !== (path.remoteHost || "")
            || Number(remotePort.text) !== Number(path.remotePort || 0)))
    signal removeRequested(var device, var path)
    // 每一行同时保存一个固定的内容类型键和一个可翻译的名称。协议与数据库使用 key。
    readonly property var types: [
        {
            key: "text",
            name: qsTr("文本")
        },
        {
            key: "image",
            name: qsTr("图片")
        },
        {
            key: "audio",
            name: qsTr("音频")
        },
        {
            key: "video",
            name: qsTr("视频")
        },
        {
            key: "file",
            name: qsTr("其他文件")
        }
    ]
    heading: defaults ? qsTr("新通道默认规则") : creating ? qsTr("添加通道") : qsTr("通道设置")
    function edit(item, editingDefaults) {
        if (editingDefaults)
            showForm({}, {}, item.policy || {}, true);
        else {
            const entries = item.paths || [];
            editPath(item, entries.find(p => p.selected) || entries[0] || {});
        }
    }
    function editPath(device, entry) {
        showForm(device, entry, entry.policy || shell.local.channelDefaults || {}, false);
    }
    function showDirection() {
        remoteHost.text = incomingOnly ? "" : (outgoingDraft.remoteHost || "");
        remotePort.text = incomingOnly ? "" : String(outgoingDraft.remotePort ?? 48320);
        dial.checked = !incomingOnly && outgoingDraft.dial !== false;
        acceptDial.checked = incomingOnly || outgoingDraft.acceptDial !== false;
    }
    function directionArgs(policy) {
        return {incomingOnly: incomingOnly, remoteHost: incomingOnly ? "" : remoteHost.text.trim(),
            remotePort: incomingOnly ? 0 : Number(remotePort.text), useSystemProxy: systemProxy.checked,
            policy: policy || {dial: dial.checked, acceptDial: acceptDial.checked}};
    }
    function toggleDirection() {
        if (incomingOnly) {
            // 仅在本次编辑中保留尚未提交的文字，重新打开通道时取后端保存的原端点。
            outgoingDraft = {remoteHost: remoteHost.text, remotePort: remotePort.text,
                dial: dial.checked, acceptDial: acceptDial.checked,
                saved: remoteHost.text.trim() === path.remoteHost && Number(remotePort.text) === path.remotePort};
        }
        showDirection();
        if (creating || incomingOnly === savedIncoming)
            return;
        // 没有原地址或恢复了未保存的输入时，等回车或显式保存再连同拨号规则一起提交。
        if (!incomingOnly && (!outgoingDraft.saved || !remoteReady))
            return;
        if (!savePathChanges(directionArgs())) {
            incoming.checked = savedIncoming;
            showDirection();
        }
    }
    function savePathChanges(changes) {
        if (shell.cmd("saveChannelPath", Object.assign({id: channel.id, channelId: path.channelId}, changes)) === false)
            return false;
        if (changes.policy)
            initialPolicy = Object.assign({}, initialPolicy, changes.policy);
        path = Object.assign({}, path, changes, {policy: initialPolicy});
        return true;
    }
    function commitPath(key, value) {
        const remote = key === "remotePort" || key === "remoteHost";
        if (incomingOnly && (remote || key === "localPort"))
            return;
        if (creating) {
            if (remote && remoteReady)
                save();
            return;
        }
        // 从仅连入切回时需要完整端点。普通通道回车只校验本次提交的字段。
        if ((remote && savedIncoming && !remoteReady) || (key === "remoteHost" && !value)
                || (key === "remotePort" && (!remotePort.acceptableInput || !value))) {
            shell.say(qsTr("请填写对方 IP 和 1–65535 之间的端口，本机端口可用 0 自动分配"));
            return;
        }
        if (remote && savedIncoming) {
            savePathChanges(directionArgs());
            return;
        }
        const changes = {};
        changes[key] = value;
        savePathChanges(changes);
    }
    function commitPolicy(key, value, kind) {
        if (creating || (savedIncoming && (key === "dial" || key === "acceptDial"))) return true;
        const change = {};
        if (kind) {
            const limits = Object.assign({}, initialPolicy[key] || {});
            limits[kind] = value;
            change[key] = limits;
        } else
            change[key] = value;
        const args = defaults ? {} : {id: channel.id, channelId: path.channelId};
        args.policy = change;
        if (shell.cmd(defaults ? "saveChannelDefaults" : "saveChannelPath", args) === false) return false;
        initialPolicy = Object.assign({}, initialPolicy, change);
        return true;
    }
    function showForm(device, entry, p, editingDefaults) {
        defaults = editingDefaults;
        channel = device;
        path = entry;
        pathName.text = entry.name || "";
        localHost.text = entry.localHost || "";
        localPort.text = String(entry.localPort || 0);
        systemProxy.checked = !!entry.useSystemProxy;
        incoming.checked = savedIncoming;
        outgoingDraft = savedIncoming ? Object.assign({saved: true}, entry.savedEndpoint || {})
            : {remoteHost: entry.remoteHost, remotePort: entry.remotePort || 48320,
               dial: p.dial, acceptDial: p.acceptDial};
        showDirection();
        if (scroll.contentItem)
            scroll.contentItem.contentY = 0;
        initialPolicy = p;
        // 下拉列表的三个索引对应保持连接、定期拨入检查和按需建连，写回时使用相同的映射。
        strategy.currentIndex = Math.max(0, ["keep", "poll", "demand"].indexOf(p.strategy || "keep"));
        // 内容流向和拨号方向独立。仅连入的通道也可以向对方发送文件。
        paused.checked = !!p.paused;
        sendAllowed.checked = p.allowSend !== false;
        recvAllowed.checked = p.allowReceive !== false;
        // 间隔用秒、速率用 KiB/s、单项上限用 MiB。表单是文本框，读取数值后先转换成显示文字。
        interval.text = String(p.pollSeconds || 300);
        outRate.text = String(p.sendRateKiB || 0);
        inRate.text = String(p.receiveRateKiB || 0);
        outLimit.text = String(p.sendLimitMiB || 0);
        inLimit.text = String(p.receiveLimitMiB || 0);
        // 用内容类型键取出两个方向的上限。每一行分别保留发送和接收的输入值。
        for (let i = 0; i < types.length; ++i) {
            const row = limits.itemAt(i);
            row.txValue = String((p.sendLimitByKindMiB || {})[types[i].key] || 0);
            row.rxValue = String((p.receiveLimitByKindMiB || {})[types[i].key] || 0);
        }
        open();
    }
    // 保存前先验证公共字段，再检查每种内容的两栏数值。任何一栏无效都保留当前弹窗。
    function save() {
        const perOut = {}, perIn = {};
        let boxes = [interval, outRate, inRate, outLimit, inLimit];
        if (boxes.some(box => !box.acceptableInput)) {
            shell.say(qsTr("请填写有效整数，轮询间隔至少为 1 秒"));
            return;
        }
        // 按类型组装两张表。对端收取 512 MiB 视频的限制和收取其他类型文件的限制可以不同。
        for (let i = 0; i < types.length; ++i) {
            const row = limits.itemAt(i);
            if (!row.valid) {
                shell.say(qsTr("各类型的大小上限需填写非负整数"));
                return;
            }
            perOut[types[i].key] = Number(row.txValue);
            perIn[types[i].key] = Number(row.rxValue);
        }
        // 从原规则复制一份，再用表单值覆盖对应属性。这里把输入框中的字符串转回数值。
        const p = Object.assign({}, initialPolicy, {
            strategy: ["keep", "poll", "demand"][strategy.currentIndex],
            dial: dial.checked,
            acceptDial: acceptDial.checked,
            paused: paused.checked,
            pollSeconds: Number(interval.text),
            allowSend: sendAllowed.checked,
            allowReceive: recvAllowed.checked,
            sendRateKiB: Number(outRate.text),
            receiveRateKiB: Number(inRate.text),
            sendLimitMiB: Number(outLimit.text),
            receiveLimitMiB: Number(inLimit.text),
            sendLimitByKindMiB: perOut,
            receiveLimitByKindMiB: perIn
        });
        // 暂停状态和自动接收授权随具体邻居保存；新建通道复制的默认规则中排除这两项。
        delete p.autoAccept;
        if (defaults) {
            delete p.paused;
            if (shell.cmd("saveChannelDefaults", {
                policy: p
            }) !== false)
                close();
        } else {
            if (!incomingOnly && (!localPort.acceptableInput || !remoteReady)) {
                shell.say(qsTr("请填写对方 IP 和 1–65535 之间的端口，本机端口可用 0 自动分配"));
                return;
            }
            const args = Object.assign(directionArgs(p), {id: channel.id, name: pathName.text.trim(),
                localHost: localHost.text.trim(), localPort: incomingOnly ? (path.localPort || 0) : Number(localPort.text)});
            if (!creating)
                args.channelId = path.channelId;
            if (shell.cmd(creating ? "addChannelPath" : "saveChannelPath", args) !== false)
                close();
        }
    }
    // 弹窗从上到下依次显示编辑对象、可滚动表单和固定操作区。
    contentItem: ColumnLayout {
        spacing: 10
        Label {
            Layout.fillWidth: true
            elide: Text.ElideRight
            textFormat: Text.PlainText
            text: dlg.defaults ? qsTr("新建通道时复制这些规则。") : dlg.channel.name || dlg.shell.peerName(dlg.channel.id)
            font.weight: Font.DemiBold
            color: dlg.shell.theme.muted
        }
        // 将较长的权限及限额表放在滚动区内，使下方取消和保存按钮始终可见。
        ScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(490, Math.max(240, dlg.shell.height - 240))
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                width: scroll.availableWidth
                spacing: 8
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: !dlg.defaults
                    spacing: 8
                    FormField {
                        Layout.fillWidth: true
                        label: qsTr("通道名称")
                        FluentTextField {
                            id: pathName
                            onAccepted: dlg.commitPath("name", text.trim())
                            objectName: "channelPathName"
                            maximumLength: 96
                            Accessible.name: qsTr("通道名称")
                            Layout.fillWidth: true
                            placeholderText: qsTr("例如 办公室局域网")
                        }
                    }
                    FluentSwitch {
                        id: incoming
                        objectName: "channelIncomingOnly"
                        Layout.fillWidth: true
                        text: qsTranslate("DeviceChannels", "仅接受对方连入")
                        onToggled: dlg.toggleDirection()
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: dlg.incomingOnly || dlg.savedIncoming
                        wrapMode: Text.Wrap
                        color: dlg.shell.theme.muted
                        text: dlg.incomingOnly ? qsTr("本机 IP 仍用于选择网卡。对方通过本机设置中的监听端口连入。")
                            : qsTr("请填写对方 IP 和端口，按回车或保存后应用拨号设置。")
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        FormField {
                            Layout.fillWidth: true
                            label: qsTr("本机 IP")
                            FluentTextField {
                                id: localHost
                                onAccepted: dlg.commitPath("localHost", text.trim())
                                objectName: "channelLocalHost"
                                Accessible.name: qsTr("本机 IP")
                                Layout.fillWidth: true
                                placeholderText: qsTr("留空自动选择网卡")
                            }
                        }
                        FormField {
                            Layout.preferredWidth: 90
                            label: qsTr("本机端口")
                            FluentTextField {
                                id: localPort
                                enabled: !dlg.incomingOnly
                                onAccepted: dlg.commitPath("localPort", Number(text))
                                objectName: "channelLocalPort"
                                Accessible.name: qsTr("本机端口")
                                Layout.fillWidth: true
                                validator: IntValidator { bottom: 0; top: 65535 }
                            }
                        }
                    }
                    RowLayout {
                        enabled: !dlg.incomingOnly
                        Layout.fillWidth: true
                        FormField {
                            Layout.fillWidth: true
                            label: qsTr("对方 IP")
                            FluentTextField {
                                id: remoteHost
                                onAccepted: dlg.commitPath("remoteHost", text.trim())
                                objectName: "channelRemoteHost"
                                Accessible.name: qsTr("对方 IP")
                                Layout.fillWidth: true
                                placeholderText: dlg.incomingOnly ? "" : "192.168.1.101"
                            }
                        }
                        FormField {
                            Layout.preferredWidth: 90
                            label: qsTr("对方端口")
                            FluentTextField {
                                id: remotePort
                                onAccepted: dlg.commitPath("remotePort", Number(text))
                                objectName: "channelRemotePort"
                                Accessible.name: qsTr("对方端口")
                                Layout.fillWidth: true
                                validator: IntValidator { bottom: 1; top: 65535 }
                            }
                        }
                    }
                    FluentSwitch {
                        id: systemProxy
                        objectName: "channelUseSystemProxy"
                        Layout.fillWidth: true
                        enabled: !dlg.incomingOnly
                        text: qsTr("使用系统代理")
                        onToggled: {
                            // 新建或首次补填对方地址时，等端点完整后再一起保存。
                            if (!dlg.creating && !dlg.savedIncoming && !dlg.savePathChanges({useSystemProxy: checked}))
                                checked = !!dlg.path.useSystemProxy;
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: systemProxy.enabled && systemProxy.checked
                        wrapMode: Text.Wrap
                        color: dlg.shell.theme.muted
                        text: qsTr("仅本通道主动拨号时使用系统代理。系统可按绕过规则选择直连。")
                            + (localHost.text.trim() || Number(localPort.text)
                                ? "\n" + qsTr("如需通过代理连接，请将本机 IP 留空，本机端口设为 0。") : "")
                    }
                    ActionButton {
                        objectName: "testSingleChannel"
                        visible: !dlg.creating
                        enabled: !dlg.endpointChanged && dlg.incomingOnly === dlg.shell.incomingPath(dlg.livePath)
                            && dlg.shell.canMeasurePath(dlg.livePath) && !dlg.livePeer.blocked && dlg.livePath.speedStatus !== "running"
                        text: dlg.livePath.speedStatus === "running" ? qsTr("测速中…") : qsTr("测试此通道")
                        hint: dlg.endpointChanged ? qsTr("请先保存修改后的端点") : speedLabel.waitingReason
                        onClicked: dlg.shell.cmd("testChannelSpeed", {id: dlg.channel.id, channelId: dlg.path.channelId})
                    }
                    ChannelSpeedLabel {
                        id: speedLabel
                        objectName: "channelSpeedStatus"
                        visible: !dlg.creating && dlg.incomingOnly === dlg.savedIncoming
                        Layout.fillWidth: true
                        path: dlg.livePath
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        color: dlg.shell.theme.muted
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: !dlg.creating && dlg.incomingOnly === dlg.savedIncoming && !!text && text !== speedLabel.waitingReason
                        text: dlg.livePath.speedStatus === "failed" ? (dlg.livePath.speedError || "") : ""
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        color: dlg.shell.theme.warning
                    }
                    PolicySummary {
                        visible: !dlg.creating
                        Layout.fillWidth: true
                        channel: ({policy: dlg.livePath.policy, remotePolicy: dlg.livePath.selected ? dlg.livePeer.remotePolicy : {},
                                   effective: dlg.livePath.selected ? dlg.livePeer.effective : {}})
                    }
                }
                // 前两个开关分别控制本机拨出、允许邻居拨入；暂停则针对当前这条通道。
                FluentSwitch {
                    id: dial
                    objectName: "channelDial"
                    Layout.fillWidth: true
                    enabled: !dlg.incomingOnly
                    onToggled: if (!dlg.commitPolicy("dial", checked)) checked = !checked
                    text: qsTr("允许本机主动拨号")
                }
                FluentSwitch {
                    id: acceptDial
                    objectName: "channelAcceptDial"
                    Layout.fillWidth: true
                    enabled: !dlg.incomingOnly
                    onToggled: if (!dlg.commitPolicy("acceptDial", checked)) checked = !checked
                    text: qsTr("允许邻居主动拨号")
                }
                FluentSwitch {
                    id: paused
                    onClicked: if (!dlg.commitPolicy("paused", checked)) checked = !checked
                    visible: !dlg.defaults
                    text: qsTr("暂停此通道")
                }
                // 策略下拉框决定下一栏轮询间隔是否可见；其余策略保留该值，便于以后切回。
                FormField {
                    Layout.fillWidth: true
                    label: qsTr("日常建连策略")
                    FluentComboBox {
                        id: strategy
                        readonly property var modes: ["keep", "poll", "demand"]
                        onActivated: index => {
                            if (!dlg.commitPolicy("strategy", modes[index]))
                                currentIndex = Math.max(0, modes.indexOf(dlg.initialPolicy.strategy || "keep"));
                        }
                        Layout.fillWidth: true
                        model: [qsTr("保持连接"), qsTr("定期检查"), qsTr("按需建连")]
                    }
                }
                FormField {
                    visible: strategy.currentIndex === 1
                    label: qsTr("轮询间隔（秒）")
                    FluentTextField {
                        id: interval
                        onAccepted: dlg.commitPolicy("pollSeconds", Number(text))
                        validator: IntValidator {
                            bottom: 1
                            top: 86400
                        }
                    }
                }
                // 拨号方向受限或使用短连接时，提示对端在空闲期可能探测不到本机。
                Label {
                    Layout.fillWidth: true
                    visible: !dial.checked || !acceptDial.checked || strategy.currentIndex !== 0
                    color: dlg.shell.theme.warning
                    wrapMode: Text.Wrap
                    text: qsTr("若仅一端能主动拨号，该配置可能导致其他设备在进行网络嗅探时，将本设备标记为离线。")
                }
                // 业务方向可独立勾选；接收端返回校验结果和回执由传输层处理。
                Flow {
                    Layout.fillWidth: true
                    spacing: 6
                    FluentSwitch {
                        id: sendAllowed
                        onClicked: if (!dlg.commitPolicy("allowSend", checked)) checked = !checked
                        text: qsTr("允许本机发送")
                    }
                    FluentSwitch {
                        id: recvAllowed
                        onClicked: if (!dlg.commitPolicy("allowReceive", checked)) checked = !checked
                        text: qsTr("允许本机接收")
                    }
                }
                Label {
                    text: qsTr("方向限额")
                    font.weight: Font.DemiBold
                }
                Label {
                    text: qsTr("填写 0 表示该项不限。")
                    color: dlg.shell.theme.muted
                    font.pixelSize: dlg.shell.theme.px(12)
                }
                // 通用限额按“本机发送”和“本机接收”排成两列，两端保存的规则随后还要合并。
                GridLayout {
                    Layout.fillWidth: true
                    columns: 3
                    rowSpacing: 4
                    columnSpacing: 8
                    Item {
                        Layout.preferredWidth: 102
                    }
                    Label {
                        text: qsTr("发送")
                        color: dlg.shell.theme.muted
                    }
                    Label {
                        text: qsTr("接收")
                        color: dlg.shell.theme.muted
                    }
                    Label {
                        text: qsTr("速率（KiB/s）")
                    }
                    QtyBox {
                        id: outRate
                        objectName: "channelSendRate"
                        onAccepted: dlg.commitPolicy("sendRateKiB", Number(text))
                        Accessible.name: qsTr("发送速率")
                    }
                    QtyBox {
                        id: inRate
                        objectName: "channelReceiveRate"
                        onAccepted: dlg.commitPolicy("receiveRateKiB", Number(text))
                        Accessible.name: qsTr("接收速率")
                    }
                    Label {
                        text: qsTr("单项上限（MiB）")
                    }
                    QtyBox {
                        id: outLimit
                        onAccepted: dlg.commitPolicy("sendLimitMiB", Number(text))
                        Accessible.name: qsTr("发送单项上限")
                    }
                    QtyBox {
                        id: inLimit
                        onAccepted: dlg.commitPolicy("receiveLimitMiB", Number(text))
                        Accessible.name: qsTr("接收单项上限")
                    }
                }
                Label {
                    text: qsTr("按类型设置单项上限（MiB）")
                    font.weight: Font.DemiBold
                    Layout.topMargin: 8
                }
                // 按类型限额复用相同的两列。调用 limits.itemAt(i) 可以读取某一类的 txValue、rxValue 和校验状态。
                Repeater {
                    id: limits
                    model: dlg.types
                    delegate: RowLayout {
                        id: row
                        required property var modelData
                        property alias txValue: tx.text
                        property alias rxValue: rx.text
                        readonly property bool valid: tx.acceptableInput && rx.acceptableInput
                        Layout.fillWidth: true
                        spacing: 8
                        Label {
                            text: row.modelData.name
                            Layout.preferredWidth: 102
                        }
                        QtyBox {
                            id: tx
                            objectName: "sendLimit-" + row.modelData.key
                            onAccepted: dlg.commitPolicy("sendLimitByKindMiB", Number(text), row.modelData.key)
                            Accessible.name: row.modelData.name + qsTr("发送上限")
                        }
                        QtyBox {
                            id: rx
                            onAccepted: dlg.commitPolicy("receiveLimitByKindMiB", Number(text), row.modelData.key)
                            Accessible.name: row.modelData.name + qsTr("接收上限")
                        }
                    }
                }
            }
        }
        RowLayout {
            Layout.alignment: Qt.AlignRight
            ActionButton {
                visible: !dlg.defaults && !dlg.creating
                text: qsTr("删除通道")
                subtle: true
                danger: true
                onClicked: {
                    dlg.close();
                    dlg.removeRequested(dlg.channel, dlg.path);
                }
            }
            ActionButton {
                text: dlg.creating ? qsTr("取消") : qsTr("关闭")
                onClicked: dlg.close()
            }
            ActionButton {
                objectName: "saveChannelSettings"
                text: dlg.defaults ? qsTr("保存默认规则") : dlg.creating ? qsTr("添加通道") : qsTr("保存通道设置")
                primary: true
                onClicked: dlg.save()
            }
        }
    }
    // 所有速率和大小共用非负整数输入框，零表示该项没有上限。轮询间隔则单独要求大于零。
    component QtyBox: FluentTextField {
        Layout.preferredWidth: 95
        Layout.fillWidth: true
        selectByMouse: true
        validator: IntValidator {
            bottom: 0
            top: 2147483647
        }
    }
}
