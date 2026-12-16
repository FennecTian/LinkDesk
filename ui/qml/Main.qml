// Main.qml · 桌面主窗口。
// 程序从这里加载会话页和设置页。C++ 注册的 AppController 名为 app，窗口将自己作为 shell 传给子页面。
// 窗口保存下一条消息的收件人、历史记录的过滤条件和当前页；设备、通道和投递结果从后端快照读取。
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

ApplicationWindow {
    id: win
    // 运行时绑定 app，界面测试可注入提供相同 state、command、notice 接口的对象。
    property var backend: app
    readonly property var snapshot: backend.workspaceState ?? backend.state
    readonly property var history: backend.state.messages || []
    // 探测图仍可包含本机已撤销配对的设备。收件人、设备组合和中继候选不再列出这些设备。
    readonly property var local: snapshot.local || ({})
    readonly property var networkPeers: (snapshot.devices || []).filter(d => d.id !== local.id)
    readonly property var peers: networkPeers.filter(d => !d.forgotten)
    readonly property var groups: snapshot.groups || []
    // 两种请求都需要逐条核对公钥。保留原请求编号，用独立命令答复终端信任或直接配对。
    readonly property var approvalRequests: (snapshot.pairRequests || []).concat(
        (snapshot.indirectTrustRequests || []).map(r => Object.assign({}, r, {id: r.requestId, method: "indirect"})))
    // 切换 page 只调整哪一页可见。groupId 和 recipients 描述下一次发件，filterIds 单独决定时间线显示哪些记录。
    property string page: "chat"
    property string groupId: ""
    property var recipients: []
    property var filterIds: []
    property string noticeText: ""
    property bool trayAvailable: false
    property bool androidUi: Qt.platform.os === "android"
    // 输入法可以缩短页面。导航使用最近一次无键盘的窗口高度，旋转和分屏仍按当前窗口判定。
    property real unobstructedHeight: height
    onHeightChanged: if (!Qt.inputMethod.visible && !Qt.inputMethod.animating) unobstructedHeight = height
    readonly property real navigationHeight: Qt.inputMethod.visible ? unobstructedHeight : height
    readonly property bool drawerLayout: androidUi && (width <= navigationHeight || width < 840 || navigationHeight < 480)
    property bool drawerOpen: false
    onDrawerLayoutChanged: drawerOpen = false
    // 抽屉开合仅改变本次窗口状态；不用桌面的侧栏宽度和折叠配置写入资料。
    function setDrawer(open) {
        drawerOpen = drawerLayout && open;
        if (drawerOpen)
            Qt.inputMethod.hide();
        else if (drawerLayout)
            mobileToggle.forceActiveFocus();
    }
    function mobileBack() {
        if (attachmentFolder.visible)
            attachmentFolder.close();
        else if (settings.storageBack())
            return true;
        else if (drawerOpen)
            setDrawer(false);
        else if (page === "settings")
            page = "chat";
        else
            return false;
        return true;
    }
    Shortcut {
        sequence: Qt.Key_Back
        enabled: win.drawerOpen && !Qt.inputMethod.visible
        onActivated: win.mobileBack()
    }
    Shortcut {
        sequence: Qt.Key_Escape
        enabled: win.drawerOpen
        onActivated: win.setDrawer(false)
    }
    function finishClose(action) {
        if (action === "tray" && trayAvailable)
            hide();
        else
            cmd("quitApplication");
    }
    onClosing: event => {
        if (androidUi) {
            event.accepted = !mobileBack();
            return;
        }
        event.accepted = false;
        const preference = cmd("desktopSettings")?.closeAction || "ask";
        if (preference === "quit" || (preference === "tray" && trayAvailable))
            // Windows 会在此次关闭事件被拒绝后恢复原窗口状态，等事件返回再隐藏窗口。
            Qt.callLater(finishClose, preference);
        else if (!closePrompt.visible)
            closePrompt.open();
    }
    // 窗口窄于 820 像素时收起侧栏文字。各页面从 shell.narrow 读取同一判断。
    readonly property bool narrow: width < 820
    readonly property alias theme: appearance
    Appearance {
        id: appearance
        preferences: win.local
    }
    readonly property int headerHeight: Math.max(64, appearance.px(48))
    readonly property int collapsedWidth: 60
    readonly property int minSidebarWidth: 176
    readonly property int maxSidebarWidth: Math.max(minSidebarWidth, Math.min(400, width - 360))
    readonly property real storedWidth: Number(local.sidebarWidth || 244)
    readonly property bool storedCollapse: local.sidebarCollapsed === true
    property real expandedWidth: storedWidth
    property bool manualCollapse: storedCollapse
    property bool expandedInNarrowWindow: false
    readonly property bool sidebarCollapsed: !drawerLayout && (manualCollapse || (narrow && !expandedInNarrowWindow))
    onStoredWidthChanged: if (!separator || !separator.pressed) expandedWidth = storedWidth
    onStoredCollapseChanged: if (!separator || !separator.pressed) manualCollapse = storedCollapse
    onNarrowChanged: expandedInNarrowWindow = false
    width: 1100
    height: 756
    minimumWidth: androidUi ? 0 : 520
    minimumHeight: androidUi ? 0 : 560
    visible: true
    // 窗口标题包含当前设备名称，同时打开多个设备资料时可以区分各自的窗口。
    title: (local.name || qsTr("本机")) + qsTr(" · 文件互传")
    color: appearance.window
    font.family: appearance.family
    font.pixelSize: appearance.baseSize
    palette.window: appearance.window
    palette.windowText: appearance.text
    palette.text: appearance.text
    palette.brightText: appearance.accentText
    palette.placeholderText: appearance.muted
    palette.buttonText: appearance.text
    palette.highlight: appearance.accent
    palette.highlightedText: appearance.accentText
    palette.accent: appearance.accent
    palette.base: appearance.surface
    palette.alternateBase: appearance.inset
    palette.button: appearance.surface
    palette.light: appearance.surface
    palette.midlight: appearance.hover
    palette.mid: appearance.border
    palette.dark: appearance.muted
    palette.shadow: Qt.rgba(0, 0, 0, 0.25)
    palette.link: appearance.accent
    palette.linkVisited: appearance.accent
    palette.toolTipBase: appearance.surface
    palette.toolTipText: appearance.text
    palette.disabled.text: appearance.muted
    palette.disabled.windowText: appearance.muted
    palette.disabled.buttonText: appearance.muted

    function setSidebarCollapsed(collapse) {
        manualCollapse = collapse;
        expandedInNarrowWindow = narrow && !collapse;
    }
    function saveSidebar() {
        cmd("saveLocal", {sidebarWidth: Math.round(expandedWidth), sidebarCollapsed: manualCollapse});
    }
    function toggleSidebar() {
        setSidebarCollapsed(!sidebarCollapsed);
        saveSidebar();
    }
    function resizeSidebar(newWidth) {
        if (newWidth < 140) {
            setSidebarCollapsed(true);
        } else if (!sidebarCollapsed || newWidth >= minSidebarWidth) {
            setSidebarCollapsed(false);
            expandedWidth = Math.max(minSidebarWidth, Math.min(maxSidebarWidth, newWidth));
        }
    }

    // 子页面用 cmd 提交命令和参数。原样返回 command 的结果，调用方据此决定是否清空草稿或关闭弹窗。
    function cmd(action, args) {
        return backend.command(action, args || {});
    }
    // 通道卡片和设置弹窗共用后端的测速判定。旧快照没有专用标志时，按端点和该通道的连接状态判断。
    function incomingPath(path) {
        return path.incomingOnly ?? !path.remoteHost;
    }
    function canMeasurePath(path) {
        return path.canMeasure ?? (incomingPath(path) ? !!path.online : !!path.remoteHost);
    }
    // 同一个临时提示区也接收页面内的输入提示。连续提示会重启倒计时，让最新消息有完整的阅读时间。
    function say(message) {
        noticeText = message;
        noticeTimer.restart();
    }
    // 按稳定编号查显示名。本机名称来自 local，旧记录若找不到对应设备就显示编号。
    function peerName(id) {
        if (id === local.id)
            return local.name || qsTr("本机");
        const d = networkPeers.find(element => element.id === id);
        return d ? d.name || d.id : String(id || "");
    }
    // 复制点击侧栏时的成员名单，避免后续编辑组合时直接改到当前数组。
    function choose(ids, group) {
        recipients = Array.from(ids);
        groupId = group || "";
        if (androidUi)
            cmd("editAndroidDraft", {recipients: recipients, groupId: groupId});
        if (drawerOpen) setDrawer(false);
    }
    // 将设备编号逐一换成名称，供过滤标签、收件人摘要和路径说明使用。
    function shownNames(ids) {
        return ids.map(id => peerName(id)).join("、");
    }
    // 用于勾选设备或白名单成员。返回替换后的数组，让依赖列表的 QML 绑定重新求值。
    function toggle(ids, id) {
        return ids.indexOf(id) >= 0 ? ids.filter(x => x !== id) : ids.concat([id]);
    }
    // 附件大小来自后端的字节数；按 1024 进位显示 B、KiB、MiB 或 GiB。
    function bytes(size) {
        const value = Number(size) || 0;
        if (value < 1024)
            return value + " B";
        if (value < 1048576)
            return (value / 1024).toFixed(1) + " KiB";
        if (value < 1073741824)
            return (value / 1048576).toFixed(1) + " MiB";
        return (value / 1073741824).toFixed(2) + " GiB";
    }
    // 缩略图和拖出文件需要 file URL。先统一路径分隔符，再逐段转义空格、井号等特殊字符。
    function localUrl(path) {
        const raw = String(path || "");
        const p = Qt.platform.os === "windows" ? raw.split("\\").join("/") : raw;
        if (p.startsWith("file:") || !p)
            return p;
        // 盘符后面的冒号和 UNC 路径开头的双斜杠属于路径结构，需要在拼接 URL 时保留。
        const escaped = p.split("/").map(s => encodeURIComponent(s)).join("/").replace(/^([A-Za-z])%3A/, "$1:");
        return p.startsWith("//") ? "file:" + escaped : (p.startsWith("/") ? "file://" : "file:///") + escaped;
    }
    // 先选定目标分区，再显示设置页。首次打开默认进入「本机设置」。
    function beginSettings(section) {
        settings.section = section || "identity";
        page = "settings";
        if (drawerOpen) setDrawer(false);
    }

    // 进度也会刷新草稿。仅当活动编号改变时返回会话，避免打断正在设置页操作的用户。
    readonly property var androidDraft: androidUi ? (backend.androidDraft || {}) : ({})
    property string lastActivation: ""
    property bool pagesReady: false
    function restoreAndroidDraft() {
        if (!androidUi || !pagesReady) return;
        const state = androidDraft;
        recipients = state.recipients || [];
        groupId = state.groupId || "";
        chat.restoreDraft(state);
        if (state.activation && state.activation !== lastActivation) {
            lastActivation = state.activation;
            page = "chat";
            if (drawerOpen) setDrawer(false);
        }
    }
    onAndroidDraftChanged: restoreAndroidDraft()
    Component.onCompleted: {
        pagesReady = true;
        restoreAndroidDraft();
    }

    // 后端通过 notice 信号把操作结果或错误发给窗口，在同一提示区呈现。
    Connections {
        target: win.backend
        function onNotice(text) {
            win.say(text);
        }
    }
    Connections {
        target: win.androidUi ? win.backend : null
        function onAttachmentFolderRequested(directory, files, selected) {
            attachmentFolder.directory = directory;
            folderFiles.model = files;
            folderFiles.currentIndex = selected;
            attachmentFolder.open();
            if (selected >= 0)
                folderFiles.positionViewAtIndex(selected, ListView.Contain);
            else
                folderFiles.positionViewAtBeginning();
        }
    }
    // 提示七秒后自动清除，用户也可点击横幅提前关闭。
    Timer {
        id: noticeTimer
        interval: 7000
        onTriggered: win.noticeText = ""
    }

    // 桌面为侧栏预留宽度。手机上同一个侧栏覆盖正文，标题和页面对象留在原处。
    Item {
        id: frame
        anchors.fill: parent
        anchors.bottomMargin: win.androidUi && Qt.inputMethod.visible && Qt.inputMethod.keyboardRectangle.y > 0
                            ? Math.max(0, parent.height - Qt.inputMethod.keyboardRectangle.y) : 0
        RowLayout {
            id: columns
            anchors.fill: parent
            spacing: 0
            Item {
                id: sidebarSlot
                visible: !win.drawerLayout
                Layout.fillHeight: true
                Layout.preferredWidth: sidebar.animatedWidth
                Layout.minimumWidth: sidebar.animatedWidth
                Layout.maximumWidth: sidebar.animatedWidth
            }
        }
        Rectangle {
            objectName: "drawerScrim"
            z: 1
            anchors.fill: parent
            anchors.topMargin: win.headerHeight
            visible: win.drawerOpen
            color: Qt.rgba(0, 0, 0, .38)
            MouseArea { anchors.fill: parent; onClicked: win.setDrawer(false) }
        }
        Item {
            id: drawerHost
            property real slide: win.drawerOpen ? 1 : 0
            Behavior on slide { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
            visible: win.drawerLayout && slide > 0
            enabled: win.drawerOpen
            z: 2
            width: Math.min(320, Math.max(0, frame.width - 48))
            height: Math.max(0, frame.height - win.headerHeight)
            x: (slide - 1) * width
            y: win.headerHeight
        }
        Rectangle {
            id: sidebar
            parent: win.drawerLayout ? drawerHost : sidebarSlot
            anchors.fill: parent
            objectName: "sidebar"
            property real animatedWidth: win.sidebarCollapsed ? win.collapsedWidth
                                        : Math.max(win.minSidebarWidth, Math.min(win.maxSidebarWidth, win.expandedWidth))
            Behavior on animatedWidth {
                enabled: !win.drawerLayout && !separator.pressed
                NumberAnimation { duration: 180; easing.type: Easing.OutCubic }
            }
            clip: true
            color: appearance.sidebar
            Rectangle {
                width: 1
                color: appearance.border
                anchors.right: parent.right
                height: parent.height
            }
            Flickable {
                id: drawerScroll
                anchors.fill: parent
                visible: win.drawerLayout
                contentWidth: width
                contentHeight: Math.max(height, sidebarContent.implicitHeight + 12)
                boundsBehavior: Flickable.StopAtBounds
            }
            ColumnLayout {
                id: sidebarContent
                parent: win.drawerLayout ? drawerScroll.contentItem : sidebar
                anchors.fill: parent
                anchors.margins: win.sidebarCollapsed ? 9 : 12
                anchors.topMargin: 0
                spacing: 12
                // 展开时左边显示应用图标和本机名称，右边是切换按钮。收起后只留下居中的切换按钮。
                RowLayout {
                    visible: !win.drawerLayout
                    Layout.fillWidth: true
                    Layout.preferredHeight: win.headerHeight - parent.spacing - 1
                    Layout.minimumHeight: Layout.preferredHeight
                    Layout.maximumHeight: Layout.preferredHeight
                    spacing: win.sidebarCollapsed ? 0 : 8
                    Rectangle {
                        objectName: "sidebarLogo"
                        visible: !win.sidebarCollapsed
                        Layout.preferredWidth: 38
                        Layout.preferredHeight: 38
                        radius: 10
                        color: appearance.accent
                        Accessible.ignored: true
                        Glyph {
                            anchors.centerIn: parent
                            width: 24
                            height: 24
                            symbol: "transfer"
                            ink: appearance.accentText
                        }
                    }
                    ColumnLayout {
                        visible: !win.sidebarCollapsed
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 1
                        Label {
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                            text: qsTr("文件互传")
                            font.pixelSize: appearance.px(19)
                            font.weight: Font.DemiBold
                        }

                    }
                    Item {
                        visible: win.sidebarCollapsed
                        Layout.fillWidth: true
                    }
                    ActionButton {
                        id: toggleButton
                        objectName: "sidebarToggle"
                        Layout.preferredWidth: 38
                        Layout.preferredHeight: 38
                        subtle: true
                        symbol: "sidebar"
                        glyphSize: 22
                        hint: win.sidebarCollapsed ? qsTr("展开侧栏") : qsTr("收起侧栏")
                        onClicked: win.toggleSidebar()
                    }
                    Item {
                        visible: win.sidebarCollapsed
                        Layout.fillWidth: true
                    }
                }
                Rectangle {
                    visible: !win.drawerLayout
                    Layout.fillWidth: true
                    objectName: "sidebarHeaderLine"
                    implicitHeight: 1
                    color: appearance.border
                }
                // 会话页提供新建组合入口。至少有一台其他设备时才有成员可选。
                RowLayout {
                    visible: win.page === "chat"
                    Layout.fillWidth: true
                    Label {
                        visible: !win.sidebarCollapsed
                        Layout.fillWidth: true
                        text: qsTr("收件人")
                        color: appearance.muted
                        font.bold: true
                    }
                    ActionButton {
                        symbol: "plus"
                        glyphSize: 22
                        subtle: true
                        hint: qsTr("新建收件人组合")
                        enabled: win.peers.length > 0
                        onClicked: groupEditor.edit(null)
                    }
                }
                ActionButton {
                    visible: win.drawerLayout && win.page === "chat" && !win.peers.length
                    Layout.fillWidth: true
                    text: qsTr("添加设备")
                    symbol: "plus"
                    onClicked: win.beginSettings("channels")
                }
                // 收件人列表把组合排在单台设备前面。组合行带 group 标志，点击时可以展开成成员编号。
                ListView {
                    visible: win.page === "chat"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 4
                    boundsBehavior: Flickable.StopAtBounds
                    model: win.groups.map(g => ({
                                id: g.id,
                                name: g.name,
                                members: g.members,
                                group: true
                            })).concat(win.peers)
                    delegate: ItemDelegate {
                        id: peerRow
                        required property var modelData
                        objectName: "recipient-" + modelData.id
                        // 高亮由当前收件人决定。即使一份组合只有一位成员，也通过 groupId 和单设备选择区分。
                        readonly property bool chosen: modelData.group ? win.groupId === modelData.id : !win.groupId && win.recipients.length === 1 && win.recipients[0] === modelData.id
                        width: ListView.view.width
                        height: Math.max(win.androidUi ? 48 : 42, appearance.px(46))
                        horizontalPadding: win.sidebarCollapsed ? 0 : padding
                        hoverEnabled: true
                        Accessible.name: modelData.name
                        background: Rectangle {
                            radius: 8
                            color: peerRow.chosen ? appearance.selected : peerRow.hovered ? appearance.hover : "transparent"
                            border.width: peerRow.visualFocus ? 2 : 0
                            border.color: appearance.accent
                        }
                        // 行内显示类型图标、名称和单台设备的在线圆点。窄侧栏将名称放入悬停提示。
                        contentItem: RowLayout {
                            spacing: 9
                            Glyph {
                                objectName: "recipientGroupIcon"
                                visible: !!peerRow.modelData.group
                                Layout.alignment: Qt.AlignCenter
                                symbol: "group"
                                ink: peerRow.chosen ? appearance.accent : appearance.muted
                                implicitWidth: 22
                                implicitHeight: 22
                            }
                            DeviceIcon {
                                objectName: "recipientDeviceIcon"
                                visible: !peerRow.modelData.group
                                Layout.alignment: Qt.AlignCenter
                                Layout.preferredWidth: 22
                                Layout.preferredHeight: 22
                                platform: peerRow.modelData.platform || "unknown"
                                customIcon: peerRow.modelData.customIcon || ""
                                ink: peerRow.chosen ? appearance.accent : appearance.muted
                            }
                            Label {
                                Layout.fillWidth: true
                                visible: !win.sidebarCollapsed
                                text: peerRow.modelData.name || peerRow.modelData.id
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                font.weight: peerRow.chosen ? Font.DemiBold : Font.Normal
                            }
                            Rectangle {
                                width: 7
                                height: 7
                                radius: 4
                                visible: !win.sidebarCollapsed && !peerRow.modelData.group
                                color: peerRow.modelData.online ? appearance.online : appearance.offline
                            }
                        }
                        AppToolTip {
                            visible: peerRow.hovered && win.sidebarCollapsed
                            text: peerRow.modelData.name || peerRow.modelData.id
                        }
                        // 点击只改变下一条消息的收件人，过滤条件保持独立。组合还可通过菜单键或右键进入编辑。
                        onClicked: win.choose(modelData.group ? modelData.members : [modelData.id], modelData.group ? modelData.id : "")
                        Keys.onMenuPressed: if (modelData.group)
                            groupEditor.edit(modelData)
                        TapHandler {
                            acceptedButtons: Qt.RightButton
                            onTapped: if (peerRow.modelData.group)
                                groupEditor.edit(peerRow.modelData)
                        }
                    }
                }
                // 进入设置后，用分区导航按钮替换收件人列表。key 对应 SettingsPage.section，name 可随界面语言变化。
                ColumnLayout {
                    visible: win.page === "settings"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Repeater {
                        model: [
                            {
                                key: "identity",
                                name: qsTr("本机设置"),
                                icon: "device"
                            },
                            {
                                key: "channels",
                                name: qsTr("设备与通道"),
                                icon: "link"
                            },
                            {
                                key: "network",
                                name: qsTr("设备网络"),
                                icon: "network"
                            },
                            {
                                key: "theme",
                                name: qsTr("主题"),
                                icon: "theme"
                            },
                            {
                                key: "about",
                                name: qsTr("关于"),
                                icon: "info"
                            }
                        ]
                        delegate: ActionButton {
                            required property var modelData
                            objectName: "settingsNav-" + modelData.key
                            Layout.fillWidth: true
                            Layout.preferredHeight: win.androidUi ? 48 : 42
                            subtle: true
                            active: settings.section === modelData.key
                            symbol: modelData.icon
                            glyphSize: 22
                            text: win.sidebarCollapsed ? "" : modelData.name
                            hint: modelData.name
                            onClicked: win.beginSettings(modelData.key)
                        }
                    }
                    Item { Layout.fillHeight: true }
                }
                // 宽侧栏还给当前组合提供可见的编辑按钮，与右键打开同一份成员草稿。
                ActionButton {
                    Layout.fillWidth: true
                    visible: win.page === "chat" && win.groupId !== "" && !win.sidebarCollapsed
                    subtle: true
                    text: qsTr("编辑当前组合")
                    onClicked: groupEditor.edit(win.groups.find(g => g.id === win.groupId))
                }
                ActionButton {
                    objectName: "quickNetworkEntry"
                    Layout.fillWidth: true
                    Layout.preferredHeight: win.androidUi ? 48 : 42
                    visible: win.page === "chat"
                    symbol: "network"
                    glyphSize: 22
                    text: win.sidebarCollapsed ? "" : qsTr("本机 IP 配置")
                    hint: qsTr("本机 IP 配置")
                    onClicked: {
                        if (win.drawerOpen) win.setDrawer(false);
                        quickNetwork.open();
                    }
                }
                // 固定在侧栏底部的入口兼作返回按钮。objectName 供运行时界面测试找到它。
                ActionButton {
                    objectName: "settingsEntry"
                    Layout.fillWidth: true
                    Layout.preferredHeight: win.androidUi ? 48 : 42
                    symbol: win.page === "chat" ? "settings" : "back"
                    glyphSize: 22
                    text: win.sidebarCollapsed ? "" : win.page === "chat" ? qsTr("设置") : qsTr("返回会话")
                    hint: win.page === "chat" ? qsTr("设备与网络设置") : qsTr("返回会话")
                    onClicked: {
                        if (win.page === "chat")
                            win.beginSettings("identity");
                        else {
                            win.page = "chat";
                            if (win.drawerOpen) win.setDrawer(false);
                        }
                    }
                }
            }
        }
        // 两页都保留在 StackLayout 内。返回会话时，原来的草稿、过滤条件和页面对象仍在。
        StackLayout {
            parent: columns
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumWidth: 0
            enabled: !win.drawerOpen
            currentIndex: win.page === "chat" ? 0 : 1
            ChatPage {
                id: chat
                objectName: "chatPage"
                shell: win
            }
            // 把聊天页的草稿附件名单传给设置页，以便清理粘贴缓存时保留仍在编辑的文件。
            SettingsPage {
                id: settings
                objectName: "settingsPage"
                shell: win
                draftFiles: chat.draftFiles
            }
        }
        ActionButton {
            id: mobileToggle
            objectName: "mobileSidebarToggle"
            visible: win.drawerLayout
            z: 3
            x: 4
            y: (win.headerHeight - height) / 2
            width: 48
            height: 48
            symbol: "sidebar"
            glyphSize: 23
            subtle: true
            hint: win.drawerOpen ? qsTr("收起侧栏") : qsTr("打开侧栏")
            onClicked: win.setDrawer(!win.drawerOpen)
        }
    }

    // 拖动时从按下点累计窗口坐标，侧栏自身移动不会改变鼠标位移。释放时才写入设备资料。
    MouseArea {
        id: separator
        visible: !win.drawerLayout
        objectName: "sidebarResizeHandle"
        x: sidebar.x + sidebar.width - width / 2
        width: 10
        height: parent.height
        hoverEnabled: true
        cursorShape: Qt.SplitHCursor
        preventStealing: true
        activeFocusOnTab: true
        Accessible.role: Accessible.Separator
        Accessible.name: qsTr("调整侧栏宽度")
        Accessible.description: qsTr("拖动或使用左右方向键调整宽度，双击收起或展开")
        property real initialWidth
        property real initialX
        property bool moved: false
        onPressed: function(mouse) {
            forceActiveFocus(Qt.MouseFocusReason);
            initialWidth = sidebar.width;
            initialX = mapToItem(win.contentItem, mouse.x, mouse.y).x;
            moved = false;
        }
        onPositionChanged: function(mouse) {
            if (!pressed) return;
            const delta = mapToItem(win.contentItem, mouse.x, mouse.y).x - initialX;
            if (!moved && Math.abs(delta) < 3) return;
            moved = true;
            win.resizeSidebar(initialWidth + delta);
        }
        onReleased: if (moved) win.saveSidebar()
        onDoubleClicked: win.toggleSidebar()
        Keys.onLeftPressed: {
            if (win.sidebarCollapsed) return;
            if (sidebar.width <= win.minSidebarWidth + 1) win.setSidebarCollapsed(true);
            else win.resizeSidebar(sidebar.width - 16);
            win.saveSidebar();
        }
        Keys.onRightPressed: {
            if (win.sidebarCollapsed) win.setSidebarCollapsed(false);
            else win.resizeSidebar(sidebar.width + 16);
            win.saveSidebar();
        }
        Rectangle {
            anchors.centerIn: parent
            width: separator.pressed ? 3 : 2
            height: parent.height
            color: appearance.accent
            opacity: separator.pressed ? .8 : separator.containsMouse || separator.activeFocus ? .42 : 0
            Behavior on opacity { NumberAnimation { duration: 110 } }
        }
    }
    // 操作提示覆盖在页面上方，不占用消息时间线的位置。提示为空时整条横幅隐藏。
    Rectangle {
        visible: !!win.noticeText
        z: 10
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 72
        radius: 9
        color: appearance.text
        width: Math.min(parent.width - 36, Math.max(220, banner.implicitWidth + 28))
        height: banner.height + 20
        Label {
            id: banner
            text: win.noticeText
            textFormat: Text.PlainText
            color: appearance.window
            width: parent.width - 28
            wrapMode: Text.Wrap
            anchors.centerIn: parent
        }
        TapHandler {
            onTapped: win.noticeText = ""
        }
    }
    // 所有新建和修改组合的入口复用这一个弹窗实例，每次打开时重新填入组名与成员。
    GroupEditor {
        id: groupEditor
        shell: win
    }
    Sheet {
        id: quickNetwork
        objectName: "quickNetworkDialog"
        heading: qsTr("本机 IP 配置")
        contentItem: ColumnLayout {
            NetworkSettings { shell: win; Layout.fillWidth: true }
            ActionButton { Layout.alignment: Qt.AlignRight; text: qsTr("关闭"); onClicked: quickNetwork.close() }
        }
    }
    CloseWindowDialog { id: closePrompt; shell: win }
    // 私有目录及无匹配文件管理器的外部目录使用内置列表。分享时只授权所点的文件。
    Sheet {
        id: attachmentFolder
        objectName: "attachmentFolderDialog"
        property string directory: ""
        heading: qsTr("所在文件夹")
        onClosed: folderFiles.model = []
        contentItem: ColumnLayout {
            spacing: 10
            Label {
                text: attachmentFolder.directory
                textFormat: Text.PlainText
                Layout.fillWidth: true
                color: appearance.muted
                font.pixelSize: appearance.px(12)
                wrapMode: Text.WrapAnywhere
                maximumLineCount: 3
                elide: Text.ElideMiddle
            }
            Label {
                visible: !folderFiles.count
                text: qsTr("此文件夹为空")
            }
            ListView {
                id: folderFiles
                objectName: "folderFiles"
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(count * rowHeight, Math.max(rowHeight, win.height * .45))
                readonly property int rowHeight: Math.max(60, appearance.px(54))
                clip: true
                ScrollBar.vertical: ScrollBar {}
                delegate: RowLayout {
                    required property int index
                    required property var modelData
                    id: entry
                    width: ListView.view.width
                    height: folderFiles.rowHeight
                    ItemDelegate {
                        objectName: "folderFile-" + entry.index
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.fillHeight: true
                        Accessible.name: entry.modelData.name
                        background: Rectangle {
                            color: entry.ListView.isCurrentItem ? appearance.selected : appearance.inset
                            radius: 8
                        }
                        contentItem: ColumnLayout {
                            spacing: 2
                            Label {
                                Layout.fillWidth: true
                                text: entry.modelData.name
                                textFormat: Text.PlainText
                                elide: Text.ElideMiddle
                            }
                            Label {
                                text: entry.modelData.isDirectory ? qsTr("文件夹") : win.bytes(entry.modelData.size)
                                font.pixelSize: appearance.px(12)
                                color: appearance.muted
                            }
                        }
                        onClicked: {
                            folderFiles.currentIndex = entry.index;
                            if (!win.cmd(entry.modelData.isDirectory ? "openStorageFolder" : "openFile",
                                         {path: entry.modelData.path}))
                                attachmentFolder.close();
                        }
                    }
                    ActionButton {
                        objectName: "shareFile-" + entry.index
                        visible: !entry.modelData.isDirectory
                        symbol: "send"
                        hint: qsTr("分享文件")
                        Accessible.name: hint + " · " + entry.modelData.name
                        onClicked: {
                            folderFiles.currentIndex = entry.index;
                            if (!win.cmd("shareAndroidFile", {path: entry.modelData.path}))
                                attachmentFolder.close();
                        }
                    }
                }
            }
            ActionButton { Layout.alignment: Qt.AlignRight; text: qsTr("关闭"); onClicked: attachmentFolder.close() }
        }
    }
    PairRequestDialog { shell: win }
}
