import QtQuick
import QtTest
import "../../ui/qml" as Desktop

TestCase {
    id: test
    name: "FluentComboBox"
    when: windowShown
    property var window
    QtObject {
        id: backend
        property var state
        signal notice(string text)
        function command(action, args) {
            if (action === "saveLocal")
                state = Object.assign({}, state, {local: Object.assign({}, state.local, args)});
            return true;
        }
    }
    Component { id: shell; Desktop.Main { backend: testBackend } }
    readonly property var testBackend: backend
    Component { id: menu; Desktop.FluentComboBox { width: 180; textRole: "name"; valueRole: "id" } }
    Component { id: endpoint; Desktop.EndpointCombo { width: 180; field: "networkHost"; label: "IP"; automaticLabel: "Auto" } }

    function init() {
        backend.state = {local: {id: "test", name: "LinkDesk"}, devices: [], messages: []};
        window = shell.createObject(null);
        verify(window);
        window.requestActivate();
        tryCompare(window, "active", true);
        window.beginSettings("theme");
        verify(waitForPolish(window));
    }
    function cleanup() {
        window.destroy();
        wait(10);
    }
    function readable(text, background) {
        const a = window.theme.luminance(text);
        const b = window.theme.luminance(background);
        const ratio = (Math.max(a, b) + 0.05) / (Math.min(a, b) + 0.05);
        verify(ratio >= 4.5, String(text) + " / " + String(background) + " = " + ratio.toFixed(2));
        return ratio;
    }
    function test_fontList_data() {
        return [{tag: "light", mode: "light", accent: "#f7d23a"},
                {tag: "dark", mode: "dark", accent: "#3b1073"}];
    }
    function test_fontList(data) {
        backend.command("saveLocal", {themeMode: data.mode, accentColor: data.accent});
        const box = findChild(window.contentItem, "themeFontFamily");
        verify(box);
        // offscreen 插件可能没有系统字体库。这时仍用长列表检查键盘滚动和对比度。
        if (box.count < 30)
            box.model = Array.from({length: 60}, (_, index) => "Family " + index);
        box.currentIndex = 2;
        box.forceActiveFocus(Qt.TabFocusReason);
        tryCompare(box, "activeFocus", true);
        readable(box.contentItem.color, box.background.color);
        keyClick(Qt.Key_Space);
        tryCompare(box.popup, "opened", true);
        const view = box.popup.contentItem;
        tryVerify(() => !!view.itemAtIndex(2));
        let chosen = view.itemAtIndex(2);
        verify(chosen.current);
        verify(chosen.Accessible.selected);
        compare(chosen.text, box.textAt(2));
        mouseMove(chosen, chosen.width / 2, chosen.height / 2);
        tryCompare(box, "highlightedIndex", 2);
        readable(chosen.contentItem.color, chosen.background.color);
        keyClick(Qt.Key_Down);
        tryCompare(box, "highlightedIndex", 3);
        compare(box.currentIndex, 2);
        readable(chosen.contentItem.color, chosen.background.color);
        let active = view.itemAtIndex(3);
        readable(active.contentItem.color, active.background.color);
        let hovered = view.itemAtIndex(4);
        mouseMove(hovered, hovered.width / 2, hovered.height / 2);
        tryCompare(hovered, "hovered", true);
        readable(hovered.contentItem.color, hovered.background.color);
        for (let index = 0; index < 25; ++index)
            keyClick(Qt.Key_Down);
        verify(box.highlightedIndex >= 25);
        tryVerify(() => view.contentY > 0);
        const next = box.highlightedIndex;
        keyClick(Qt.Key_Return);
        tryCompare(box.popup, "opened", false);
        compare(box.currentIndex, next);
        // 重新打开停在列表后段的选择时，应直接看见当前行。
        const distantIndex = Math.floor(box.count * .75);
        box.currentIndex = distantIndex;
        mouseMove(window.contentItem, 8, 8);
        keyClick(Qt.Key_Space);
        tryCompare(box.popup, "opened", true);
        tryVerify(() => {
            const item = view.itemAtIndex(distantIndex);
            if (!item) return false;
            const top = item.mapToItem(view, 0, 0).y;
            return top >= -1 && top + item.height <= view.height + 1;
        });
        keyClick(Qt.Key_Escape);
        tryCompare(box.popup, "opened", false);
        compare(box.currentIndex, distantIndex);
        box.enabled = false;
        readable(box.contentItem.color, box.background.color);
    }
    function test_roundedMenuAtWindowEdges() {
        const box = createTemporaryObject(menu, window.contentItem, {
            x: 150, y: window.contentItem.height - 45,
            model: [{name: "First", id: "a"}, {name: "Second", id: "b"}]
        });
        mouseClick(box);
        tryCompare(box.popup, "opened", true);
        const frame = box.popup.background;
        const view = box.popup.contentItem;
        verify(waitForPolish(window));
        const top = frame.mapToItem(window.contentItem, 0, 0).y;
        verify(top >= 0 && top + frame.height <= box.y + 1, "The menu fits above the control");
        verify(frame.radius > frame.border.width && view.clip);
        const inset = view.mapToItem(frame, 0, 0);
        verify(inset.x >= box.popup.padding && inset.y >= box.popup.padding);
        verify(frame.width - view.width - inset.x >= box.popup.padding);
        verify(frame.height - view.height - inset.y >= box.popup.padding);
        const first = view.itemAtIndex(0);
        const last = view.itemAtIndex(1);
        verify(first.background.radius > first.background.border.width);
        compare(last.background.radius, first.background.radius);
        mouseMove(first, first.width / 2, first.height / 2);
        tryCompare(first, "highlighted", true);
        verify(first.background.border.width > 0);
        keyClick(Qt.Key_Escape);
        tryCompare(box.popup, "opened", false);
        compare(box.currentValue, "a");
        box.y = 3;
        mouseClick(box);
        tryCompare(box.popup, "opened", true);
        verify(frame.mapToItem(window.contentItem, 0, 0).y >= box.y + box.height - 1);
        mouseClick(window.contentItem, window.contentItem.width - 8, window.contentItem.height - 8);
        tryCompare(box.popup, "opened", false);
        compare(box.currentValue, "a");
    }
    function test_deviceRolesAndMouse() {
        const devices = [{name: "<PC & NAS>", id: "a"}, {name: "Storage", id: "b"}];
        const box = createTemporaryObject(menu, window.contentItem, {model: devices});
        box.popup.open();
        tryCompare(box.popup, "opened", true);
        const first = box.popup.contentItem.itemAtIndex(0);
        compare(first.text, devices[0].name);
        compare(first.contentItem.textFormat, Text.PlainText);
        const second = box.popup.contentItem.itemAtIndex(1);
        mouseClick(second, second.width / 2, second.height / 2);
        tryCompare(box.popup, "opened", false);
        compare(box.currentValue, "b");
        compare(box.currentText, "Storage");
    }
    function test_endpointPopupUsesWindowTheme() {
        const ips = ["127.0.0.1", "192.0.2.22"];
        backend.command("saveLocal", {networkHost: ips[0], endpointHistory: {networkHost: ips}});
        const box = createTemporaryObject(endpoint, window.contentItem, {shell: window, x: 210, y: 10});
        box.openChoices();
        const popup = findChild(box, "networkHostPopup");
        tryCompare(popup, "opened", true);
        const rows = popup.contentItem;
        tryVerify(() => rows.itemAtIndex(2) !== null);
        const selected = rows.itemAtIndex(1);
        const regular = rows.itemAtIndex(2);
        const remove = findChild(selected, "forget-networkHost-" + ips[0]);
        verify(selected.current && selected.highlighted && selected.Accessible.selected);
        for (const mode of ["dark", "light"]) {
            backend.command("saveLocal", {themeMode: mode, accentColor: "#ffa6dc"});
            compare(popup.background.color, window.theme.surface);
            compare(selected.background.color, window.theme.accent);
            compare(selected.contentItem.color, window.theme.accentText);
            compare(regular.contentItem.color, window.theme.text);
            readable(selected.contentItem.color, selected.background.color);
            readable(regular.contentItem.color, regular.background.color);
            readable(remove.ink, selected.background.color);
        }
        keyClick(Qt.Key_Down);
        tryVerify(() => regular.highlighted && selected.current);
        keyClick(Qt.Key_Return);
        tryCompare(popup, "opened", false);
        compare(window.local.networkHost, ips[1]);
    }
    function test_fontSizeEditor() {
        const spin = findChild(window.contentItem, "themeFontSize");
        compare(spin.value, 14);
        mouseClick(spin.up.indicator);
        tryCompare(spin, "value", 15);
        mouseClick(spin.down.indicator);
        tryCompare(spin, "value", 14);
        spin.forceActiveFocus(Qt.TabFocusReason);
        tryCompare(spin, "activeFocus", true);
        keyClick(Qt.Key_Up);
        tryCompare(spin, "value", 15);
        spin.contentItem.selectAll();
        keyClick("1");
        keyClick("8");
        keyClick(Qt.Key_Return);
        tryCompare(spin, "value", 18);
        compare(backend.state.local.fontSize, 18);
    }
}
