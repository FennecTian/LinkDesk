// NetworkPanel.qml · 设备网络图、三角矩阵和针对单个目标的路径设置。
// 设备和边来自后端快照。只有还在拼接的中间节点链留在本窗口。
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic
import QtQuick.Dialogs as Native

ColumnLayout {
    id: net
    objectName: "networkPanel"
    required property var shell
    // 切换到本机配置或直接邻居的通道卡时发出信号，由 SettingsPage 处理导航。
    signal openChannel(string id)
    signal openLocal
    // chosenId 标识当前设备；edgeDetail 保存最近选中的一对设备的连通证据，显示在图下。
    property string chosenId: ""
    property string edgeDetail: ""
    readonly property var local: shell.local
    // 设备选择框包含本机和已知设备。在线图只取 online 的设备，离线目标仍可从选择框查看。
    readonly property var self: (shell.snapshot.devices || []).find(d => d.id === local.id)
                                || {id: local.id, name: local.name || qsTr("本机"), online: true}
    readonly property var devices: (local.id ? [self] : []).concat(shell.networkPeers)
    readonly property var nodes: devices.filter(d => d.online)
    // 节点图使用重排后的在线设备，矩阵直接按 nodes 的索引排列。
    readonly property var graphNodes: matrix ? [] : arrangeNeighbors(nodes, edges)
    readonly property var edges: shell.snapshot.edges || []
    readonly property string target: chosenId || local.id || ""
    readonly property var device: devices.find(d => d.id === target) || ({})
    // 自动视图按在线节点数切换，10 台起显示矩阵。也可在下拉框中手动选择显示方式。
    readonly property bool matrix: view.currentIndex === 2 || (view.currentIndex === 0 && nodes.length >= 10)
    // preferred 按优先顺序保存多条中间节点链，requiredHops 是硬性要求。draftHops 只记录眼下正在拼的一条路径。
    property var preferred: []
    property var requiredHops: []
    property var draftHops: []
    property bool directOnly: false
    property bool dirty: false
    readonly property string savedRoute: JSON.stringify((shell.snapshot.routes || {})[target] || {})
    onSavedRouteChanged: applyRoute(JSON.parse(savedRoute))
    // 已撤销配对的在线设备仍可选中查看，但不再参加中继路径编辑。
    readonly property string availableIds: JSON.stringify(shell.networkPeers.map(peer => [peer.id, !peer.forgotten]))
    onAvailableIdsChanged: {
        const ids = new Map(JSON.parse(availableIds));
        if (chosenId && chosenId !== local.id && !ids.has(chosenId))
            loadRoute(local.id || "");
        else if (chosenId && ids.get(chosenId) === false && dirty)
            loadRoute(chosenId);
        else if (draftHops.some(id => !ids.get(id)))
            draftHops = draftHops.filter(id => ids.get(id));
    }
    spacing: 14

    Native.FileDialog {
        id: iconPicker
        objectName: "deviceIconPicker"
        // 系统文件选择框打开后在线列表仍可能更新，按打开时的设备编号保存图片。
        property string deviceId
        title: qsTr("选择设备图标")
        fileMode: Native.FileDialog.OpenFile
        nameFilters: [qsTr("图片文件 (*.png *.jpg *.jpeg *.bmp *.ico)")]
        onAccepted: net.shell.cmd("setDeviceIcon", {id: deviceId, source: selectedFile.toString()})
    }
    // 已生效的规则随时可以离开，尚未指定用途的节点链在切换目标前确认。
    function choose(id) {
        if (id === target) return;
        if (dirty) {
            pendingSelection.idToChoose = id;
            pendingSelection.open();
        } else
            loadRoute(id);
    }
    // 从当前范围的 routes 按设备编号读取规则。打开新目标时清空未加入规则列表的草稿和旧边详情。
    function loadRoute(id) {
        chosenId = id;
        edgeDetail = "";
        applyRoute((shell.snapshot.routes || {})[id] || {});
        draftHops = [];
        dirty = false;
    }
    function applyRoute(rule) {
        preferred = Array.from(rule.preferred || []);
        requiredHops = Array.from(rule.required || []);
        directOnly = !!rule.directOnly;
    }
    function saveRoute(paths, hops, direct) {
        const rule = {preferred: paths, required: hops, directOnly: direct};
        if (shell.cmd("saveRoute", Object.assign({id: target}, rule)) === false) return false;
        applyRoute(rule);
        return true;
    }
    // 界面补上本机和目标，再把路径中的每个编号换成名称。偏好列表本身只存中间设备。
    function pathName(hops) {
        return [local.id].concat(hops).concat([target]).map(id => shell.peerName(id)).join(" → ");
    }
    // 按两个端点查同一份边证据。调用者传入的行列顺序可以和后端记录的拨号方向不同。
    function edge(a, b) {
        return edges.find(e => e.from === a && e.to === b || e.from === b && e.to === a);
    }
    // 直接相邻的设备尽量沿圆周相邻排列。链和环无需借助随机布局即可顺序阅读。
    function arrangeNeighbors(vertices, links) {
        // 先按设备编号建立查找表和邻居表，只纳入两端都在当前在线图里的边。
        const byId = new Map(vertices.map(v => [v.id, v]));
        const neighbors = new Map(vertices.map(v => [v.id, []]));
        for (const link of links) {
            if (!byId.has(link.from) || !byId.has(link.to))
                continue;
            // 布局要把相邻设备放在一起，因此两端互列为邻居。实际拨号箭头仍由原始边记录决定。
            neighbors.get(link.from).push(link.to);
            neighbors.get(link.to).push(link.from);
        }
        // 栈从末尾弹出元素，先逆序排列邻居后，编号较小的邻居会先被访问。
        for (const ids of neighbors.values())
            ids.sort().reverse();
        // 从每个尚未遍历的连通部分依次深度优先遍历。seen 使环上的设备只占一个显示位置。
        const seen = new Set(), order = [];
        for (const vertex of vertices) {
            const pending = [vertex.id];
            while (pending.length) {
                const id = pending.pop();
                if (seen.has(id))
                    continue;
                seen.add(id);
                order.push(byId.get(id));
                for (const next of neighbors.get(id))
                    if (!seen.has(next))
                        pending.push(next);
            }
        }
        return order;
    }
    // 用户选择一条边或矩阵格时更新证据文字；没有直连证据时仍显示双方名称，便于核对所选格子。
    function inspect(a, b) {
        const e = edge(a, b), title = shell.peerName(a) + " ↔ " + shell.peerName(b);
        edgeDetail = title + "    " + (e ? (e.detail || (e.both ? qsTr("双向拨号已验证") : shell.peerName(e.from) + " → " + shell.peerName(e.to))) : qsTr("本轮无已验证的直接连接"));
    }
    // 移动偏好后立即保存新顺序。
    function reorder(i, d) {
        if (i + d < 0 || i + d >= preferred.length)
            return;
        const list = preferred.slice(), moved = list.splice(i, 1)[0];
        list.splice(i + d, 0, moved);
        saveRoute(list, requiredHops, directOnly);
    }
    // 图和设备详情分别使用一张可随宽度伸缩的卡片，卡片高度按内容计算。
    component Card: Rectangle {
        default property alias form: content.data
        Layout.fillWidth: true
        Layout.leftMargin: net.shell.narrow ? 10 : 24
        Layout.rightMargin: Layout.leftMargin
        implicitHeight: content.implicitHeight + 32
        radius: 12
        border.color: net.shell.theme.border
        color: net.shell.theme.surface
        ColumnLayout {
            id: content
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 16
            spacing: 9
        }
    }
    // 第一张卡片包含探测入口、本轮进度和图形视图。开始探测只发出 probe 命令，进度跟随后端快照。
    Card {
        RowLayout {
            Layout.fillWidth: true
            Label {
                text: qsTr("网络拓扑")
                font.pixelSize: net.shell.theme.px(18)
                font.weight: Font.DemiBold
                Layout.fillWidth: true
            }
            ActionButton {
                text: qsTr("开始探测")
                symbol: "network"
                primary: true
                onClicked: net.shell.cmd("probe", {})
            }
        }
        Label {
            text: net.shell.snapshot.probeStatus || qsTr("等待探测")
            textFormat: Text.PlainText
            color: net.shell.theme.muted
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
        // 自动视图旁的数量是当前在线设备数，包含本机。
        RowLayout {
            Label {
                Layout.fillWidth: true
                text: net.nodes.length + qsTr(" 台在线设备")
                font.weight: Font.DemiBold
            }
            FluentComboBox {
                id: view
                model: [qsTr("自动视图"), qsTr("节点图"), qsTr("三角矩阵")]
                Accessible.name: qsTr("拓扑显示方式")
            }
        }
        // 节点图分两层，下层 Canvas 画边和箭头，上层按钮负责显示、选择设备。
        Rectangle {
            id: graphFrame
            objectName: "nodeGraph"
            visible: !net.matrix
            Layout.fillWidth: true
            // 宽屏沿用 16:9；手机竖屏至少容纳常用布局的全部行，避免图内和页面同时纵向滚动。
            Layout.preferredHeight: Math.max(Math.round(width * 9 / 16), graph.minimumViewportHeight)
            radius: 10
            color: net.shell.theme.inset
            clip: true
            // 节点多或分屏过窄时扩展内部画布，保留可点击的节点和连线。
            Flickable {
                id: viewport
                objectName: "graphViewport"
                anchors.fill: parent
                contentWidth: graph.width
                contentHeight: graph.height
                interactive: contentWidth > width + .5 || contentHeight > height + .5
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}
                ScrollBar.horizontal: ScrollBar {}
                Item {
                    id: graph
                    readonly property int count: net.graphNodes.length
                    // 按视口宽度给四周留白，窄窗至少留 24 像素，宽窗最多留 36 像素。
                    readonly property real margin: Math.round(Math.max(24, Math.min(36, graphFrame.width * .045)))
                    // 两端各留 2 像素，双向箭头各占约 7 像素，中间仍有一段可辨认的线。
                    readonly property real nodeGap: 40
                    readonly property real nodeHeight: net.shell.theme.px(64)
                    readonly property int viewportRows: count <= 2 ? 1 : count <= 4 ? 2 : 3
                    readonly property real minimumViewportHeight: 2 * margin + viewportRows * nodeHeight + (viewportRows - 1) * nodeGap
                    readonly property real innerWidth: graphFrame.width - 2 * margin
                    // 四节点菱形需要三列空间。窄屏改为四角，沿周边保持同一邻接次序。
                    readonly property bool diamond: count === 4 && innerWidth >= 3 * net.shell.theme.px(100) + 2 * nodeGap
                    readonly property real nodeWidth: {
                        const maxWidth = net.shell.theme.px(174);
                        if (diamond)
                            return Math.min(maxWidth, (innerWidth - 2 * nodeGap) / 3);
                        const preferred = Math.max(net.shell.theme.px(100), Math.min(maxWidth, graphFrame.width * (count <= 4 ? .32 : .19)));
                        // 两列优先为连线留位，长名称在卡片内省略。再窄则允许横向滚动。
                        return count <= 1 ? preferred : Math.max(80, Math.min(preferred, (innerWidth - nodeGap) / 2));
                    }
                    // 五台以上沿椭圆排点。相邻点至少在一个方向上隔开一个节点和一条连线。
                    readonly property real density: count > 4 ? Math.SQRT2 / Math.sin(Math.PI / count) : 0
                    readonly property real horizontalSpan: count <= 1 ? 0 : diamond ? 2 : count <= 4 ? 1 : density
                    width: Math.max(graphFrame.width, 2 * margin + nodeWidth + (nodeWidth + nodeGap) * horizontalSpan)
                    height: Math.max(graphFrame.height, 2 * margin + nodeHeight + (nodeHeight + nodeGap) * density)
                    function point(i) {
                        if (count <= 1)
                            return Qt.point(width / 2, height / 2);
                        const left = margin + nodeWidth / 2, top = margin + nodeHeight / 2;
                        if (count === 2)
                            return Qt.point(i === 0 ? left : width - left, height / 2);
                        // 三角形底边放在画布下沿，斜线与横线都能留够长度。
                        if (count === 3)
                            return i === 0 ? Qt.point(width / 2, top) : Qt.point(i === 1 ? width - left : left, height - top);
                        if (count === 4 && !diamond)
                            return Qt.point(i === 0 || i === 3 ? left : width - left, i < 2 ? top : height - top);
                        // 椭圆超出窄屏时将本机排在左上，初始画面可同时看到本机与相邻设备。
                        const start = count > 4 && width > graphFrame.width ? -.75 * Math.PI : -Math.PI / 2;
                        const a = start + Math.PI * 2 * i / count;
                        const rx = width / 2 - left, ry = height / 2 - top;
                        return Qt.point(width / 2 + Math.cos(a) * rx, height / 2 + Math.sin(a) * ry);
                    }
                    Canvas {
                        id: lines
                        // 只绘制当前视口，强制节点图显示大量设备时也不分配整张滚动画布的纹理。
                        x: viewport.contentX
                        y: viewport.contentY
                        width: viewport.width
                        height: viewport.height
                        onXChanged: requestPaint()
                        onYChanged: requestPaint()
                        property var links: net.edges
                        property var vertices: net.graphNodes
                        property color lineColor: net.shell.theme.accent
                        property color warningColor: net.shell.theme.warning
                        onLineColorChanged: requestPaint()
                        onWarningColorChanged: requestPaint()
                        // 边、节点顺序或画布宽高变化时重新计算端点与连线。
                        onLinksChanged: requestPaint()
                        onVerticesChanged: requestPaint()
                        onWidthChanged: requestPaint()
                        onHeightChanged: requestPaint()
                        property real nodeWidth: graph.nodeWidth
                        property real nodeHeight: graph.nodeHeight
                        onNodeWidthChanged: requestPaint()
                        onNodeHeightChanged: requestPaint()
                        onPaint: {
                            const g = getContext("2d");
                            g.reset();
                            g.translate(-lines.x, -lines.y);
                            // 在给定端点沿线的角度画三角形箭头。需要双向标记时，反向箭头再转半圈。
                            function arrow(x, y, a) {
                                g.beginPath();
                                g.moveTo(x, y);
                                g.lineTo(x - 7 * Math.cos(a - .48), y - 7 * Math.sin(a - .48));
                                g.lineTo(x - 7 * Math.cos(a + .48), y - 7 * Math.sin(a + .48));
                                g.closePath();
                                g.fill();
                            }
                            // 只绘制当前图中两个不同的在线节点之间的边，旧快照中的端点可能已退出当前列表。
                            for (const e of links) {
                                const i = vertices.findIndex(d => d.id === e.from), j = vertices.findIndex(d => d.id === e.to);
                                if (i < 0 || j < 0 || i === j)
                                    continue;
                                // 用连线与节点矩形的交点计算起止位置，给箭头留少量空隙，避免箭头被按钮遮住。
                                const p = graph.point(i), q = graph.point(j), a = Math.atan2(q.y - p.y, q.x - p.x);
                                const dx = Math.cos(a), dy = Math.sin(a);
                                const margin = Math.min(nodeWidth / 2 / Math.max(.001, Math.abs(dx)), nodeHeight / 2 / Math.max(.001, Math.abs(dy))) + 2;
                                const x = p.x + dx * margin, y = p.y + dy * margin, xx = q.x - dx * margin, yy = q.y - dy * margin;
                                // 颜色编码拨号证据，线型编码保持、定期或按需策略。有双向证据才在两端都画箭头。
                                g.strokeStyle = e.both ? lines.lineColor : lines.warningColor;
                                g.fillStyle = g.strokeStyle;
                                g.lineWidth = 2;
                                if (g.setLineDash)
                                    g.setLineDash(e.style === "poll" ? [8, 5] : e.style === "demand" ? [2, 4] : []);
                                g.beginPath();
                                g.moveTo(x, y);
                                g.lineTo(xx, yy);
                                g.stroke();
                                arrow(xx, yy, a);
                                if (e.both)
                                    arrow(x, y, a + Math.PI);
                            }
                        }
                        // Canvas 中的线段各自没有点击控件，点击后逐条计算距离，选中 12 像素范围内最近的边。
                        TapHandler {
                            onTapped: function (point) {
                                let distance = 12, selected;
                                for (const e of net.edges) {
                                    const i = net.graphNodes.findIndex(d => d.id === e.from), j = net.graphNodes.findIndex(d => d.id === e.to);
                                    if (i < 0 || j < 0)
                                        continue;
                                    const a = graph.point(i), b = graph.point(j), dx = b.x - a.x, dy = b.y - a.y,
                                          x = point.position.x + lines.x - a.x, y = point.position.y + lines.y - a.y;
                                    // 将点击点投影到线段上，再把投影位置限制在两个端点之间，得到到有限线段的距离。
                                    const t = Math.max(0, Math.min(1, (x * dx + y * dy) / (dx * dx + dy * dy || 1)));
                                    const d = Math.hypot(x - t * dx, y - t * dy);
                                    if (d < distance) {
                                        distance = d;
                                        selected = e;
                                    }
                                }
                                if (selected)
                                    net.inspect(selected.from, selected.to);
                            }
                        }
                    }
                    // 节点用可聚焦的按钮承接鼠标和键盘选择。选中状态按设备编号匹配，和矩阵选择共用同一目标。
                    Repeater {
                        model: net.graphNodes
                        delegate: Button {
                            id: node
                            required property var modelData
                            required property int index
                            x: graph.point(index).x - width / 2
                            y: graph.point(index).y - height / 2
                            objectName: "graphNode-" + modelData.id
                            width: graph.nodeWidth
                            height: graph.nodeHeight
                            horizontalPadding: 7
                            verticalPadding: 4
                            hoverEnabled: true
                            text: modelData.name || modelData.id
                            Accessible.name: text
                            readonly property bool selected: net.target === modelData.id
                            readonly property color foreground: selected ? net.shell.theme.accentText : net.shell.theme.text
                            AppToolTip { text: node.text; visible: node.hovered && nodeCaption.truncated }
                            background: Rectangle {
                                radius: 9
                                color: node.selected ? net.shell.theme.accent : node.hovered ? net.shell.theme.hover : net.shell.theme.surface
                                border.color: node.visualFocus ? node.foreground : net.shell.theme.border
                                border.width: node.visualFocus ? 2 : 1
                            }
                            contentItem: ColumnLayout {
                                spacing: 2
                                DeviceIcon {
                                    objectName: "nodeIcon-" + node.modelData.id
                                    Layout.alignment: Qt.AlignHCenter
                                    Layout.preferredWidth: net.shell.theme.px(26)
                                    Layout.preferredHeight: Layout.preferredWidth
                                    platform: node.modelData.platform || "unknown"
                                    customIcon: node.modelData.customIcon || ""
                                    ink: node.selected ? node.foreground : net.shell.theme.accent
                                }
                                Text {
                                    id: nodeCaption
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    text: node.text
                                    textFormat: Text.PlainText
                                    horizontalAlignment: Text.AlignHCenter
                                    color: node.foreground
                                    font.pixelSize: net.shell.theme.px(12)
                                    elide: Text.ElideRight
                                }
                            }
                            onClicked: net.choose(modelData.id)
                        }
                    }
                }
            }
        }
        // 行列标题与矩阵共用滚动坐标，设备多于一屏时仍能对齐当前格子。
        Rectangle {
            id: matrixBoard
            objectName: "matrixBoard"
            visible: net.matrix
            Layout.fillWidth: true
            implicitHeight: Math.min(350, 44 + net.nodes.length * 36)
            radius: 8
            color: net.shell.theme.inset
            clip: true
            readonly property int headWidth: 84
            readonly property int headHeight: 40
            readonly property int cellWidth: 70
            readonly property int cellHeight: 36
            // 滚动区域代表完整的方阵，实际可见格子依据当前滚动偏移和窗口尺寸创建。
            Flickable {
                id: grid
                x: parent.headWidth
                y: parent.headHeight
                width: parent.width - x
                height: parent.height - y
                clip: true
                contentWidth: net.nodes.length * matrixBoard.cellWidth
                contentHeight: net.nodes.length * matrixBoard.cellHeight
                boundsBehavior: Flickable.StopAtBounds
                // 仅创建视口中的格子；滚动坐标决定对应的真实设备索引。
                readonly property int firstRow: Math.max(0, Math.floor(contentY / matrixBoard.cellHeight))
                readonly property int firstCol: Math.max(0, Math.floor(contentX / matrixBoard.cellWidth))
                readonly property int visibleRows: Math.max(0, Math.min(net.nodes.length - firstRow, Math.ceil(height / matrixBoard.cellHeight) + 1))
                readonly property int visibleCols: Math.max(0, Math.min(net.nodes.length - firstCol, Math.ceil(width / matrixBoard.cellWidth) + 1))
                ScrollBar.vertical: ScrollBar {}
                ScrollBar.horizontal: ScrollBar {}
                // 格子的委托索引只在当前可见区域内连续。换算成全局行列后才能找到正确的设备对。
                Repeater {
                    model: net.matrix ? grid.visibleRows * grid.visibleCols : 0
                    delegate: Button {
                        id: cell
                        required property int index
                        readonly property int row: grid.firstRow + Math.floor(index / Math.max(1, grid.visibleCols))
                        readonly property int col: grid.firstCol + index % Math.max(1, grid.visibleCols)
                        readonly property var record: net.nodes[row] && net.nodes[col] ? net.edge(net.nodes[row].id, net.nodes[col].id) : null
                        x: col * width
                        y: row * height
                        width: matrixBoard.cellWidth
                        height: matrixBoard.cellHeight
                        // 只开放上三角，避免同一对设备出现两次。单向箭头依据当前行设备在原始边中的位置取向。
                        enabled: col > row
                        text: col <= row ? "" : !record ? "·" : record.both ? "↔" : record.from === net.nodes[row].id ? "→" : "←"
                        contentItem: Text {
                            text: cell.text
                            color: cell.record ? cell.record.both ? net.shell.theme.accent : net.shell.theme.warning : net.shell.theme.muted
                            font.pixelSize: net.shell.theme.px(17)
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        background: Rectangle {
                            color: cell.col <= cell.row ? net.shell.theme.inset : net.shell.theme.surface
                            border.color: cell.visualFocus ? net.shell.theme.accent : net.shell.theme.border
                        }
                        Accessible.name: net.nodes[row] && net.nodes[col] ? net.nodes[row].name + qsTr(" 与 ") + net.nodes[col].name : ""
                        onClicked: net.inspect(net.nodes[row].id, net.nodes[col].id)
                    }
                }
            }
            // 列标题随内容水平移动，行标题随内容垂直移动，两者分别留在矩阵上沿和左侧。
            Item {
                x: matrixBoard.headWidth
                width: matrixBoard.width - x
                height: matrixBoard.headHeight
                clip: true
                Row {
                    x: -grid.contentX
                    Repeater {
                        model: net.matrix ? net.nodes : []
                        delegate: Button {
                            required property var modelData
                            text: modelData.name
                            width: matrixBoard.cellWidth
                            height: matrixBoard.headHeight
                            font.pixelSize: net.shell.theme.px(11)
                            onClicked: net.choose(modelData.id)
                        }
                    }
                }
            }
            Item {
                y: matrixBoard.headHeight
                width: matrixBoard.headWidth
                height: matrixBoard.height - y
                clip: true
                Column {
                    y: -grid.contentY
                    Repeater {
                        model: net.matrix ? net.nodes : []
                        delegate: Button {
                            required property var modelData
                            text: modelData.name
                            width: matrixBoard.headWidth
                            height: matrixBoard.cellHeight
                            font.pixelSize: net.shell.theme.px(11)
                            onClicked: net.choose(modelData.id)
                        }
                    }
                }
            }
        }
        // 最近选中的通道证据在图外显示；切换节点后由 loadRoute 清空。
        Label {
            visible: !!net.edgeDetail
            text: net.edgeDetail
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: net.shell.theme.muted
            font.pixelSize: net.shell.theme.px(12)
            text: qsTr("双向箭头表示两端均可拨入，单向箭头指向接入端。选择节点查看设备，选择连线查看通道。")
        }
        RefreshInterval {
            shell: net.shell
            field: "topologyRefreshSeconds"
            label: qsTr("定时探测间隔")
            choices: [0, 30, 60, 300, 900, 1800, 3600]
            fallback: 0
        }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: net.shell.theme.muted
            font.pixelSize: net.shell.theme.px(12)
            text: qsTr("定时探测会尝试连接按需通道，可能产生网络流量。")
        }
    }
    // 下半部分查看所选设备的身份和操作。下拉框列出全部已知设备，可选中当前离线的目标。
    Card {
        GridLayout {
            id: detailsHeading
            Layout.fillWidth: true
            columns: width >= net.shell.theme.px(360) ? 2 : 1
            Label {
                text: qsTr("设备详情")
                font.pixelSize: net.shell.theme.px(18)
                font.weight: Font.DemiBold
                Layout.fillWidth: true
            }
            FluentComboBox {
                objectName: "deviceSelector"
                model: net.devices
                textRole: "name"
                valueRole: "id"
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: net.shell.theme.px(326)
                Layout.maximumWidth: detailsHeading.columns === 1 ? Number.POSITIVE_INFINITY : Math.max(0, Math.min(detailsHeading.width * .67, net.shell.theme.px(430)))
                currentIndex: net.devices.findIndex(d => d.id === net.target)
                onActivated: net.choose(currentValue)
                Accessible.name: qsTr("选择设备")
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            DeviceIcon {
                objectName: "detailDeviceIcon"
                Layout.preferredWidth: net.shell.theme.px(38)
                Layout.preferredHeight: Layout.preferredWidth
                platform: net.device.platform || "unknown"
                customIcon: net.device.customIcon || ""
                ink: net.shell.theme.accent
            }
            Label {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                wrapMode: Text.WrapAnywhere
                textFormat: Text.PlainText
                text: (net.device.name || "") + "   " + net.target
                color: net.shell.theme.muted
            }
        }
        Flow {
            Layout.fillWidth: true
            spacing: 6
            ActionButton {
                objectName: "chooseDeviceIcon"
                text: qsTr("更换图标")
                symbol: "image"
                enabled: !!net.device.id
                onClicked: {
                    iconPicker.deviceId = net.target;
                    iconPicker.open();
                }
            }
            ActionButton {
                objectName: "resetDeviceIcon"
                text: qsTr("恢复平台图标")
                enabled: !!net.device.customIcon
                onClicked: net.shell.cmd("setDeviceIcon", {id: net.target, source: ""})
            }
            // 本机可进入配置，直接邻居可进入通道管理。其他设备在下方编辑路由。
            ActionButton {
                visible: net.target === net.local.id
                text: qsTr("编辑本机配置")
                onClicked: net.openLocal()
            }
            ActionButton {
                visible: !!net.device.direct
                text: qsTr("管理直接通道")
                onClicked: net.openChannel(net.target)
            }
        }
        Label {
            objectName: "pairAgainHint"
            Layout.fillWidth: true
            visible: !!net.device.forgotten
            wrapMode: Text.Wrap
            color: net.shell.theme.muted
            text: qsTr("本机已撤销与此设备的配对。请在“设备与通道”中重新配对后再收发文件。")
        }
        IndirectTrustAction {
            Layout.fillWidth: true
            visible: !!net.device.id && net.target !== net.local.id && !net.device.direct && !net.device.blocked && !net.device.forgotten
            shell: net.shell
            device: net.device
            buttonName: "networkTrustAction"
        }
        // 自动收件授权属于原始发送设备，与交换公钥分别设置。
        FluentSwitch {
            visible: net.target !== net.local.id && !net.device.forgotten
            enabled: net.device.trusted === true && !net.device.blocked
            text: qsTr("自动接收此来源的附件")
            checked: !!net.device.autoAccept
            onClicked: if (net.shell.cmd("setAutoAccept", {
                id: net.target,
                allow: checked
            }) === false) checked = Qt.binding(() => !!net.device.autoAccept)
        }
        ColumnLayout {
            Layout.fillWidth: true
            visible: !!net.target && net.target !== net.local.id && !net.device.forgotten
            spacing: 8
            Label {
                text: qsTr("本机发往此设备的路径")
                font.weight: Font.DemiBold
            }
            Label {
                visible: !net.preferred.length
                text: qsTr("当前按通道权限、限额和跳数自动选路。")
                color: net.shell.theme.muted
                Layout.fillWidth: true
                wrapMode: Text.Wrap
            }
            // 偏好列表从上到下排列。每一项可移动或移除，显示的序号只是顺序，实际关联使用设备编号。
            Repeater {
                model: net.preferred
                delegate: RowLayout {
                    id: routeRow
                    required property var modelData
                    required property int index
                    Layout.fillWidth: true
                    spacing: 2
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        textFormat: Text.PlainText
                        text: (routeRow.index + 1) + ". " + net.pathName(routeRow.modelData)
                    }
                    ActionButton {
                        text: "↑"
                        hint: qsTr("上移偏好")
                        enabled: routeRow.index > 0
                        onClicked: net.reorder(routeRow.index, -1)
                    }
                    ActionButton {
                        text: "↓"
                        hint: qsTr("下移偏好")
                        enabled: routeRow.index < net.preferred.length - 1
                        onClicked: net.reorder(routeRow.index, 1)
                    }
                    ActionButton {
                        symbol: "close"
                        hint: qsTr("移除偏好")
                        onClicked: net.saveRoute(net.preferred.filter((p, i) => i !== routeRow.index), net.requiredHops, net.directOnly)
                    }
                }
            }
            Label {
                text: qsTr("编辑路径")
                font.weight: Font.DemiBold
            }
            Label {
                text: net.pathName(net.draftHops)
                textFormat: Text.PlainText
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: net.shell.theme.muted
            }
            // 拼接新路径时依次添加中间设备。候选项排除目标和已经加入的设备，撤回只去掉最后一跳。
            RowLayout {
                Layout.fillWidth: true
                FluentComboBox {
                    id: via
                    Layout.fillWidth: true
                    textRole: "name"
                    valueRole: "id"
                    Accessible.name: qsTr("中间设备")
                    model: net.shell.peers.filter(d => d.id !== net.target && net.draftHops.indexOf(d.id) < 0)
                }
                ActionButton {
                    text: qsTr("加入一跳")
                    enabled: !!via.currentValue && net.draftHops.length < 4
                    onClicked: {
                        net.draftHops = net.draftHops.concat([via.currentValue]);
                        net.dirty = true;
                    }
                }
                ActionButton {
                    text: qsTr("撤回")
                    enabled: net.draftHops.length > 0
                    onClicked: {
                        net.draftHops = net.draftHops.slice(0, -1);
                        net.dirty = net.draftHops.length > 0;
                    }
                }
            }
            Flow {
                Layout.fillWidth: true
                spacing: 5
                // 加入偏好时复制当前中间节点链；空链表示直连。已有完全相同的链时跳过。
                ActionButton {
                    objectName: "preferDraftRoute"
                    text: qsTr("加入偏好")
                    onClicked: {
                        if (!net.preferred.some(p => JSON.stringify(p) === JSON.stringify(net.draftHops))) {
                            if (net.saveRoute(net.preferred.concat([net.draftHops.slice()]), net.requiredHops, net.directOnly))
                                net.dirty = false;
                        }
                    }
                }
                // 必经链是硬性约束。指定它时关闭仅直连；反过来开启仅直连也会清空必经链。
                ActionButton {
                    objectName: "requireDraftRoute"
                    text: qsTr("设为必经链")
                    enabled: net.draftHops.length > 0
                    onClicked: {
                        if (net.saveRoute(net.preferred, net.draftHops.slice(), false)) net.dirty = false;
                    }
                }
                ActionButton {
                    text: qsTr("移除必经链")
                    enabled: net.requiredHops.length > 0
                    onClicked: net.saveRoute(net.preferred, [], net.directOnly)
                }
            }
            Label {
                visible: net.requiredHops.length > 0
                text: qsTr("必须经  ") + net.shell.shownNames(net.requiredHops)
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            FluentSwitch {
                objectName: "routeDirectOnly"
                checked: net.directOnly
                text: qsTr("仅允许直连")
                onClicked: {
                    if (!net.saveRoute(net.preferred, checked ? [] : net.requiredHops, checked))
                        checked = Qt.binding(() => net.directOnly);
                }
            }
            // 手动重存当前规则。只有明确加入偏好或设为必经的链才参与路由。
            ActionButton {
                objectName: "saveRouteSettings"
                text: qsTr("保存路径规则")
                primary: true
                onClicked: net.saveRoute(net.preferred, net.requiredHops, net.directOnly)
            }
        }
    }
    // 确认切换时才载入另一台设备的规则；“继续编辑”只关闭提示，保留当前路由草稿。
    Sheet {
        id: pendingSelection
        objectName: "pendingRouteSelection"
        property string idToChoose: ""
        heading: qsTr("切换设备")
        contentItem: ColumnLayout {
            Label {
                text: qsTr("当前路径规则有未保存的修改。")
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                ActionButton {
                    text: qsTr("继续编辑")
                    onClicked: pendingSelection.close()
                }
                ActionButton {
                    text: qsTr("放弃修改并切换")
                    onClicked: {
                        net.loadRoute(pendingSelection.idToChoose);
                        pendingSelection.close();
                    }
                }
            }
        }
    }
}
