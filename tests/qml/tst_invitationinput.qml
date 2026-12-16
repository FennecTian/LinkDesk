import QtQuick
import QtTest
import "../../ui/qml" as Desktop

TestCase {
    name: "InvitationInput"
    when: windowShown
    QtObject {
        id: profile
        property var state: ({local: {id: "local", fontSize: 22}, devices: [], messages: []})
        signal notice(string text)
        function command(action, args) { return true; }
    }
    Component { id: shell; Desktop.Main { backend: profile; width: 520; height: 650 } }
    Component { id: groupEditor; Desktop.GroupEditor {} }

    function openImport(window) {
        window.beginSettings("channels");
        findChild(window.contentItem, "addDevice").clicked();
        const dialog = findChild(findChild(window.contentItem, "settingsPage"), "addDeviceDialog");
        tryCompare(dialog, "opened", true);
        findChild(dialog.contentItem, "addDeviceMethod").currentIndex = 1;
        verify(waitForPolish(window));
        return dialog;
    }

    function test_inputStates_data() {
        const rows = [];
        for (const mode of ["light", "dark"])
            for (const kind of ["sheet", "pairCard", "themeFontSize"])
                rows.push({tag: mode + "-" + kind, mode: mode, kind: kind});
        return rows;
    }

    // 鼠标控制填色，键盘焦点控制底边。先检查绘制项，再在一比一像素下核对最终截图。
    function checkPaint(control, fill, line, focused) {
        const frame = control.background;
        const strip = frame.children[0];
        compare(frame.color.toString(), fill.toString());
        compare(frame.focused, focused);
        compare(strip.height, focused ? 2 : 1);
        compare(strip.children[0].color.toString(), line.toString());
        const scene = control.Window.window.contentItem;
        // Qt Test 的离屏截图按逻辑窗口大小裁剪物理像素，非 100% 显示缩放下不作逐像素比较。
        if (scene.Screen.devicePixelRatio !== 1)
            return;
        const image = grabImage(scene);
        const position = control.mapToItem(scene, control.width / 2, 0);
        const x = Math.floor(position.x);
        const row = y => Math.round(position.y) + Math.floor(y);
        // 截图采用 8 位通道；暗色主题修正亮度后可能得到精度更高的 QColor。
        const pixel = y => image.pixel(x, row(y)).toString();
        compare(pixel(4), fill.toString());
        compare(pixel(control.height - 0.5), line.toString());
        if (focused)
            compare(pixel(control.height - 1.5), line.toString());
        compare(pixel(control.height - (focused ? 2.5 : 1.5)), fill.toString());
    }

    function test_inputStates(data) {
        profile.state = {local: {id: "local", fontSize: 22, themeMode: data.mode, accentColor: "#a32e80"},
                         devices: [], messages: []};
        const window = createTemporaryObject(shell, null);
        window.requestActivate();
        tryCompare(window, "active", true);
        let editor;
        let hostColor = window.theme.surface;
        if (data.kind === "sheet") {
            const dialog = createTemporaryObject(groupEditor, window.contentItem, {shell: window});
            dialog.edit(null);
            tryCompare(dialog, "opened", true);
            editor = window.activeFocusItem;
            verify(editor instanceof Desktop.FluentTextField);
            hostColor = dialog.background.color;
        } else if (data.kind === "pairCard") {
            const dialog = openImport(window);
            editor = findChild(dialog.contentItem, "pairCard");
            verify(editor);
            hostColor = dialog.background.color;
        } else {
            window.beginSettings("theme");
            editor = findChild(window.contentItem, data.kind);
            verify(editor);
            verify(waitForPolish(window));
            const page = findChild(window.contentItem, "settingsScroll").contentItem;
            page.contentY = Math.max(0, editor.mapToItem(page.contentItem, 0, 0).y - page.height / 2);
        }
        verify(waitForPolish(window));
        const mouseAway = () => mouseMove(window.contentItem, 4, 4);
        mouseAway();
        editor.focus = false;
        tryCompare(editor, "activeFocus", false);
        tryCompare(editor, "hovered", false);
        checkPaint(editor, hostColor, editor.palette.placeholderText, false);
        mouseMove(editor, editor.width / 2, editor.height / 2);
        tryCompare(editor, "hovered", true);
        checkPaint(editor, window.theme.inset, editor.palette.placeholderText, false);
        mouseClick(editor, editor.width / 2, editor.height / 2);
        tryCompare(editor, "activeFocus", true);
        checkPaint(editor, window.theme.inset, window.theme.accent, true);
        mouseAway();
        tryCompare(editor, "hovered", false);
        checkPaint(editor, hostColor, window.theme.accent, true);
        if (data.kind === "sheet") {
            editor.readOnly = true;
            mouseMove(editor, editor.width / 2, editor.height / 2);
            checkPaint(editor, editor.palette.window, window.theme.accent, true);
            editor.enabled = false;
            checkPaint(editor, editor.palette.window, editor.palette.mid, false);
            compare(editor.color, editor.palette.placeholderText);
        }
        if (data.kind === "themeFontSize") {
            keyClick(Qt.Key_Tab);
            tryCompare(editor, "activeFocus", false);
            keyClick(Qt.Key_Backtab);
            tryCompare(editor, "activeFocus", true);
            checkPaint(editor, hostColor, window.theme.accent, true);
        }
    }

    function test_longCardScrollsInsideField() {
        const window = createTemporaryObject(shell, null);
        verify(window);
        const dialog = openImport(window);
        const editor = findChild(dialog.contentItem, "pairCard");
        const viewport = findChild(dialog.contentItem, "pairCardViewport");
        const pageScroll = findChild(dialog.contentItem, "addDeviceScroll");
        verify(editor && viewport && pageScroll);
        verify(waitForPolish(window));
        const width = viewport.width;
        const height = viewport.height;
        const pageHeight = pageScroll.contentHeight;
        verify(width > 0 && height > 0);

        // 一段无空格的编码和带换行的卡片都应完整留在编辑框里，整页高度不随粘贴量增长。
        const token = "0123456789abcdef";
        for (const card of [token.repeat(750), (token + "\n").repeat(600)]) {
            editor.text = card;
            editor.cursorPosition = 0;
            editor.forceActiveFocus();
            editor.cursorPosition = editor.length;
            tryVerify(() => viewport.contentItem.contentY > 0);
            verify(viewport.contentItem.contentHeight > height * 2);
            verify(viewport.contentItem.contentWidth <= width + 1);
            compare(viewport.width, width);
            compare(viewport.height, height);
            compare(pageScroll.contentHeight, pageHeight);
            compare(editor.text, card);
            editor.cursorPosition = 0;
            tryVerify(() => viewport.contentItem.contentY < 1);
        }
    }
}
