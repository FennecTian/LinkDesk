import QtQuick
import QtTest
import "../../ui/qml" as Ui

TestCase {
    name: "NodeGraph"
    when: windowShown
    QtObject {
        id: mock
        property var state
        property var androidDraft: ({})
        readonly property string licenseText: "MIT"
        signal notice(string text)
        signal attachmentFolderRequested(string directory, var files, int selected)
        function command(action, args) {
            if (action === "editAndroidDraft")
                androidDraft = Object.assign({}, androidDraft, args);
            return true;
        }
    }
    Component {
        id: main
        Ui.Main {
            androidUi: true
            height: 780
            backend: mock
        }
    }
    function init() {
        mock.androidDraft = {};
    }
    function test_revokedDeviceRemainsVisible() {
        const neighbor = {id: "B", name: "Relay", online: true, direct: true, trusted: true};
        const removed = {id: "C", name: "Laptop", online: true, direct: false, trusted: false, forgotten: true};
        const paired = Object.assign({}, removed, {forgotten: false, trusted: true});
        mock.androidDraft = {recipients: ["B", "C"], groupId: "group"};
        mock.state = {
            local: {id: "A", name: "Phone"}, devices: [neighbor, paired],
            edges: [{from: "A", to: "B"}, {from: "B", to: "C"}]
        };
        const window = createTemporaryObject(main, null, {width: 360});
        window.beginSettings("channels");
        const page = findChild(window.contentItem, "settingsPage");
        page.remove(paired, null);
        const confirm = findChild(page, "confirmChannelDeletion");
        tryCompare(confirm, "opened", true);
        findChild(confirm.contentItem, "confirmDeviceOrChannelDeletion").clicked();
        tryCompare(confirm, "opened", false);
        compare(mock.androidDraft.recipients, ["B"]);
        compare(mock.androidDraft.groupId, "group");
        mock.state = Object.assign({}, mock.state, {devices: [neighbor, removed]});
        window.beginSettings("network");
        const panel = findChild(window.contentItem, "networkPanel");
        verify(waitForPolish(window));
        compare(panel.nodes.length, 3);
        compare(window.peers.map(d => d.id), ["B"]);
        mouseClick(findChild(panel, "graphNode-C"));
        compare(panel.target, "C");
        verify(findChild(panel, "pairAgainHint").visible);
        verify(!findChild(panel, "networkTrustAction").visible);
        verify(!findChild(panel, "saveRouteSettings").visible);
        panel.inspect("B", "C");
        verify(panel.edgeDetail.includes("Relay ↔ Laptop"));
        mock.state = Object.assign({}, mock.state, {devices: [neighbor], edges: [{from: "A", to: "B"}]});
        tryCompare(panel, "target", "A");
        compare(panel.nodes.length, 2);
    }
    function test_narrowGraph_data() {
        return [
            {tag: "pair", width: 320, count: 2, fontSize: 14},
            {tag: "triangle", width: 360, count: 3, fontSize: 14},
            {tag: "large-triangle", width: 320, count: 3, fontSize: 22},
            {tag: "four", width: 360, count: 4, fontSize: 14},
            {tag: "large-four", width: 320, count: 4, fontSize: 22},
            {tag: "five", width: 360, count: 5, fontSize: 14},
            {tag: "nine", width: 360, count: 9, fontSize: 14},
            {tag: "large-nine", width: 320, count: 9, fontSize: 22}
        ];
    }
    function test_narrowGraph(data) {
        const devices = [], edges = [];
        for (let i = 0; i < data.count; ++i) {
            const id = String(i);
            devices.push({id: id, name: "Device " + i, online: true});
            for (let j = 0; j < i; ++j)
                edges.push({from: String(j), to: id, both: j > 0, detail: j + "-" + id});
        }
        mock.state = {local: {id: "0", fontSize: data.fontSize}, devices: devices, edges: edges};
        const window = createTemporaryObject(main, null, {width: data.width});
        window.beginSettings("network");
        const panel = findChild(window.contentItem, "networkPanel");
        const viewport = findChild(panel, "graphViewport");
        verify(waitForPolish(window));
        verify(viewport.width <= data.width);
        if (data.count <= 4)
            compare(viewport.interactive, false, "常用布局无需在图内滚动");
        const nodes = devices.map(d => findChild(panel, "graphNode-" + d.id));
        const origin = nodes[0].mapToItem(viewport, 0, 0);
        verify(origin.x >= 0 && origin.x + nodes[0].width <= viewport.width &&
               origin.y >= 0 && origin.y + nodes[0].height <= viewport.height, "首屏完整显示本机");
        // 直接测量按钮边缘；扣除两端留白和双向箭头后仍应有可点击的线段。
        for (const edge of edges) {
            const a = nodes[edge.from], b = nodes[edge.to];
            const gap = Math.max(Math.abs(a.x - b.x) - a.width, Math.abs(a.y - b.y) - a.height);
            verify(gap >= 39.5, edge.detail + " gap = " + gap);
            if (data.count === 3) {
                const mid = a.mapToItem(viewport, (b.x - a.x + a.width) / 2, (b.y - a.y + a.height) / 2);
                mouseClick(viewport, mid.x, mid.y);
                verify(panel.edgeDetail.endsWith(edge.detail), edge.detail);
            }
        }
    }
}
