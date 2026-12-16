import QtQuick
import QtTest
import "../../ui/qml" as Ui

TestCase {
    id: test
    name: "Android"
    when: windowShown
    property var window
    QtObject {
        id: backend
        property var state: ({local: {id: "A", name: "手机", sidebarCollapsed: true},
                              devices: [{id: "B", name: "工作站"}], messages: []})
        property var androidDraft
        readonly property string licenseText: "MIT"
        property var actions
        property bool enqueueSucceeds: false
        signal notice(string text)
        signal attachmentFolderRequested(string directory, var files, int selected)
        function setDraft(update) {
            androidDraft = Object.assign({}, androidDraft, update);
        }
        function command(action, args) {
            actions.push({action: action, args: args});
            if (action === "listStorageFolders") {
                if (!androidDraft.storageAllowed) return false;
                const root = "/storage/emulated/0";
                if (!args.path) return {folders: [{name: "手机", path: root}]};
                if (args.path === root) return {path: root, parent: "", folders: [{name: "Download", path: root + "/Download"}]};
                return {path: args.path, parent: root, folders: []};
            }
            if (action === "editAndroidDraft") setDraft(args);
            if (action === "sendAndroidDraft" && enqueueSucceeds)
                setDraft({text: "", files: [], batches: [], items: []});
            return action === "sendAndroidDraft" ? enqueueSucceeds : true;
        }
    }
    Component {
        id: main
        Ui.Main {
            androidUi: true
            width: 390
            height: 780
            backend: testBackend
            property var testBackend
        }
    }
    function item(name) { return findChild(window.contentItem, name); }
    function init() {
        backend.actions = [];
        backend.enqueueSucceeds = false;
        backend.androidDraft = {text: "保留正文", groupId: "", recipients: ["B"], files: [],
                                batches: [], items: [], activation: ""};
        window = main.createObject(null, {testBackend: backend});
        verify(window);
        tryCompare(item("draft"), "text", "保留正文");
    }
    function cleanup() { window.destroy(); wait(15); }

    function test_incomingChannelOnPhone() {
        const previous = backend.state;
        try {
            const path = {channelId: "in", selected: true, incomingOnly: true, remoteHost: "", remotePort: 0};
            backend.state = Object.assign({}, previous, {channels: [{id: "B", name: "工作站", paths: [path]}]});
            window.width = 360;
            window.beginSettings("channels");
            const editor = findChild(item("settingsPage"), "channelEditor");
            const configure = item("configurePath-in");
            waitForRendering(configure);
            mouseClick(configure);
            tryCompare(editor, "opened", true);
            const mode = findChild(editor.contentItem, "channelIncomingOnly");
            const remote = findChild(editor.contentItem, "channelRemoteHost");
            const save = findChild(editor.contentItem, "saveChannelSettings");
            verify(mode.checked && !remote.enabled);
            mouseClick(mode, 18, mode.height / 2);
            verify(!mode.checked && remote.enabled);
            mouseClick(mode, 18, mode.height / 2);
            verify(mode.checked && !remote.enabled);
            verify(save.mapToItem(window.contentItem, save.width, 0).x <= window.width);
            mouseClick(save);
            tryCompare(editor, "opened", false);
            const request = backend.actions[backend.actions.length - 1];
            compare(request.action, "saveChannelPath");
            verify(request.args.incomingOnly && !request.args.policy.dial && request.args.policy.acceptDial);
        } finally {
            backend.state = previous;
        }
    }

    function test_proxyChannelOnPhone() {
        const previous = backend.state;
        try {
            const path = {channelId: "out", selected: true, remoteHost: "192.0.2.9", remotePort: 48320,
                          online: true, useSystemProxy: true, connectionMode: "socks5", proxyPort: 1080,
                          proxyHost: "long-host-for-testing-mobile-channel-line-wrapping.proxy.example"};
            backend.state = Object.assign({}, previous, {channels: [{id: "B", name: "工作站", online: true, paths: [path]}]});
            window.width = 360;
            window.beginSettings("channels");
            const status = item("pathStatus-out");
            waitForRendering(status);
            verify(status.text.includes("SOCKS5") && status.text.includes(path.proxyHost));
            verify(status.lineCount > 1 && status.contentWidth <= status.width + 1);
            const configure = item("configurePath-out");
            verify(configure.mapToItem(window.contentItem, configure.width, 0).x <= window.width);
            mouseClick(configure);
            const editor = findChild(item("settingsPage"), "channelEditor");
            tryCompare(editor, "opened", true);
            const proxy = findChild(editor.contentItem, "channelUseSystemProxy");
            verify(proxy.checked && proxy.enabled);
            mouseClick(proxy, 18, proxy.height / 2);
            verify(!proxy.checked);
            const request = backend.actions[backend.actions.length - 1];
            compare(request.action, "saveChannelPath");
            compare(request.args, {id: "B", channelId: "out", useSystemProxy: false});
            editor.close();
        } finally {
            backend.state = previous;
        }
    }

    function test_titleToggleAndBack() {
        const toggle = item("mobileSidebarToggle");
        const chat = item("chatPage");
        verify(window.drawerLayout);
        compare(toggle.width, 48);
        compare(toggle.height, 48);
        compare(toggle.Accessible.name, "打开侧栏");
        tryCompare(chat, "width", window.contentItem.width);
        mouseClick(toggle);
        tryCompare(window, "drawerOpen", true);
        compare(toggle.Accessible.name, "收起侧栏");
        mouseClick(toggle);
        tryCompare(window, "drawerOpen", false);
        compare(window.local.sidebarCollapsed, true);
        mouseClick(toggle);
        const mask = item("drawerScrim");
        mouseClick(mask, mask.width - 12, mask.height / 2);
        tryCompare(window, "drawerOpen", false);
        for (const key of ["identity", "channels", "network", "theme", "about"]) {
            window.beginSettings(key);
            verify(toggle.visible);
            mouseClick(toggle);
            compare(window.drawerOpen, true);
            verify(window.mobileBack());
            compare(window.page, "settings");
            compare(window.drawerOpen, false);
        }
        verify(window.mobileBack());
        compare(window.page, "chat");
        const target = item("recipient-B");
        mouseClick(toggle);
        wait(200);
        mouseClick(target);
        compare(window.recipients, ["B"]);
        compare(window.drawerOpen, false);
    }
    function test_rotateAndSplitScreen() {
        window.width = 1060;
        window.height = 640;
        tryCompare(window, "drawerLayout", false);
        const rail = item("sidebar");
        tryCompare(rail, "width", 60);
        window.filterIds = ["B"];
        window.beginSettings("theme");
        window.width = 640;
        tryCompare(window, "drawerLayout", true);
        const toggle = item("mobileSidebarToggle");
        mouseClick(toggle);
        wait(200);
        mouseClick(item("settingsNav-about"));
        tryCompare(window, "drawerOpen", false);
        compare(item("settingsPage").section, "about");
        window.width = 840;
        window.height = 480;
        tryCompare(window, "drawerLayout", false);
        tryCompare(rail, "width", 60);
        window.height = 479;
        tryCompare(window, "drawerLayout", true);
        compare(window.filterIds, ["B"]);
        compare(window.recipients, ["B"]);
        compare(item("draft").text, "保留正文");
        window.width = 900;
        window.height = 1000;
        verify(window.drawerLayout);
    }
    function test_privateInbox() {
        window.beginSettings("identity");
        verify(item("localInbox").readOnly);
        verify(!item("closeActionPreference").visible);
        verify(item("grantStorageAccess").visible);
        verify(!item("pickExternalInbox").visible);
        verify(!item("resetPrivateInbox").visible);
        verify(item("openInbox").visible && item("openInbox").enabled);
        verify(!backend.actions.some(a => a.action === "requestStoragePermission"));
        item("grantStorageAccess").clicked();
        compare(backend.actions.pop().action, "requestStoragePermission");
        backend.setDraft({storageLegacy: true});
        compare(item("grantStorageAccess").text, "授权访问存储");
    }
    function test_externalInbox() {
        const previous = backend.state;
        const internal = "/data/user/0/org.linkdesk.app/files/profile/Inbox";
        const directory = "/storage/emulated/0/Download/收件 #1";
        function setInbox(path) {
            backend.state = Object.assign({}, previous, {
                local: Object.assign({}, previous.local, {inbox: path, defaultInbox: internal})});
        }
        try {
            window.width = 320;
            window.height = 600;
            setInbox(internal);
            window.beginSettings("identity");
            backend.setDraft({storageAllowed: true});
            verify(!item("grantStorageAccess").visible);
            const pick = item("pickExternalInbox");
            verify(pick.visible && pick.enabled);
            pick.clicked();
            const dialog = findChild(window, "androidInboxPicker");
            tryCompare(dialog, "opened", true);
            const confirm = findChild(dialog.contentItem, "confirmStorageFolder");
            verify(!confirm.enabled);
            function enter(label) {
                const row = () => findChild(dialog.contentItem, "storageFolder-0");
                tryVerify(() => row() && row().text === label && row().height >= 48);
                mouseClick(row());
            }
            enter("手机");
            enter("Download");
            verify(window.mobileBack());
            compare(dialog.path, "/storage/emulated/0");
            enter("Download");
            compare(dialog.path, "/storage/emulated/0/Download");
            const child = findChild(dialog.contentItem, "storageChildName");
            child.text = "../bad";
            verify(waitForPolish(window));
            mouseClick(confirm);
            verify(dialog.visible && !!dialog.problem);
            verify(!backend.actions.some(a => a.action === "saveLocal" && a.args.inbox));
            child.text = "收件 #1";
            verify(waitForPolish(window));
            mouseClick(confirm);
            compare(backend.actions.pop(), {action: "saveLocal", args: {inbox: directory}});
            tryCompare(dialog, "visible", false);
            setInbox(directory);
            compare(item("localInbox").text, directory);
            verify(item("openInbox").visible && item("openInbox").enabled);
            item("openInbox").clicked();
            compare(backend.actions.pop().action, "openInbox");
            pick.clicked();
            tryCompare(dialog, "opened", true);
            backend.setDraft({storageAllowed: false});
            tryCompare(dialog, "visible", false);
            verify(!pick.visible && !item("openInbox").enabled);
            compare(item("localInbox").text, directory);
            verify(item("resetPrivateInbox").visible && item("grantStorageAccess").visible);
            item("resetPrivateInbox").clicked();
            compare(backend.actions.pop(), {action: "saveLocal", args: {inbox: internal}});
        } finally {
            backend.state = previous;
        }
    }
    function test_externalFolderFallback() {
        const root = "/storage/emulated/0/Download";
        const entry = {path: root + "/LinkDesk", name: "LinkDesk", isDirectory: true};
        backend.attachmentFolderRequested(root, [entry], -1);
        const dialog = findChild(window, "attachmentFolderDialog");
        tryCompare(dialog, "opened", true);
        tryVerify(() => findChild(dialog.contentItem, "folderFile-0") !== null);
        verify(!findChild(dialog.contentItem, "shareFile-0").visible);
        verify(waitForPolish(window));
        const first = findChild(dialog.contentItem, "folderFile-0");
        mouseClick(first);
        compare(backend.actions.pop(), {action: "openStorageFolder", args: {path: entry.path}});
    }
    function test_privateAttachmentFolder() {
        window.width = 320;
        const folder = "/data/user/0/org.linkdesk.app/files/profile/drafts";
        const files = Array.from({length: 12}, (_, i) => ({
            path: folder + "/附件 #" + i + ".txt", name: "附件 #" + i + ".txt", size: 400
        }));
        backend.attachmentFolderRequested(folder, files, 11);
        const dialog = findChild(window, "attachmentFolderDialog");
        tryCompare(dialog, "opened", true);
        compare(dialog.directory, folder);
        const list = findChild(dialog.contentItem, "folderFiles");
        tryCompare(list, "currentIndex", 11);
        tryVerify(() => list.currentItem && list.currentItem.y + list.currentItem.height <= list.contentY + list.height + 1);
        const share = findChild(list.currentItem, "shareFile-11");
        verify(share.width >= 48 && share.height >= 48);
        mouseClick(share);
        compare(backend.actions.pop(), {action: "shareAndroidFile", args: {path: files[11].path}});
        mouseClick(findChild(list.currentItem, "folderFile-11"));
        compare(backend.actions.pop(), {action: "openFile", args: {path: files[11].path}});
        verify(window.mobileBack());
        tryCompare(dialog, "visible", false);
        compare(window.page, "chat");
    }
    function test_longIncomingOfferAndPairActions() {
        const previous = backend.state;
        const longName = "long-attachment-name-".repeat(15) + ".pdf";
        window.width = 320;
        window.height = 620;
        try {
            backend.state = Object.assign({}, previous, {
                local: Object.assign({}, previous.local, {fontSize: 22}),
                requests: [{id: "pdf", peer: "B", name: longName, size: 8765432}]
            });
            const offers = item("incomingOffers");
            const reject = item("rejectOffer-pdf"), accept = item("acceptOffer-pdf");
            tryVerify(() => accept.height >= 48 && reject.height >= 48);
            for (const button of [reject, accept]) {
                verify(button.width >= 48);
                tryVerify(() => {
                    const origin = button.mapToItem(offers, 0, 0);
                    return origin.x >= 0 && origin.x + button.width <= offers.width + 1 &&
                           origin.y >= 0 && origin.y + button.height <= offers.height + 1;
                });
            }
            mouseClick(accept);
            const received = backend.actions.pop();
            compare(received.action, "accept");
            compare(received.args, {id: "pdf", peer: "B", allow: true});
            backend.state = Object.assign({}, backend.state, {
                pairRequests: [{id: "pair", peerId: "B", name: longName, fingerprint: "0123".repeat(16)}]
            });
            const dialog = findChild(window, "pairRequestPrompt");
            tryCompare(dialog, "opened", true);
            for (const id of ["rejectPair", "approvePair"]) {
                const button = findChild(dialog.contentItem, id);
                tryVerify(() => {
                    const origin = button.mapToItem(window.contentItem, 0, 0);
                    return button.width >= 48 && button.height >= 48 && origin.x >= 0 && origin.y >= 0 &&
                           origin.x + button.width <= window.contentItem.width + 1 &&
                           origin.y + button.height <= window.contentItem.height + 1;
                });
            }
        } finally {
            backend.state = previous;
        }
    }
    function test_shareUpdatesAndExplicitSubmission() {
        const chat = item("chatPage");
        const draft = item("draft");
        window.beginSettings("network");
        const file = {id: "item", batchId: "batch", name: "相册.jpg", state: "copying", bytes: 10, total: -1};
        backend.setDraft({text: "保留正文\n相册文字", batches: [{id: "batch", text: "相册文字"}],
                          items: [file], activation: "batch"});
        tryCompare(window, "page", "chat");
        compare(draft.text, "保留正文\n相册文字");
        const list = item("androidShareList");
        tryCompare(list, "count", 2);
        compare(item("sendButton").enabled, false);
        verify(!backend.actions.some(a => a.action === "sendAndroidDraft"));
        draft.text += "!";
        compare(backend.androidDraft.text, draft.text);
        window.beginSettings("theme");
        backend.setDraft({items: [Object.assign({}, file, {state: "failed", error: "读取失败"})]});
        compare(window.page, "settings");
        window.page = "chat";
        list.positionViewAtEnd();
        tryVerify(() => !!item("retryShare-item"));
        item("retryShare-item").clicked();
        compare(backend.actions.pop().action, "retryAndroidItem");
        item("removeShare-item").clicked();
        compare(backend.actions.pop().action, "removeAndroidItem");
        item("removeShare-batch").clicked();
        compare(backend.actions.pop().action, "cancelAndroidBatch");
        item("chooseAttachment").clicked();
        compare(backend.actions.pop().action, "pickAndroidFiles");
        const original = Qt.resolvedUrl("../../ui/assets/LinkDesk.svg").toString();
        backend.setDraft({items: [Object.assign({}, file, {state: "ready", mime: "image/svg+xml", path: original})]});
        const preview = item("sharePreview-item");
        tryCompare(preview, "status", Image.Ready);
        compare(preview.width, 48);
        compare(backend.androidDraft.items[0].path, original);
        tryCompare(item("sendButton"), "enabled", true);
        chat.send();
        compare(backend.actions.pop().action, "sendAndroidDraft");
        compare(draft.text, "保留正文\n相册文字!");
        compare(list.count, 2);
        backend.enqueueSucceeds = true;
        chat.send();
        compare(draft.text, "");
        compare(list.count, 0);
        compare(window.recipients, ["B"]);
    }
}
