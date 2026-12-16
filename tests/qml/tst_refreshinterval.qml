import QtQuick
import QtTest
import "../../ui/qml" as Ui

TestCase {
    id: suite
    name: "RefreshInterval"
    when: windowShown
    property var window
    QtObject {
        id: backend
        property var state
        property var called
        property bool reject: false
        readonly property string licenseText: "MIT"
        readonly property var androidDraft: ({})
        signal notice(string message)
        signal attachmentFolderRequested(string directory, var files, int selected)
        function command(action, args) {
            called = {action: action, args: args};
            if (reject) return false;
            if (action === "saveLocal")
                state = Object.assign({}, state, {local: Object.assign({}, state.local, args)});
            return true;
        }
    }
    Component {
        id: app
        Ui.Main {
            androidUi: true
            width: 320
            height: 700
            property var mock
            backend: mock
        }
    }
    function item(name) { return findChild(window.contentItem, name); }
    function init() {
        backend.reject = false;
        backend.state = {local: {id: "self", name: "手机", fontSize: 22}, devices: [], messages: []};
        window = createTemporaryObject(app, null, {mock: backend});
        window.beginSettings("identity");
        verify(waitForPolish(window));
    }
    function checkChoice(field, initial, selected, value) {
        const box = item(field);
        verify(box.visible && box.height >= 48);
        const x = box.mapToItem(window.contentItem, 0, 0).x;
        verify(x >= 0 && x + box.width <= window.width, field + " x=" + x + " width=" + box.width);
        compare(box.currentText, initial);
        const index = box.model.indexOf(selected);
        verify(index >= 0);
        box.activated(index);
        compare(backend.called.action, "saveLocal");
        const args = {};
        args[field] = value;
        compare(backend.called.args, args);
        compare(box.currentText, selected);
    }
    function test_preferences() {
        checkChoice("statusRefreshMs", "200 毫秒", "500 毫秒", 500);
        checkChoice("inboxScanSeconds", "10 秒", "关闭", 0);
        item("inboxScanSecondsAction").clicked();
        compare(backend.called.action, "scanInbox");
        compare(window.noticeText, "已请求检查收件文件");
        window.beginSettings("network");
        verify(waitForPolish(window));
        checkChoice("topologyRefreshSeconds", "关闭", "5 分钟", 300);
    }
    function test_customAndRejectedValues() {
        const box = item("inboxScanSeconds");
        backend.state = Object.assign({}, backend.state, {local: Object.assign({}, backend.state.local, {inboxScanSeconds: 17})});
        compare(box.currentText, "17 秒");
        backend.reject = true;
        box.currentIndex = 0;
        box.activated(0);
        compare(backend.called.args, {inboxScanSeconds: 0});
        compare(box.currentText, "17 秒");
    }
}
