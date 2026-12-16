import QtQuick
import QtTest
import "../../ui/qml" as Desktop

TestCase {
    id: tests
    name: "Desktop"
    when: windowShown
    property var window
    QtObject {
        id: mock
        property var state
        property string lastCommand
        property var lastArgs
        property string rejected: ""
        readonly property string licenseText: "MIT License\n\n" + "Selectable license text. ".repeat(80) + "\nEnd of test text."
        signal notice(string text)
        function command(action, args) {
            lastCommand = action;
            lastArgs = args;
            if (action === rejected) return false;
            if (["addChannelPath", "saveChannelPath", "saveChannelDefaults", "saveRoute", "saveGroup", "copy"].includes(action))
                return true;
            if (action === "desktopSettings")
                return { closeAction: state.local.closeAction || "ask", inbox: state.local.inbox };
            if (action === "saveLocal") {
                state = Object.assign({}, state, {local: Object.assign({}, state.local, args)});
                return true;
            }
            if (action === "setDeviceIcon") {
                const update = row => row.id === args.id ? Object.assign({}, row, {customIcon: args.source}) : row;
                state = Object.assign({}, state, {devices: state.devices.map(update), channels: state.channels.map(update)});
                return true;
            }
            if (action === "answerPair") {
                state = Object.assign({}, state, {pairRequests: state.pairRequests.filter(r => r.id !== args.id)});
                return true;
            }
            return action === "sendDraft";
        }
    }
    Component {
        id: main
        Desktop.Main {
            backend: mock
        }
    }
    function init() {
        mock.rejected = "";
        mock.state = {
            local: {
                id: "A",
                name: "书房电脑",
                listen: true,
                inbox: "D:/收件",
                port: 48320,
                host: "127.0.0.1",
                identityCard: "card"
            },
            devices: [
                {
                    id: "B",
                    name: "工作站",
                    online: true,
                    direct: true
                },
                {
                    id: "C",
                    name: "笔记本",
                    online: true
                }
            ],
            channels: [
                {
                    id: "B",
                    name: "工作站",
                    paths: [
                        {channelId: "lan", name: "有线", remoteHost: "127.0.0.1", remotePort: 48321, selected: true, online: true},
                        {channelId: "wifi", name: "无线", remoteHost: "127.0.0.2", remotePort: 48322, selected: false}
                    ]
                }
            ],
            edges: [
                {
                    from: "A",
                    to: "B",
                    both: true,
                    style: "keep"
                }
            ],
            messages: [
                {
                    id: "b",
                    sender: "B",
                    outgoing: false,
                    text: "来自工作站",
                    items: []
                },
                {
                    id: "c",
                    sender: "C",
                    outgoing: false,
                    text: "来自笔记本"
                },
                {
                    id: "g",
                    sender: "A",
                    outgoing: true,
                    text: "群发",
                    recipientIds: ["B", "C"],
                    deliveries: [
                        {
                            peer: "B",
                            state: "已送达"
                        },
                        {
                            peer: "C",
                            state: "等待连接"
                        }
                    ]
                }
            ],
            groups: [
                {
                    id: "g",
                    name: "办公室",
                    members: ["B", "C"]
                }
            ]
        };
        window = main.createObject(null);
        verify(window !== null);
        wait(35);
    }
    function cleanup() {
        window.destroy();
        wait(20);
    }
    function test_linuxFileNames() {
        if (Qt.platform.os !== "linux")
            skip("Linux 文件名可以包含反斜杠");
        const chat = findChild(window.contentItem, "chatPage");
        verify(chat !== null);
        const path = "/tmp/a\\b #1%20.txt";
        compare(window.localUrl(path), "file:///tmp/a%5Cb%20%231%2520.txt");
        compare(chat.filename(path), "a\\b #1%20.txt");
        compare(chat.filename(window.localUrl(path)), "a\\b #1%20.txt");
    }
    function test_filterAndSend() {
        const timeline = findChild(window.contentItem, "timeline");
        compare(timeline.count, 3);
        window.choose(["B"], "");
        window.filterIds = ["C"];
        tryCompare(timeline, "count", 2);
        const draft = findChild(window.contentItem, "draft");
        draft.text = "单发给工作站";
        const send = findChild(window.contentItem, "sendButton");
        send.clicked();
        compare(mock.lastCommand, "sendDraft");
        compare(mock.lastArgs.recipients, ["B"]);
        compare(draft.text, "");
        window.filterIds = ["B", "C"];
        tryCompare(timeline, "count", 3);
    }
    function test_progressSnapshotsKeepDelegates() {
        const timeline = findChild(window.contentItem, "timeline");
        const chat = findChild(window.contentItem, "chatPage");
        const path = Qt.resolvedUrl("../../ui/assets/LinkDesk.svg").toString();
        const size = 1024 * 1024 * 1024;
        const active = { id: "g", sender: "A", outgoing: true, text: "传输中",
                         items: [{id: "image", kind: "image", path: path, thumbnail: path, name: "封面", size: 300},
                                 {id: "file", kind: "file", path: path, name: "1GiB.bin", size: size}],
                         deliveries: [{peer: "B", state: "传输中", code: "sending", totalBytes: size}] };
        const state = Object.assign({}, mock.state, {messages: [mock.state.messages[0], active]});
        function publish(tick) {
            // 每次和引擎一样发布一份独立快照；只有在传附件的回执字节数发生变化。
            const next = JSON.parse(JSON.stringify(state));
            const delivery = next.messages[1].deliveries[0];
            delivery.progress = tick / 16;
            delivery.confirmedBytes = size * delivery.progress;
            mock.state = next;
        }
        publish(1);
        chat.showReceipt("g", "A");
        tryVerify(() => timeline.itemAtIndex(1) !== null);
        const currentTile = () => timeline.itemAtIndex(1);
        const receipt = findChild(chat, "receiptDialog");
        const progress = () => findChild(receipt.contentItem, "deliveryProgress-B");
        const preview = () => findChild(currentTile(), "attachmentPreview");
        const peer = () => findChild(window.contentItem, "recipient-B");
        tryVerify(() => progress() !== null && preview() !== null && peer() !== null);
        tryCompare(preview(), "status", Image.Ready);
        currentTile().expanded = true;
        const objects = [() => timeline.itemAtIndex(0), currentTile, preview, progress, peer];
        const replacements = objects.map(() => 0);
        let previous = objects.map(get => get());
        for (let tick = 2; tick <= 9; ++tick) {
            publish(tick);
            tryVerify(() => progress() !== null && progress().value === tick / 16);
            verify(waitForPolish(window));
            const current = objects.map(get => get());
            for (let i = 0; i < current.length; ++i)
                if (current[i] !== previous[i]) ++replacements[i];
            previous = current;
        }
        compare(replacements, [0, 0, 0, 0, 0], "历史气泡、传输气泡、缩略图、进度条、侧栏行的替换次数");
        verify(currentTile().expanded);
        compare(preview().status, Image.Ready);
        state.messages[1].deliveries[0].code = "delivered";
        state.messages[1].deliveries[0].state = "已送达";
        publish(16);
        tryCompare(progress(), "value", 1);
        verify(!progress().visible);
        compare(findChild(currentTile(), "deliveryStatus").text, "已送达");
    }
    function test_receivingPreservesReadingPosition() {
        const timeline = findChild(window.contentItem, "timeline");
        const messages = [];
        for (let i = 0; i < 60; ++i)
            messages.push({id: String(Math.floor(i / 2)), sender: i % 2 === 0 ? "B" : "C", outgoing: false, text: "记录 " + i});
        const target = 18;
        messages[target].items = [{id: "incoming", kind: "file", name: "1GiB.bin", size: 1073741824,
                                   ready: false, state: "receiving", confirmedBytes: 0}];
        mock.state = Object.assign({}, mock.state, {messages: messages});
        tryCompare(timeline, "count", 60);
        timeline.pinToEnd = false;
        timeline.positionViewAtIndex(target, ListView.Beginning);
        verify(waitForPolish(window));
        const tile = timeline.itemAtIndex(target);
        verify(tile !== null);
        compare(tile.record.sender, "B");
        const attachment = findChild(tile, "attachmentCopy");
        verify(attachment !== null);
        tile.forceActiveFocus();
        const scroll = timeline.contentY;
        const next = JSON.parse(JSON.stringify(mock.state));
        next.messages[target].items[0].confirmedBytes = 268435456;
        next.messages.push({id: "new", sender: "C", outgoing: false, text: "新消息"});
        mock.state = next;
        tryCompare(timeline, "count", 61);
        verify(waitForPolish(window));
        compare(timeline.itemAtIndex(target), tile);
        compare(tile.record.items[0].confirmedBytes, 268435456);
        compare(findChild(tile, "attachmentCopy"), attachment);
        verify(tile.activeFocus);
        compare(timeline.contentY, scroll);

        // 同一编号可以来自不同发送方，删除其中一条后另一条必须仍指向自己的附件。
        window.filterIds = ["B"];
        tryCompare(timeline, "count", 30);
        timeline.positionViewAtIndex(target / 2, ListView.Beginning);
        tryVerify(() => timeline.itemAtIndex(target / 2) !== null);
        compare(timeline.itemAtIndex(target / 2).record.items[0].id, "incoming");
        window.filterIds = [];
        const afterDelete = Object.assign({}, mock.state, {messages: next.messages.filter((m, i) => i !== target + 1)});
        mock.state = afterDelete;
        tryCompare(timeline, "count", 60);
        timeline.positionViewAtIndex(target, ListView.Beginning);
        tryVerify(() => timeline.itemAtIndex(target) !== null);
        compare(timeline.itemAtIndex(target).record.sender, "B");
    }
    function test_longTextUsesUtf8Bytes() {
        window.choose(["B"], "");
        const chat = findChild(window.contentItem, "chatPage");
        const draft = findChild(window.contentItem, "draft");
        const dialog = findChild(chat, "longTextDialog");
        draft.text = "😀".repeat(16384);
        chat.send();
        compare(mock.lastArgs.textAsFile, false);
        draft.text = "😀".repeat(16384) + "中";
        chat.send();
        tryCompare(dialog, "opened", true);
        verify(draft.text.length > 0);
        dialog.close();
        chat.submit(true);
        compare(mock.lastArgs.textAsFile, true);
        compare(draft.text, "");
    }
    function test_settingsAndDraft() {
        const draft = findChild(window.contentItem, "draft");
        draft.text = "保留草稿";
        window.beginSettings("channels");
        wait(30);
        window.beginSettings("network");
        wait(30);
        window.width = 640;
        wait(30);
        window.page = "chat";
        compare(draft.text, "保留草稿");
        verify(window.narrow);
    }
    function test_empty() {
        mock.state = {
            local: mock.state.local,
            devices: [],
            messages: []
        };
        wait(30);
        compare(window.peers.length, 0);
        const guide = findChild(window.contentItem, "firstDeviceGuide");
        verify(guide.visible);
        tryCompare(guide, "status", Image.Ready);
        verify(guide.source.toString().endsWith("/setup-arrow.svg"));
        const hint = findChild(window.contentItem, "emptyHint");
        const offset = guide.mapToItem(hint, guide.width / 2, 0);
        verify(offset.y >= hint.height && offset.y - hint.height <= 24);
        verify(Math.abs(offset.x - hint.width / 2) <= 2);
        verify(guide.width >= 60 && guide.width <= 100);
        const entry = findChild(window.contentItem, "settingsEntry");
        verify(entry.visible);
        entry.clicked();
        compare(window.page, "settings");
        verify(!guide.visible);
    }
    function test_accentSurfaces() {
        const canvas = findChild(window.contentItem, "chatCanvas");
        const sidebar = findChild(window.contentItem, "sidebar");
        const composer = findChild(window.contentItem, "composerSurface");
        window.cmd("saveLocal", {themeMode: "light", accentColor: "#a04380"});
        compare(canvas.color.toString(), "#ffffff");
        for (const area of [sidebar, composer]) {
            verify(area.color.r > area.color.b && area.color.b > area.color.g);
            verify(area.color.g > .85);
        }
        window.cmd("saveLocal", {accentColor: "#2762b0"});
        compare(canvas.color.toString(), "#ffffff");
        for (const area of [sidebar, composer])
            verify(area.color.b > area.color.g && area.color.g > area.color.r);
        window.cmd("saveLocal", {themeMode: "dark"});
        compare(canvas.color.toString(), "#202020");
        for (const area of [sidebar, composer]) {
            verify(area.color.b > area.color.g && area.color.g > area.color.r);
            verify(area.color.b < .35);
        }
    }
    function test_sidebarResizesAndRestores() {
        const rail = findChild(window.contentItem, "sidebar");
        const toggle = findChild(window.contentItem, "sidebarToggle");
        const handle = findChild(window.contentItem, "sidebarResizeHandle");
        const area = window.contentItem;
        const y = Math.floor(area.height / 2);
        tryCompare(rail, "width", 244);
        mousePress(handle, handle.width / 2, y, Qt.LeftButton);
        mouseMove(area, 310, y);
        mouseRelease(area, 310, y, Qt.LeftButton);
        tryCompare(rail, "width", 310);
        compare(mock.state.local.sidebarWidth, 310);
        mouseClick(toggle);
        tryCompare(rail, "width", 60);
        mouseClick(toggle);
        tryCompare(rail, "width", 310);
        mousePress(handle, handle.width / 2, y, Qt.LeftButton);
        mouseMove(area, 120, y);
        mouseRelease(area, 120, y, Qt.LeftButton);
        tryCompare(rail, "width", 60);
        verify(mock.state.local.sidebarCollapsed);
        // 拖拽直接越过吸附阈值后，仍能找回上次展开的宽度。
        mouseClick(toggle);
        tryCompare(rail, "width", 310);
    }
    function test_aboutLicenseAndVersion() {
        window.beginSettings("identity");
        const scene = window.contentItem;
        const theme = findChild(scene, "settingsNav-theme");
        const about = findChild(scene, "settingsNav-about");
        verify(about.y > theme.y);
        compare(about.text, "关于");
        mouseClick(about);
        tryVerify(() => about.active);
        compare(findChild(scene, "aboutProduct").text, "LinkDesk");
        const version = findChild(scene, "aboutVersion");
        const originalVersion = Qt.application.version;
        try {
            Qt.application.version = "9.8.7-test";
            tryCompare(version, "text", "版本 9.8.7-test");
        } finally {
            Qt.application.version = originalVersion;
        }
        const license = findChild(scene, "aboutLicense");
        compare(license.text, mock.licenseText);
        verify(license.readOnly && license.selectByMouse);
        const copy = findChild(scene, "copyLicense");
        verify(waitForRendering(copy));
        mouseClick(copy);
        compare(mock.lastCommand, "copy");
        compare(mock.lastArgs.text, mock.licenseText);
        compare(copy.symbol, "check");
        license.selectAll();
        compare(license.selectedText, mock.licenseText);
        window.width = window.minimumWidth;
        window.height = window.minimumHeight;
        tryCompare(about, "text", "");
        compare(about.Accessible.name, "关于");
        const scroll = findChild(scene, "settingsScroll");
        tryVerify(() => scroll.contentHeight > scroll.availableHeight);
        verify(license.contentWidth <= license.width + 1);
        scroll.contentItem.contentY = scroll.contentHeight - scroll.availableHeight;
        verify(scroll.contentItem.contentY > 0);
        mouseClick(theme);
        tryVerify(() => !findChild(scene, "aboutLicense"));
    }
    function test_themeTabUpdatesOpenWindow() {
        window.beginSettings("theme");
        const modeDark = findChild(window.contentItem, "themeModeDark");
        verify(modeDark !== null);
        // 首次进入主题分区时 Loader 刚创建单选按钮，先让外层滚动区和布局完成一次绘制。
        verify(waitForRendering(modeDark));
        mouseClick(modeDark);
        compare(mock.state.local.themeMode, "dark");
        verify(window.theme.dark);
        compare(window.palette.window, window.theme.window);
        compare(window.palette.toolTipText, window.theme.text);
        const language = findChild(window.contentItem, "themeLanguage");
        compare(language.count, 4);
        language.activated(3);
        compare(mock.state.local.language, "ja");
        window.cmd("saveLocal", {fontSize: 20, accentColor: "#b42937", backgroundOpacity: 47, backgroundBlur: 60});
        compare(window.font.pixelSize, 20);
        const picture = findChild(window.contentItem, "chatBackground");
        compare(picture.imageOpacity, .47);
        compare(picture.blurPercent, 60);
        mouseClick(findChild(window.contentItem, "themeModeLight"));
        verify(!window.theme.dark);
        mouseClick(findChild(window.contentItem, "themeModeSystem"));
        compare(window.theme.dark, Application.styleHints.colorScheme === Qt.ColorScheme.Dark);
    }
    function test_indirectTrustFromNetworkAndReceipt() {
        const scene = window.contentItem;
        const rows = mock.state.devices.map(d => d.id === "C" ? Object.assign({}, d, {canRequestIndirectTrust: true}) : d);
        const messages = mock.state.messages.map(m => m.id !== "g" ? m : Object.assign({}, m, {deliveries: [
            {peer: "B", code: "delivered"}, {peer: "C", code: "waiting", needsIdentityTrust: true}
        ]}));
        mock.state = Object.assign({}, mock.state, {devices: rows, messages: messages});
        window.beginSettings("network");
        const net = findChild(scene, "networkPanel");
        net.choose("C");
        const button = findChild(net, "networkTrustAction");
        tryCompare(button, "visible", true);
        verify(button.enabled);
        button.clicked();
        compare(mock.lastCommand, "requestIndirectTrust");
        compare(mock.lastArgs.id, "C");
        net.choose("B");
        tryCompare(button, "visible", false);
        window.page = "chat";
        const chat = findChild(scene, "chatPage");
        chat.showReceipt("g", "A");
        const receipt = findChild(chat, "receiptDialog");
        tryCompare(receipt, "opened", true);
        tryVerify(() => findChild(receipt.contentItem, "receiptTrustAction-C") !== null);
        const target = findChild(receipt.contentItem, "receiptTrustAction-C");
        verify(target.visible && target.enabled);
        verify(!findChild(receipt.contentItem, "receiptTrustAction-B").visible);
        target.clicked();
        compare(mock.lastCommand, "requestIndirectTrust");
        compare(mock.lastArgs.id, "C");
        receipt.close();
        window.beginSettings("identity");
        const permit = findChild(scene, "allowIndirectTrust");
        const trust = findChild(scene, "trustAllIndirect");
        compare(permit.checked, false);
        compare(trust.checked, false);
        permit.checked = true;
        permit.clicked();
        compare(mock.lastArgs.allowIndirectTrust, true);
        compare(trust.checked, false);
        mock.state = Object.assign({}, mock.state, {indirectTrustRequests: [
            {requestId: "indirect-1", peerId: "C", name: "笔记本", fingerprint: "1234"}
        ]});
        const prompt = findChild(scene, "pairRequestPrompt");
        tryCompare(prompt, "opened", true);
        compare(prompt.indirect, true);
        prompt.answer(true);
        compare(mock.lastCommand, "answerIndirectTrust");
        compare(mock.lastArgs.id, "indirect-1");
        compare(mock.lastArgs.allow, true);
    }
    function test_addressPairPrompt() {
        const dialog = findChild(window.contentItem, "pairRequestPrompt");
        const request = {method: "address", id: "request-1", peerId: "B", name: "工作站", fingerprint: "1234"};
        mock.state = Object.assign({}, mock.state, {
            local: Object.assign({}, mock.state.local, {whitelistEnabled: true, whitelist: []}),
            pairRequests: [request]
        });
        tryCompare(dialog, "opened", true);
        compare(dialog.needsAdmission, true);
        dialog.answer(false);
        compare(mock.lastCommand, "answerPair");
        compare(mock.lastArgs.id, request.id);
        compare(mock.lastArgs.allow, false);
        tryCompare(dialog, "opened", false);
        mock.state = Object.assign({}, mock.state, {
            local: Object.assign({}, mock.state.local, {whitelist: ["B"]}),
            pairRequests: [Object.assign({}, request, {id: "request-2"})]
        });
        tryCompare(dialog, "opened", true);
        compare(dialog.needsAdmission, false);
        dialog.answer(true);
        compare(mock.lastArgs.allow, true);
        compare(mock.lastArgs.admit, false);
        tryCompare(dialog, "opened", false);
    }
    function test_localControlsCommitIndependently() {
        window.beginSettings("identity");
        const page = findChild(window.contentItem, "settingsPage");
        const name = findChild(page, "localDeviceName"), quota = findChild(page, "localQuota");
        const relay = findChild(page, "localRelay");
        name.text = "New Name";
        name.textEdited();
        quota.text = "51";
        quota.textEdited();
        name.forceActiveFocus();
        keyClick(Qt.Key_Return);
        compare(mock.lastArgs, {name: "New Name"});
        compare(quota.text, "51");
        relay.click();
        compare(mock.lastArgs, {relay: true});
        compare(quota.text, "51");
        verify(quota.pending);
        const publicPort = findChild(page, "networkPortInput");
        publicPort.text = "5555";
        publicPort.textEdited();
        findChild(page, "saveLocalSettings").clicked();
        compare(mock.lastArgs, {networkPort: 5555, quotaMiB: 51});
        verify(!quota.pending);
        mock.rejected = "saveLocal";
        relay.click();
        compare(relay.checked, true);
        quota.text = "305";
        quota.textEdited();
        quota.accepted();
        verify(quota.pending);
        mock.state = Object.assign({}, mock.state, {local: Object.assign({}, mock.state.local, {quotaMiB: 68})});
        compare(quota.text, "305");
    }
    function test_channelControlsCommitIndependently() {
        window.beginSettings("channels");
        const page = findChild(window.contentItem, "settingsPage");
        page.editChannel("B");
        const editor = findChild(page, "channelEditor");
        tryCompare(editor, "opened", true);
        const content = editor.contentItem;
        const host = findChild(content, "channelRemoteHost"), rx = findChild(content, "channelReceiveRate");
        host.text = "unfinished";
        rx.text = "";
        const tx = findChild(content, "channelSendRate");
        tx.text = "123";
        tx.forceActiveFocus();
        keyClick(Qt.Key_Return);
        compare(mock.lastArgs, {id: "B", channelId: "lan", policy: {sendRateKiB: 123}});
        const dial = findChild(content, "channelDial");
        dial.click();
        compare(mock.lastArgs, {id: "B", channelId: "lan", policy: {dial: false}});
        compare(host.text, "unfinished");
        compare(rx.text, "");
        editor.close();
        editor.edit({policy: {sendLimitByKindMiB: {audio: 21, file: 11}}}, true);
        tryCompare(editor, "opened", true);
        const fileLimit = findChild(content, "sendLimit-file");
        fileLimit.text = "23";
        fileLimit.accepted();
        compare(mock.lastCommand, "saveChannelDefaults");
        compare(mock.lastArgs, {policy: {sendLimitByKindMiB: {audio: 21, file: 23}}});
        mock.rejected = "saveChannelDefaults";
        dial.click();
        compare(dial.checked, true);
        editor.close();
    }
    function channelFields(editor) {
        const field = key => findChild(editor.contentItem, "channel" + key);
        return {mode: field("IncomingOnly"), dial: field("Dial"), accept: field("AcceptDial"), proxy: field("UseSystemProxy"),
                local: field("LocalHost"), source: field("LocalPort"), host: field("RemoteHost"),
                port: field("RemotePort"), speed: findChild(editor.contentItem, "testSingleChannel")};
    }
    function test_newIncomingChannel() {
        window.beginSettings("channels");
        findChild(window.contentItem, "addPath-B").click();
        const editor = findChild(findChild(window.contentItem, "settingsPage"), "channelEditor");
        tryCompare(editor, "opened", true);
        const f = channelFields(editor);
        verify(!f.mode.checked);
        verify(!f.proxy.checked && f.proxy.enabled);
        f.local.text = "192.0.2.8";
        f.source.text = "70000";
        f.host.text = "unfinished";
        f.port.text = "70000";
        f.accept.click();
        mock.lastCommand = "";
        f.mode.forceActiveFocus();
        keyClick(Qt.Key_Space);
        verify(f.mode.checked && f.local.enabled);
        verify(!f.host.enabled && !f.port.enabled && !f.source.enabled && !f.proxy.enabled);
        verify(!f.dial.enabled && !f.dial.checked && !f.accept.enabled && f.accept.checked);
        f.mode.click();
        compare(f.host.text, "unfinished");
        compare(f.port.text, "70000");
        verify(f.host.enabled && f.port.enabled && f.source.enabled);
        verify(f.dial.enabled && f.dial.checked && f.accept.enabled && !f.accept.checked);
        editor.save();
        compare(mock.lastCommand, "");
        f.mode.click();
        findChild(editor.contentItem, "saveChannelSettings").click();
        compare(mock.lastCommand, "addChannelPath");
        verify(mock.lastArgs.incomingOnly && !mock.lastArgs.policy.dial && mock.lastArgs.policy.acceptDial);
        compare(mock.lastArgs.useSystemProxy, false);
        compare(mock.lastArgs.remoteHost, "");
        compare(mock.lastArgs.remotePort, 0);
        compare(mock.lastArgs.localHost, "192.0.2.8");
        compare(mock.lastArgs.localPort, 0);
        tryCompare(editor, "opened", false);
        editor.edit({policy: {acceptDial: false}}, true);
        tryCompare(editor, "opened", true);
        verify(!f.mode.visible && !f.proxy.visible && f.dial.enabled && f.accept.enabled && !f.accept.checked);
        editor.save();
        compare(mock.lastCommand, "saveChannelDefaults");
        verify(!("incomingOnly" in mock.lastArgs));
        verify(!("useSystemProxy" in mock.lastArgs) && !("useSystemProxy" in mock.lastArgs.policy));
    }
    function test_channelDirectionRoundTrip() {
        window.beginSettings("channels");
        const page = findChild(window.contentItem, "settingsPage");
        page.editChannel("B");
        const editor = findChild(page, "channelEditor");
        tryCompare(editor, "opened", true);
        const f = channelFields(editor);
        mock.rejected = "saveChannelPath";
        f.mode.click();
        verify(!f.mode.checked && f.dial.checked && f.host.enabled);
        compare(f.host.text, "127.0.0.1");
        mock.rejected = "";
        f.accept.click();
        f.mode.click();
        compare(mock.lastCommand, "saveChannelPath");
        compare(mock.lastArgs, {id: "B", channelId: "lan", incomingOnly: true, remoteHost: "",
                               remotePort: 0, useSystemProxy: false, policy: {dial: false, acceptDial: true}});
        f.mode.click();
        compare(mock.lastArgs, {id: "B", channelId: "lan", incomingOnly: false, remoteHost: "127.0.0.1",
                               remotePort: 48321, useSystemProxy: false, policy: {dial: true, acceptDial: false}});
        // 打开已经保存为仅连入的通道时，原端点只用于切回拨出模式。
        editor.close();
        const saved = {remoteHost: "2001:db8::a", remotePort: 12345, dial: true, acceptDial: false};
        editor.editPath({id: "B"}, {channelId: "lan", incomingOnly: true, localPort: 9421, useSystemProxy: true,
                        savedEndpoint: saved, policy: {dial: false, acceptDial: true}});
        tryCompare(editor, "opened", true);
        verify(f.mode.checked && !f.host.enabled && !f.dial.checked && f.accept.checked);
        verify(f.proxy.checked && !f.proxy.enabled);
        compare(f.host.text, "");
        f.mode.click();
        compare(f.host.text, saved.remoteHost);
        compare(f.port.text, "12345");
        verify(f.dial.checked && !f.accept.checked);
        verify(f.proxy.checked && f.proxy.enabled);
        compare(mock.lastArgs, {id: "B", channelId: "lan", incomingOnly: false, remoteHost: saved.remoteHost,
                               remotePort: 12345, useSystemProxy: true, policy: {dial: true, acceptDial: false}});
        f.mode.click();
        editor.save();
        compare(mock.lastArgs.useSystemProxy, true);
        compare(mock.lastArgs.localPort, 9421);
        compare(mock.lastArgs.remotePort, 0);
    }
    function test_legacyIncomingNeedsCompleteEndpoint() {
        window.beginSettings("channels");
        const editor = findChild(findChild(window.contentItem, "settingsPage"), "channelEditor");
        editor.editPath({id: "B"}, {channelId: "legacy", remoteHost: "", remotePort: 0,
                        policy: {dial: true, acceptDial: false}});
        tryCompare(editor, "opened", true);
        const f = channelFields(editor);
        verify(f.mode.checked && !f.dial.checked && f.accept.checked);
        mock.lastCommand = "";
        f.mode.click();
        verify(f.dial.checked && f.accept.checked && !f.speed.enabled);
        f.accept.click();
        f.proxy.click();
        f.host.accepted();
        editor.save();
        compare(mock.lastCommand, "");
        f.host.text = "192.0.2.23";
        f.port.text = "0";
        editor.save();
        compare(mock.lastCommand, "");
        f.port.text = "48323";
        f.port.forceActiveFocus();
        keyClick(Qt.Key_Return);
        compare(mock.lastCommand, "saveChannelPath");
        compare(mock.lastArgs, {id: "B", channelId: "legacy", incomingOnly: false, remoteHost: "192.0.2.23",
                               remotePort: 48323, useSystemProxy: true, policy: {dial: true, acceptDial: false}});
        editor.close();
    }
    function test_proxySettingBelongsToOnePath() {
        window.beginSettings("channels");
        const page = findChild(window.contentItem, "settingsPage");
        const editor = findChild(page, "channelEditor");
        page.editChannel("B");
        tryCompare(editor, "opened", true);
        const f = channelFields(editor);
        verify(!f.proxy.checked && f.proxy.enabled);
        f.host.text = "unfinished";
        mock.rejected = "saveChannelPath";
        f.proxy.click();
        compare(mock.lastArgs, {id: "B", channelId: "lan", useSystemProxy: true});
        verify(!f.proxy.checked);
        mock.rejected = "";
        f.proxy.click();
        compare(mock.lastCommand, "saveChannelPath");
        compare(mock.lastArgs, {id: "B", channelId: "lan", useSystemProxy: true});
        verify(f.proxy.checked);
        compare(f.host.text, "unfinished");
        f.host.text = "192.0.2.8";
        editor.save();
        compare(mock.lastArgs.useSystemProxy, true);
        verify(!("useSystemProxy" in mock.lastArgs.policy));
        tryCompare(editor, "opened", false);

        findChild(page, "addPath-B").click();
        tryCompare(editor, "opened", true);
        verify(!f.proxy.checked);
        mock.lastCommand = "";
        f.host.text = "192.0.2.8";
        f.proxy.click();
        compare(mock.lastCommand, "");
        editor.save();
        compare(mock.lastCommand, "addChannelPath");
        compare(mock.lastArgs.useSystemProxy, true);
        verify(!("useSystemProxy" in mock.lastArgs.policy));
    }
    function test_proxyConnectionStatus() {
        const base = {channelId: "a", selected: true, remoteHost: "192.0.2.2", remotePort: 1234, useSystemProxy: true};
        const update = (change, other) => {
            const current = Object.assign({}, base, change);
            const paths = other ? [current, other] : [current];
            mock.state = Object.assign({}, mock.state, {channels: [{id: "B", name: "工作站", online: !!current.online, paths: paths}]});
        };
        update({online: false}, Object.assign({}, base, {channelId: "b", selected: false, useSystemProxy: false}));
        window.beginSettings("channels");
        const page = findChild(window.contentItem, "settingsPage");
        const item = name => findChild(page, name);
        verify(item("pathStatus-a").text.includes("使用系统代理"));
        verify(item("pathStatus-b").text.includes("直连"));
        item("configurePath-a").click();
        const editor = item("channelEditor");
        tryCompare(editor, "opened", true);
        const f = channelFields(editor);
        verify(f.proxy.checked);
        const status = findChild(editor.contentItem, "channelSpeedStatus");
        update({online: true, connectionMode: "direct"});
        verify(status.text.includes("系统选择直连"));
        compare(status.text, item("pathStatus-a").text);
        update({online: true, connectionMode: "incoming"});
        verify(status.text.includes("对方连入") && !status.text.includes("代理"));
        update({online: true, connectionMode: "http", proxyHost: "proxy.example", proxyPort: 9090, proxyUser: "secret"});
        verify(status.text.includes("HTTP 代理") && status.text.includes("proxy.example:9090") && !status.text.includes("secret"));
        update({online: true, connectionMode: "socks5", proxyHost: "2001:db8::6", proxyPort: 1080});
        verify(status.text.includes("SOCKS5 代理") && status.text.includes("[2001:db8::6]:1080"));
        update({online: true, connectionMode: "http", proxyHost: "user:secret@proxy.example", proxyPort: 9090});
        verify(!status.text.includes("secret"));
        update({online: true, connectionMode: "direct", pendingReconnect: true, canMeasure: false});
        verify(status.text.includes("当前任务结束后") && !status.text.includes("系统选择直连"));
        verify(!f.speed.enabled && !item("testAllPaths-B").enabled);
        compare(status.text, item("pathStatus-a").text);
        update({online: true, connectionMode: "direct", useSystemProxy: false, canMeasure: true});
        verify(f.speed.enabled && item("testAllPaths-B").enabled);
        verify(status.text.includes("直连") && !status.text.includes("系统") && !status.text.includes("重连"));
        editor.close();
    }
    function test_incomingSpeedTracksLivePath() {
        const setPaths = paths => {
            mock.state = Object.assign({}, mock.state, {channels: [{id: "B", name: "工作站", online: true, paths: paths}]});
        };
        const incoming = {channelId: "in", incomingOnly: true, remoteHost: "", selected: true, online: false, canMeasure: false};
        setPaths([incoming]);
        window.beginSettings("channels");
        const page = findChild(window.contentItem, "settingsPage");
        const item = name => findChild(page, name);
        const connectionCheck = () => findChild(item("deviceActions-B").parent.parent, "deviceActionsMenu-B").itemAt(0);
        verify(!item("testAllPaths-B").enabled && !connectionCheck().enabled);
        verify(item("pathStatus-in").text.includes("连接后才能测速"));
        item("configurePath-in").click();
        const editor = item("channelEditor");
        tryCompare(editor, "opened", true);
        const f = channelFields(editor);
        verify(!f.speed.enabled && f.speed.hint.includes("连接后才能测速"));
        setPaths([Object.assign({}, incoming, {online: true, canMeasure: true})]);
        tryCompare(f.speed, "enabled", true);
        verify(!f.speed.hint);
        f.speed.click();
        compare(mock.lastCommand, "testChannelSpeed");
        compare(mock.lastArgs, {id: "B", channelId: "in"});
        verify(item("testAllPaths-B").enabled && !connectionCheck().enabled);
        setPaths([Object.assign({}, incoming, {online: true})]);
        verify(!f.speed.enabled && !item("testAllPaths-B").enabled);
        setPaths([{channelId: "in", remoteHost: "", selected: true, online: true}]);
        verify(f.speed.enabled && item("testAllPaths-B").enabled);
        setPaths([incoming, {channelId: "out", remoteHost: "192.0.2.3", canMeasure: true}]);
        verify(!f.speed.enabled && item("testAllPaths-B").enabled && !connectionCheck().enabled);
        editor.close();
    }
    function test_routeAndGroupControlsCommitIndependently() {
        window.beginSettings("network");
        const net = findChild(window.contentItem, "networkPanel");
        net.choose("B");
        net.draftHops = ["C"];
        net.dirty = true;
        net.choose("B");
        compare(net.draftHops, ["C"]);
        findChild(net, "saveRouteSettings").clicked();
        compare(mock.lastArgs, {id: "B", preferred: [], required: [], directOnly: false});
        net.choose("C");
        compare(net.target, "B");
        compare(net.draftHops, ["C"]);
        findChild(net, "pendingRouteSelection").close();
        findChild(net, "preferDraftRoute").clicked();
        compare(mock.lastArgs, {id: "B", preferred: [["C"]], required: [], directOnly: false});
        findChild(net, "requireDraftRoute").clicked();
        compare(mock.lastArgs.required, ["C"]);
        findChild(net, "routeDirectOnly").click();
        compare(mock.lastArgs, {id: "B", preferred: [["C"]], required: [], directOnly: true});
        const group = findChild(window.contentItem, "recipientGroupEditor");
        group.edit({id: "friends", name: "Friends", members: ["B"]});
        tryCompare(group, "opened", true);
        const name = findChild(group.contentItem, "recipientGroupName");
        name.text = "New name";
        const members = findChild(group.contentItem, "recipientGroupMembers");
        tryVerify(() => !!members.itemAtIndex(1));
        members.itemAtIndex(1).click();
        compare(mock.lastArgs, {id: "friends", name: "Friends", members: ["B","C"]});
        name.accepted();
        compare(mock.lastArgs, {id: "friends", name: "New name", members: ["B","C"]});
        group.close();
    }
    function test_channelRulesAndReceipts() {
        window.beginSettings("channels");
        const settings = findChild(window.contentItem, "settingsPage");
        settings.editChannel("B");
        const editor = findChild(settings, "channelEditor");
        tryCompare(editor, "opened", true);
        editor.save();
        compare(mock.lastCommand, "saveChannelPath");
        compare(mock.lastArgs.id, "B");
        compare(mock.lastArgs.channelId, "lan");
        compare(mock.lastArgs.policy.strategy, "keep");
        compare(mock.lastArgs.policy.receiveLimitByKindMiB.video, 0);
        editor.close();
        editor.edit({
            policy: {
                strategy: "poll",
                pollSeconds: 90,
                sendRateKiB: 256
            }
        }, true);
        editor.save();
        compare(mock.lastCommand, "saveChannelDefaults");
        compare(mock.lastArgs.policy.sendRateKiB, 256);
        verify(!("autoAccept" in mock.lastArgs.policy) && !("paused" in mock.lastArgs.policy));
        editor.close();
        window.page = "chat";
        const chat = findChild(window.contentItem, "chatPage");
        window.filterIds = ["C"];
        chat.showReceipt("g");
        compare(chat.receipt.deliveries.length, 2);
        compare(chat.receipt.deliveries[0].peer, "B");
    }
    function test_deviceAndChannelActions() {
        window.beginSettings("channels");
        const scene = window.contentItem;
        const settings = findChild(scene, "settingsPage");
        verify(findChild(scene, "pathStatus-lan").text.includes("已连接"));
        verify(findChild(scene, "pathStatus-wifi").text.includes("未连接"));
        findChild(scene, "selectPath-wifi").clicked();
        compare(mock.lastCommand, "selectChannelPath");
        compare(mock.lastArgs, {id: "B", channelId: "wifi"});
        findChild(scene, "testAllPaths-B").clicked();
        compare(mock.lastCommand, "testAllChannelSpeeds");
        compare(mock.lastArgs.id, "B");

        findChild(scene, "configurePath-wifi").clicked();
        const editor = findChild(settings, "channelEditor");
        tryCompare(editor, "opened", true);
        const testButton = findChild(editor.contentItem, "testSingleChannel");
        verify(testButton.enabled);
        testButton.clicked();
        compare(mock.lastCommand, "testChannelSpeed");
        compare(mock.lastArgs, {id: "B", channelId: "wifi"});
        findChild(editor.contentItem, "channelRemotePort").text = "48400";
        verify(!testButton.enabled);
        editor.close();

        findChild(scene, "addPath-B").clicked();
        tryCompare(editor, "opened", true);
        findChild(editor.contentItem, "channelRemoteHost").text = "192.0.2.7";
        findChild(editor.contentItem, "channelRemotePort").text = "70000";
        editor.save();
        verify(mock.lastCommand !== "addChannelPath");
        findChild(editor.contentItem, "channelRemotePort").text = "48322";
        editor.save();
        compare(mock.lastCommand, "addChannelPath");
        compare(mock.lastArgs.remoteHost, "192.0.2.7");
        compare(mock.lastArgs.remotePort, 48322);
        compare(mock.lastArgs.localPort, 0);
        editor.close();

        findChild(scene, "addDevice").clicked();
        const add = findChild(settings, "addDeviceDialog");
        tryCompare(add, "opened", true);
        findChild(add.contentItem, "addressPairEndpoint").text = " [::1]:48325 ";
        findChild(add.contentItem, "pairByAddress").clicked();
        compare(mock.lastCommand, "pairAddress");
        compare(mock.lastArgs, {address: "[::1]:48325"});
        add.close();
    }

    function test_removeDeviceMenuAndConfirmation() {
        window.beginSettings("channels");
        const page = findChild(window.contentItem, "settingsPage");
        const button = findChild(page, "deviceActions-B");
        const menu = findChild(button.parent.parent, "deviceActionsMenu-B");
        const confirm = findChild(page, "confirmChannelDeletion");
        verify(menu !== null && confirm !== null);
        button.clicked();
        tryCompare(menu, "opened", true);
        verify(menu.background.radius > 0);
        compare(menu.background.color, window.theme.surface);
        const remove = menu.itemAt(menu.count - 1);
        compare(remove.text, "删除设备…");
        verify(remove.background.radius > 0);
        compare(remove.contentItem.color, window.theme.danger);
        mouseClick(remove);
        tryCompare(confirm, "opened", true);
        compare(confirm.heading, "删除设备");
        keyClick(Qt.Key_Escape);
        tryCompare(confirm, "opened", false);
        verify(mock.lastCommand !== "removeDevice");
        button.clicked();
        tryCompare(menu, "opened", true);
        mouseClick(remove);
        tryCompare(confirm, "opened", true);
        findChild(confirm.contentItem, "confirmDeviceOrChannelDeletion").clicked();
        compare(mock.lastCommand, "removeDevice");
        compare(mock.lastArgs, {id: "B"});
    }

    function test_headerDividersAndQuickNetwork() {
        const sidebar = findChild(window.contentItem, "sidebarHeaderLine");
        const chat = findChild(window.contentItem, "chatHeaderLine");
        const quick = findChild(window.contentItem, "quickNetworkEntry");
        tryVerify(() => quick.visible);
        compare(sidebar.mapToItem(window.contentItem, 0, 0).y, chat.mapToItem(window.contentItem, 0, 0).y);
        quick.clicked();
        const popup = findChild(window.contentItem, "quickNetworkDialog");
        tryCompare(popup, "opened", true);
        popup.close();
        window.beginSettings("identity");
        const settings = findChild(window.contentItem, "settingsHeaderLine");
        tryVerify(() => !quick.visible);
        compare(sidebar.mapToItem(window.contentItem, 0, 0).y, settings.mapToItem(window.contentItem, 0, 0).y);
    }
    function test_forceDeleteConfirmsOriginalSender() {
        const chat = findChild(window.contentItem, "chatPage");
        chat.showReceipt("b", "B");
        const receipt = findChild(chat, "receiptDialog");
        tryCompare(receipt, "opened", true);
        findChild(receipt.contentItem, "forceDeleteMessage").clicked();
        const confirm = findChild(chat, "confirmForceDelete");
        tryCompare(confirm, "opened", true);
        confirm.close();
        verify(mock.lastCommand !== "forceDeleteMessage");
        findChild(receipt.contentItem, "forceDeleteMessage").clicked();
        tryCompare(confirm, "opened", true);
        findChild(confirm.contentItem, "commitForceDelete").clicked();
        compare(mock.lastCommand, "forceDeleteMessage");
        compare(mock.lastArgs.sender, "B");
        compare(mock.lastArgs.id, "b");
        window.beginSettings("identity");
        const settings = findChild(window.contentItem, "settingsPage");
        const clear = findChild(settings, "forceClearMessages");
        clear.clicked();
        const storage = findChild(settings, "storageConfirm");
        tryCompare(storage, "opened", true);
        compare(storage.actionName, "forceClearHistory");
        storage.execute();
        compare(mock.lastCommand, "forceClearHistory");
    }
    function test_graphAndMatrix() {
        window.beginSettings("network");
        const net = findChild(window.contentItem, "networkPanel");
        const matrix = findChild(net, "matrixBoard");
        compare(net.matrix, false);
        net.choose("C");
        compare(net.target, "C");
        const more = Array.from(mock.state.devices);
        for (let i = 1; i <= 17; ++i)
            more.push({
                id: "n" + i,
                name: "终端 " + i,
                online: true
            });
        mock.state = Object.assign({}, mock.state, {
            devices: more
        });
        tryCompare(net, "matrix", true);
        compare(net.nodes.length, 20);
        verify(matrix.visible);
        net.choose("n17");
        compare(net.target, "n17");
        net.inspect("A", "B");
        verify(net.edgeDetail.indexOf("双向") >= 0);
    }
    function test_graphIcons_data() {
        return [
            {tag: "wide-light", width: 1100, mode: "light", size: 14},
            {tag: "narrow-dark", width: 610, mode: "dark", size: 14},
            {tag: "narrow-large-text", width: 610, mode: "dark", size: 20}
        ];
    }
    function test_sharedDeviceIcons() {
        // 固定像素的 PNG 可在截图中与主题色图形明确区分。B 离线，C 模拟没有平台信息的旧设备。
        const sample = "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGOQvPIEAALbAdL4iLU2AAAAAElFTkSuQmCC";
        const scene = window.contentItem;
        const recipient = id => findChild(scene, "recipient-" + id);
        const sidebarIcon = id => findChild(recipient(id), "recipientDeviceIcon");
        const channelIcon = id => findChild(scene, "channelIcon-" + id);
        function checkIcon(icon, platform, custom) {
            compare(icon.symbol, platform);
            const image = findChild(icon, "customDevicePicture");
            tryCompare(image, "status", custom ? Image.Ready : Image.Null);
            compare(image.visible, custom);
            if (scene.Screen.devicePixelRatio !== 1)
                return;
            const p = icon.mapToItem(scene, icon.width / 2, icon.height / 2);
            // 快照和贴图可能在相邻的两个渲染帧提交；验证用户看到的中心像素。
            tryVerify(() => (grabImage(scene).pixel(Math.floor(p.x), Math.floor(p.y)).toString() === "#19d4e4") === custom);
        }
        const peers = [
            {id: "B", name: "工作站", online: false, platform: "linux"},
            {id: "C", name: "旧版终端", online: false}
        ];
        mock.state = Object.assign({}, mock.state, {devices: peers, channels: peers});
        tryVerify(() => recipient("B") !== null);
        checkIcon(sidebarIcon("C"), "device", false);
        const group = recipient("g");
        verify(findChild(group, "recipientGroupIcon").visible);
        verify(!findChild(group, "recipientDeviceIcon").visible);
        mouseClick(group);
        compare(window.groupId, "g");
        window.cmd("setDeviceIcon", {id: "B", source: sample});
        checkIcon(sidebarIcon("B"), "linux", true);
        mouseClick(recipient("B"));
        compare(window.recipients, ["B"]);

        mouseClick(findChild(scene, "sidebarToggle"));
        tryCompare(findChild(scene, "sidebar"), "width", window.collapsedWidth);
        const compact = sidebarIcon("B");
        const center = compact.mapToItem(recipient("B"), compact.width / 2, 0);
        verify(Math.abs(center.x - recipient("B").width / 2) <= 1);
        checkIcon(compact, "linux", true);

        window.beginSettings("channels");
        checkIcon(channelIcon("C"), "device", false);
        checkIcon(channelIcon("B"), "linux", true);
        window.beginSettings("network");
        const net = findChild(scene, "networkPanel");
        net.choose("B");
        findChild(net, "resetDeviceIcon").clicked();
        window.beginSettings("channels");
        checkIcon(channelIcon("B"), "linux", false);
        window.page = "chat";
        checkIcon(sidebarIcon("B"), "linux", false);
    }
    function test_graphIcons(data) {
        const picture = Qt.resolvedUrl("../../ui/assets/setup-arrow.svg").toString();
        mock.state = Object.assign({}, mock.state, {
            local: Object.assign({}, mock.state.local, {themeMode: data.mode, fontSize: data.size}),
            devices: [
                {id: "A", name: "SampleDesktop", platform: "windows", online: true},
                {id: "B", name: "Linux 工作站 · 工程组的长设备名称", platform: "linux", online: true},
                {id: "C", name: "Android", platform: "android", customIcon: picture, online: true},
                {id: "D", name: "旧版", online: false},
                {id: "E", name: "平板", platform: "android", online: true}
            ]
        });
        window.width = data.width;
        window.beginSettings("network");
        const net = findChild(window.contentItem, "networkPanel");
        const frame = findChild(net, "nodeGraph");
        const viewport = findChild(net, "graphViewport");
        const selector = findChild(net, "deviceSelector");
        const detailIcon = findChild(net, "detailDeviceIcon");
        const reset = findChild(net, "resetDeviceIcon");
        if (data.width < 820) {
            tryCompare(window, "sidebarCollapsed", true);
            tryCompare(findChild(window.contentItem, "sidebar"), "width", window.collapsedWidth);
        }
        verify(waitForPolish(window));
        tryVerify(() => frame.width > 250 && Math.abs(frame.height - frame.width * 9 / 16) <= 1);
        if (data.size === 14)
            compare(viewport.interactive, false);
        // 四个在线节点分别落在上下左右，按按钮的外边缘实测四边留白。大字号可滚动时取完整画布。
        const bounds = ["A", "B", "C", "E"].map(id => {
            const node = findChild(net, "graphNode-" + id);
            const pos = node.mapToItem(viewport.contentItem, 0, 0);
            return {left: pos.x, top: pos.y, right: pos.x + node.width, bottom: pos.y + node.height};
        });
        const gaps = [
            Math.min(...bounds.map(r => r.left)), Math.min(...bounds.map(r => r.top)),
            viewport.contentWidth - Math.max(...bounds.map(r => r.right)),
            viewport.contentHeight - Math.max(...bounds.map(r => r.bottom))
        ];
        verify(gaps.every(gap => gap >= 23.5), "Node margins: " + gaps.join(", "));
        verify(Math.abs(gaps[0] - gaps[2]) <= 1 && Math.abs(gaps[1] - gaps[3]) <= 1);
        verify(selector.width > 180);
        compare(findChild(net, "nodeIcon-A").symbol, "windows");
        compare(findChild(net, "nodeIcon-B").symbol, "linux");
        compare(findChild(net, "nodeIcon-C").symbol, "android");
        compare(findChild(net, "nodeIcon-C").customIcon.toString(), picture);
        const nodeA = findChild(net, "graphNode-A");
        const nodeB = findChild(net, "graphNode-B");
        if (data.tag === "wide-light") {
            const outer = findChild(window.contentItem, "settingsScroll").contentItem;
            tryVerify(() => outer.contentHeight > outer.height);
            const before = outer.contentY;
            // 在顶点左侧的空白处滚动，外层设置页应接收滚轮，随后还原坐标再点节点和边。
            mouseWheel(frame, frame.width / 6, frame.height / 6, 0, -120);
            tryVerify(() => outer.contentY > before);
            outer.contentY = before;
        }
        const a = nodeA.mapToItem(frame, nodeA.width / 2, nodeA.height / 2);
        const b = nodeB.mapToItem(frame, nodeB.width / 2, nodeB.height / 2);
        mouseClick(frame, (a.x + b.x) / 2, (a.y + b.y) / 2);
        verify(net.edgeDetail.includes("双向"));
        mouseClick(nodeB);
        compare(net.target, "B");
        compare(net.edgeDetail, "");
        net.choose("C");
        compare(detailIcon.customIcon.toString(), picture);
        verify(reset.enabled);
        reset.clicked();
        compare(mock.lastCommand, "setDeviceIcon");
        compare(mock.lastArgs, {id: "C", source: ""});
        net.choose("D");
        compare(detailIcon.symbol, "device");
        verify(!reset.enabled);
        const picker = findChild(net, "deviceIconPicker");
        // 模拟文件对话框打开期间设备列表更新，导入仍指向打开时保存的编号。
        picker.deviceId = "B";
        picker.selectedFile = picture;
        picker.accepted();
        compare(mock.lastArgs, {id: "B", source: picture});
    }
    function test_storageKeepsDraft() {
        const chat = findChild(window.contentItem, "chatPage");
        chat.addFiles(["D:/test-profile/drafts/a.png"]);
        window.beginSettings("identity");
        const settings = findChild(window.contentItem, "settingsPage");
        const dialog = findChild(settings, "storageConfirm");
        dialog.ask("clearCache", "清理粘贴缓存", "确认");
        tryCompare(dialog, "opened", true);
        dialog.execute();
        compare(mock.lastCommand, "clearCache");
        compare(mock.lastArgs.keep, chat.draftFiles);
    }
}
