import QtQuick
import QtQuick.Controls.Basic
import QtTest
import "../../ui/qml" as Desktop

TestCase {
    id: suite
    name: "MessageTile"
    when: windowShown
    property var window
    property var tile
    property var call
    property bool copySucceeds: true
    property int details: 0
    Component {
        id: component
        ApplicationWindow {
            visible: true
            width: 360
            height: 320
            property bool androidUi: false
            property alias theme: appearance
            Desktop.Appearance { id: appearance }
            Desktop.CopyFeedback { id: feedback }
            function peerName(id) { return id; }
            function bytes(size) { return String(size); }
            function localUrl(path) { return path ? "file:///" + path : ""; }
            function cmd(action, args) { suite.call = {action: action, args: args}; return suite.copySucceeds; }
            Desktop.MessageTile {
                objectName: "tile"
                width: parent.width
                shell: ApplicationWindow.window
                copyFeedback: feedback
                record: ({ id: "m1", sender: "me", outgoing: true, text: "正文", deliveries: [{code: "delivered", state: "已送达"}], time: "11-22 21:02" })
                onDetailsRequested: ++suite.details
            }
        }
    }
    function init() {
        window = createTemporaryObject(component, null);
        tile = findChild(window.contentItem, "tile");
        call = null;
        copySucceeds = true;
        details = 0;
        verify(waitForPolish(window));
    }
    function checkPosition(outgoing) {
        const bubble = findChild(tile, "bubble");
        const sender = findChild(tile, "senderLabel");
        const button = findChild(tile, "messageCopy");
        const status = findChild(tile, outgoing ? "deliveryStatus" : "receivedStatus");
        const time = findChild(tile, "timestamp");
        verify(status.visible);
        const headerY = sender.mapToItem(tile, 0, sender.height / 2).y;
        verify(button.y <= headerY && button.y + button.height >= headerY);
        verify(button.x >= 0 && button.x + button.width <= tile.width);
        verify(outgoing ? button.x + button.width < bubble.x : button.x > bubble.x + bubble.width);
        const afterSender = sender.mapToItem(status, sender.width, 0).x;
        verify(afterSender <= 0 && afterSender >= -6);
        verify(status.mapToItem(time, status.width, 0).x <= 0);
    }
    function checkFolder(parent, prefix, file) {
        const copy = findChild(parent, prefix + "Copy");
        const folder = findChild(parent, prefix + "Folder");
        verify(folder.visible && folder.enabled);
        compare(folder.symbol, "folder");
        compare(folder.Accessible.name, "打开所在文件夹 · " + file.name);
        if (window.androidUi) {
            verify(folder.width >= 48 && folder.height >= 48);
            verify(copy.width >= 48 && copy.height >= 48);
        }
        const pos = folder.mapToItem(tile, 0, 0);
        const above = copy.mapToItem(tile, 0, copy.height);
        compare(pos.x, above.x);
        verify(pos.y >= above.y);
        verify(pos.x >= 0 && pos.x + folder.width <= tile.width && pos.y + folder.height <= tile.height);
        mouseClick(folder);
        compare(call.action, "openContainingFolder");
        compare(call.args, {path: file.path});
    }
    function test_outgoing() {
        checkPosition(true);
        verify(!findChild(tile, "messageFolder").visible);
        mouseClick(findChild(tile, "messageCopy"));
        compare(call.action, "copy");
        compare(call.args.text, "正文");
        mouseClick(findChild(tile, "deliveryStatus"));
        compare(details, 1);
    }
    function test_incomingImage() {
        const image = {kind: "image", name: "截图.png", size: 92, ready: true, path: "D:/收件/截图.png"};
        tile.record = {outgoing: false, sender: "ExampleWinPC", time: "11-22 21:02", items: [image]};
        verify(waitForPolish(window));
        checkPosition(false);
        compare(findChild(tile, "receivedStatus").text, "已接收");
        const button = findChild(tile, "messageCopy");
        mouseClick(button);
        compare(call.action, "copyAttachments");
        compare(call.args.items, [{kind: "image", path: image.path}]);
        checkFolder(tile, "message", image);
        compare(button.symbol, "check");
        tile.record = {outgoing: false, sender: "ExampleWinPC", items: [{kind: "image", state: "ask", ready: false}]};
        compare(findChild(tile, "receivedStatus").text, "等待接收");
        verify(!button.enabled);
        verify(!findChild(tile, "messageFolder").enabled);
    }
    function test_localFileStatus() {
        const labels = {received: "已接收", renamed: "已重命名", deleted: "已删除",
                        modified: "已修改", unavailable: "暂不可用", removed: "已清理"};
        for (const [state, label] of Object.entries(labels)) {
            const ready = state === "received" || state === "renamed";
            const file = {id: "a", kind: "file", name: "a(1).txt", size: 32, state: state,
                          ready: ready, path: ready ? "D:/收件/a(1).txt" : ""};
            tile.record = {id: "m2", sender: "Laptop", outgoing: false, items: [file]};
            verify(waitForPolish(window));
            compare(findChild(tile, "receivedStatus").text, label);
            compare(findChild(tile, "messageCopy").enabled, ready);
            compare(findChild(tile, "messageFolder").enabled, ready);
        }
    }
    function test_incomingSaveFailure() {
        window.androidUi = true;
        window.width = 300;
        const failed = {id: "a", name: "录音.m4a", kind: "audio", size: 75182899, state: "rejected", declined: false,
                        reason: "收件目录不允许保存此文件，请检查存储权限或更换收件目录后重试"};
        const declined = {id: "b", name: "资料.pdf", kind: "file", size: 1024, state: "rejected",
                          declined: true, reason: "Recipient declined the attachment"};
        const update = (items, outgoing = false) => {
            tile.record = {id: "m4", sender: "Laptop", time: "12-16 10:23", outgoing: outgoing, items: items};
            verify(waitForPolish(window));
        };
        const reason = id => findChild(findChild(tile, "attachmentRow-" + id), "attachmentError");
        const status = findChild(tile, "receivedStatus");
        update([failed]);
        compare(status.text, "接收失败");
        const error = reason("a");
        verify(error.visible && error.contentWidth <= error.width + 1);
        compare(error.text, failed.reason);
        verify(error.mapToItem(tile, error.width, error.height).x <= tile.width);
        verify(error.mapToItem(tile, error.width, error.height).y <= tile.height);
        verify(!findChild(tile, "messageCopy").enabled && !findChild(tile, "messageFolder").enabled);
        // 缺少中文字体时占位字形较窄。用足够长的内容单独验证多行，不限定真实提示占几行。
        update([Object.assign({}, failed, {reason: failed.reason.repeat(3)})]);
        verify(reason("a").lineCount > 1 && reason("a").contentWidth <= reason("a").width + 1);
        update([declined, failed]);
        compare(status.text, "接收失败");
        verify(!reason("b").visible && reason("a").visible);
        update([declined]);
        compare(status.text, "已拒绝");
        verify(!reason("b").visible);
        update([Object.assign({}, failed, {reason: "<b>disk full</b>"})]);
        compare(reason("a").textFormat, Text.PlainText);
        update([Object.assign({}, failed, {state: "receiving"})]);
        compare(status.text, "接收中");
        verify(!reason("a").visible);
        update([failed], true);
        verify(!reason("a").visible);
    }
    function test_mobileFiles() {
        window.androidUi = true;
        window.width = 300;
        const first = {id: "a", kind: "file", name: "exampleItem.STL", path: "D:/模型 A/exampleItem.STL", size: 278528};
        const second = {id: "b", kind: "file", name: "很长的文件名".repeat(20) + ".txt", path: "D:/其他/B #2.txt", size: 12};
        tile.record = {id: "m3", outgoing: true, sender: "me", items: [first]};
        verify(waitForPolish(window));
        checkPosition(true);
        checkFolder(tile, "message", first);
        verify(!findChild(tile, "attachmentFolder").visible);
        mouseClick(findChild(tile, "fileLink"));
        compare(call.action, "openFile");
        compare(call.args, {path: first.path});
        tile.record = Object.assign({}, tile.record, {items: [first, second]});
        verify(waitForPolish(window));
        verify(!findChild(tile, "messageFolder").visible);
        for (const file of [first, second])
            checkFolder(findChild(tile, "attachmentRow-" + file.id), "attachment", file);
        mouseClick(findChild(tile, "messageCopy"));
        compare(call.action, "copyAttachments");
        compare(call.args.items.length, 2);
    }
    function test_mixedContent() {
        const file = {id: "f", kind: "file", path: "D:/收件/A #1.txt", name: "A #1.txt", ready: true, size: 200};
        tile.record = {id: "m2", outgoing: false, sender: "ExampleWinPC", time: "11-22 21:02", text: "完整正文", items: [file]};
        verify(waitForPolish(window));
        verify(!findChild(tile, "messageFolder").visible);
        checkFolder(tile, "attachment", file);
        mouseClick(findChild(tile, "attachmentCopy"));
        compare(call.action, "copyAttachments");
        compare(call.args.items, [{kind: "file", path: file.path}]);
        const main = findChild(tile, "messageCopy");
        compare(findChild(tile, "attachmentCopy").symbol, "check");
        compare(main.symbol, "copy");
        copySucceeds = false;
        mouseClick(main);
        compare(main.symbol, "copy");
        copySucceeds = true;
        mouseClick(main);
        compare(call.action, "copy");
        compare(call.args.text, "完整正文");
        compare(main.symbol, "check");
        const original = tile.record;
        tile.record = Object.assign({}, original, {id: "another-message"});
        compare(main.symbol, "copy");
        tile.record = Object.assign({}, original);
        compare(main.symbol, "check");
        wait(1100);
        compare(main.symbol, "check");
        mouseClick(main);
        tryCompare(findChild(tile, "attachmentCopy"), "symbol", "copy", 1600);
        compare(main.symbol, "check");
        tryCompare(main, "symbol", "copy", 1700);
    }
}
