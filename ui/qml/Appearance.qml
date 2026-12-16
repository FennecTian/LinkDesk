// 当前窗口的颜色与字号。系统、手动模式和颜色偏好均来自可观察的属性，切换后已打开的页面也会更新。
import QtQuick

QtObject {
    property var preferences: ({})
    readonly property string mode: preferences.themeMode || "system"
    readonly property bool dark: mode === "dark" || (mode === "system" && Application.styleHints.colorScheme === Qt.ColorScheme.Dark)
    readonly property string family: preferences.fontFamily || (Qt.platform.os === "windows" ? "Microsoft YaHei UI" : Application.font.family)
    readonly property int baseSize: Math.max(12, Math.min(22, preferences.fontSize || 14))
    readonly property color window: dark ? "#202020" : "#f7f7f7"
    readonly property color chatCanvas: dark ? "#202020" : "#ffffff"
    readonly property color surface: dark ? "#303030" : "#ffffff"
    readonly property color inset: dark ? "#282828" : "#f5f5f5"
    readonly property color text: dark ? "#f4f4f4" : "#242424"
    readonly property color muted: dark ? "#c0c0c0" : "#595959"
    readonly property color border: dark ? "#545454" : "#d4d4d4"
    readonly property color danger: dark ? "#ffaaa2" : "#a13332"
    readonly property color warning: dark ? "#f3c487" : "#805923"
    readonly property color online: dark ? "#85c89a" : "#42815c"
    readonly property color offline: dark ? "#828b86" : "#7c8980"

    readonly property color chosen: preferences.accentColor || "#22674d"
    // 让大面积底色保留用户选的色相。侧栏稍浓，发送区稍淡，阅读区域保持中性。
    readonly property color sidebar: mix(chatCanvas, chosen, dark ? .12 : .105)
    readonly property color composer: mix(chatCanvas, chosen, dark ? .16 : .065)
    // 浅色主题的淡色、深色主题的暗色需要提高对比度，主题色也用于窄小图标和键盘焦点。
    readonly property color accent: readableAccent(chosen)
    readonly property color accentText: luminance(accent) > 0.179 ? "#080b09" : "#ffffff"
    readonly property color selected: mix(surface, accent, dark ? .22 : .14)
    readonly property color hover: mix(sidebar, text, dark ? .08 : .055)

    function px(designSize) { return Math.round(designSize * baseSize / 14); }
    function mix(a, b, amount) {
        return Qt.rgba(a.r + (b.r-a.r)*amount, a.g + (b.g-a.g)*amount, a.b + (b.b-a.b)*amount, 1);
    }
    function linear(c) { return c <= 0.04045 ? c/12.92 : Math.pow((c+.055)/1.055, 2.4); }
    function luminance(c) { return .2126*linear(c.r) + .7152*linear(c.g) + .0722*linear(c.b); }
    function readableAccent(c) {
        const end = dark ? Qt.rgba(1, 1, 1, 1) : Qt.rgba(0, 0, 0, 1);
        for (let step = 0; step <= 20; ++step) {
            const candidate = mix(c, end, step/20);
            const lum = luminance(candidate);
            // 导航选中态会在底色上叠一层主题色，校验这两者的对比度才能看清图标和标签。
            const base = luminance(mix(surface, candidate, dark ? .22 : .14));
            if ((Math.max(lum, base)+.05)/(Math.min(lum, base)+.05) >= 4.5)
                return candidate;
        }
        return end;
    }
}
