import QtQuick
import QtTest
import "../../ui/qml" as Desktop

TestCase {
    id: test
    name: "EndpointHistory"
    when: windowShown
    width: 320
    height: 280
    property var local: ({})
    property var lastArgs
    property string lastAction
    function cmd(action, args) {
        lastAction = action;
        lastArgs = args;
        if (action === "saveLocal")
            local = Object.assign({}, local, args);
        return true;
    }
    function say(message) { lastAction = "error"; }
    Desktop.EndpointCombo {
        id: box
        shell: test
        field: "networkHost"
        label: "IP"
        automaticLabel: "Auto"
        width: 220
    }
    function init() {
        local = {networkHost: "127.0.0.1", endpointHistory: {networkHost: ["127.0.0.1", "192.0.2.22"]}};
        lastAction = "";
    }
    function test_edit_and_history() {
        const editor = findChild(box, "networkHostInput");
        const action = findChild(box, "networkHostAcceptOrExpand");
        compare(editor.text, "127.0.0.1");
        editor.forceActiveFocus();
        editor.selectAll();
        for (const key of "192.0.2.9") keyClick(key);
        compare(action.symbol, "check");
        local = Object.assign({}, local, {actualPort: 50000});
        compare(editor.text, "192.0.2.9");
        keyClick(Qt.Key_Return);
        compare(lastArgs.networkHost, "192.0.2.9");
        compare(action.symbol, "chevronDown");
        action.clicked();
        const popup = findChild(box, "networkHostPopup");
        tryCompare(popup, "opened", true);
        let forget;
        tryVerify(() => !!(forget = findChild(popup.contentItem, "forget-networkHost-192.0.2.22")));
        forget.clicked();
        compare(lastAction, "removeEndpointChoice");
        compare(lastArgs.value, "192.0.2.22");
    }
}
