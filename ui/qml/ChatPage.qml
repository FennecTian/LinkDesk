// =============================================================================
// ChatPage.qml —— 「会话」页面
// -----------------------------------------------------------------------------
// 页面角色：应用主窗口中的消息 / 文件互传页面，承担三块职责：
//   1. 展示历史收发记录（时间线），并支持按设备过滤；
//   2. 处理对端发来的文件接收请求（接收 / 拒收）；
//   3. 作为撰写区，把文字和附件交给后端发送。
// 设计约定：本页面不含任何网络与传输逻辑，所有能力都通过外部注入的 shell 对象
// 暴露的属性（snapshot / peers / recipients ...）与 shell.cmd(...) 命令完成。
// =============================================================================
import QtQuick                     // 基础可视元素：Item / ListView / Rectangle / Text ...
import QtQuick.Controls.Basic      // 基础控件：Label / TextArea / Popup / ScrollBar ...
import QtQuick.Layouts             // 布局容器：ColumnLayout / RowLayout / Layout 附加属性
import QtQuick.Dialogs as Native   // 原生文件选择对话框（系统级「打开文件」面板）

// 页面根节点：自身不绘制任何内容，仅作为
//   - 数据与函数（addFiles / send / submit ...）的容器；
//   - 整页拖放（DropArea）与各弹窗（Sheet / Popup）的宿主。
Item {
    id: page
    // 后端接口对象（由主窗口注入）。页面的状态读取与命令调用全部经由它，
    // 使本页面保持「纯视图 + 少量交互校验」的定位。
    required property var shell  // 页面与后端的接口
    CopyFeedback { id: copied }
    // 撰写区当前待发送的附件路径列表（草稿态，真正发送之前都只是候选文件）。
    property var draftFiles: []
    property bool restoringDraft: false
    readonly property var shareItems: shell.androidDraft.items || []
    readonly property bool importPending: shareItems.some(item => item.state !== "ready")
    // 进度、撤销和入队都会推送同一份原生草稿，回填时保留未变的文本光标和附件列表。
    function restoreDraft(state) {
        restoringDraft = true;
        if (draft.text !== (state.text || ""))
            draft.text = state.text || "";
        const files = state.files || [];
        if (files.length !== draftFiles.length || files.some((path, index) => draftFiles[index] !== path))
            draftFiles = files;
        restoringDraft = false;
    }
    onDraftFilesChanged: if (shell.androidUi && shell.pagesReady && !restoringDraft)
                             shell.cmd("editAndroidDraft", {files: draftFiles})
    // 当前正在「收件详情」弹窗里查看的消息 id；空字符串表示弹窗未打开。
    property string receiptId: ""
    property string receiptSender: ""
    // 后端快照中的全部消息记录；快照尚未就绪时退化为空数组，避免绑定报错。
    readonly property var messages: shell.history
    // 过滤后的可见消息列表（时间线的数据源）：
    //   - 没有任何过滤条件时返回全部消息；
    //   - 有过滤条件时，发出的消息检查收件人是否命中，收到的消息检查发送者是否命中。
    readonly property var visibleMessages: messages.filter(function (m) {
        if (!shell.filterIds.length)
            return true;
        return m.outgoing ? (m.recipientIds || []).some(id => shell.filterIds.indexOf(id) >= 0) : shell.filterIds.indexOf(m.sender) >= 0;
    })
    // 当前「收件详情」弹窗对应的那条消息；找不到时返回空对象，保证绑定安全。
    readonly property var receipt: messages.find(m => m.id === receiptId && (!receiptSender || m.sender === receiptSender)) || ({})

    // addFiles(paths)：把一批文件路径加入撰写区的附件列表。
    // 作用：统一「选择文件 / 拖放 / 粘贴图片」三种入口的入列逻辑，做去重与空值过滤。
    function addFiles(paths) {
        let list = draftFiles.slice();
        for (const value of paths) {
            const p = String(value);
            if (p && list.indexOf(p) < 0)
                list.push(p);
        }
        draftFiles = list;
    }

    // pasteImage()：请后端从系统剪贴板取出图片并落成临时文件，再加入附件列表。
    // 返回 true 表示成功；返回 false 表示剪贴板中没有可用图片（由调用方提示用户）。
    function pasteImage() {
        const path = shell.cmd("clipboardImage", {});
        if (!path)
            return false;
        addFiles([path]);
        return true;
    }

    // send()：撰写区的统一「发送」入口（回车键与发送按钮都走这里）。
    // 依次做三项校验：必须已选收件人 → 必须有内容（文字或附件）→ 正文不得超 64 KiB。
    function send() {
        // 没有收件人时不发送，只用一行提示告知用户，避免消息无处投递。
        if (!shell.recipients.length) {
            shell.say(qsTr("请先选择收件人"));
            if (shell.drawerLayout) shell.setDrawer(true);
            return;
        }
        if (importPending) {
            shell.say(qsTr("请等候导入完成，或移除未就绪的附件"));
            return;
        }
        // 既无文字也无附件时视为空消息，直接忽略（此时发送按钮本身也是禁用的）。
        if (!draft.text.trim() && !draftFiles.length && !shareItems.length)
            return;
        // 统计正文的 UTF-8 实际字节数：逐字符按码点累加，超过 64 KiB 就改走长文本分支。
        // （成对代理项表示的字符占四字节，因此不能简单按字符个数判断。）
        let bytes = 0;
        for (const c of draft.text) {
            const value = c.codePointAt(0);
            bytes += value < 128 ? 1 : value < 2048 ? 2 : value < 65536 ? 3 : 4;
            if (bytes > 65536) {
                longText.open();
                return;
            }
        }
        submit(false);
    }

    // submit(textAsFile)：真正把草稿交给后端发送的后端调用。
    // textAsFile 为 true 表示把超长正文当作 UTF-8 文本附件一起发送。
    // 只有后端确认成功（返回 true）才清空撰写区，防止用户输入丢失。
    function submit(textAsFile) {
        if (shell.androidUi) {
            if (shell.cmd("sendAndroidDraft", {textAsFile: textAsFile}) === true) {
                timeline.pinToEnd = true;
                Qt.inputMethod.hide();
            }
            return;
        }
        if (shell.cmd("sendDraft", {
            recipients: shell.recipients,
            text: draft.text,
            files: draftFiles,
            textAsFile: textAsFile
        }) === true) {
            draft.clear();
            draftFiles = [];
            timeline.pinToEnd = true;
            draft.forceActiveFocus();
        }
    }

    // showReceipt(messageId)：打开「收件详情」弹窗，查看某条消息在各收件人处的投递状态。
    // 由时间线中 MessageTile 的 detailsRequested 信号触发。
    function showReceipt(messageId, sender) {
        receiptSender = sender || "";
        receiptId = messageId;
        receiptDialog.open();
    }

    // filename(path)：从完整路径里取出最后一段文件名（兼容 Windows 反斜杠与 URL 编码）。
    // 用途：附件胶囊上只显示简短文件名，而不是冗长的完整路径。
    function filename(path) {
        const raw = String(path);
        const leaf = (Qt.platform.os === "windows" ? raw.split("\\").join("/") : raw).split("/").pop();
        if (!raw.startsWith("file:"))
            return leaf;
        try {
            return decodeURIComponent(leaf);
        } catch (err) {
            return leaf;
        }
    }
    // 原生「打开文件」对话框：点击撰写区的回形针按钮时弹出，支持多选，
    // 用户确认后把所选路径统一加入附件列表。本身不可见，只在 accepted 时回调。
    Native.FileDialog {
        id: picker
        title: qsTr("选择要发送的文件")
        fileMode: Native.FileDialog.OpenFiles   // OpenFiles = 允许一次选择多个文件
        onAccepted: page.addFiles(selectedFiles)
    }
    // 长文本提示面板：正文超过 64 KiB 时由 send() 打开，让用户二选一：
    //   「继续编辑」= 回到撰写区精简内容；
    //   「作为文本文件发送」= 把正文落成 .txt 附件，与已选文件一起发送。
    Sheet {
        id: longText
        objectName: "longTextDialog"
        heading: qsTr("作为文本文件发送")
        contentItem: ColumnLayout {
            spacing: 12
            // 说明文案：解释正文为何被拦下，以及两种可选做法。
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: qsTr("正文超过 64 KiB。可将正文保存为 UTF-8 文本附件，与已选文件一起发送。")
            }
            // 底部按钮行：靠右对齐，「作为文本文件发送」为主操作（primary 强调）。
            RowLayout {
                Layout.alignment: Qt.AlignRight
                ActionButton {
                    text: qsTr("继续编辑")
                    onClicked: longText.close()
                }
                // 主操作：把正文按 UTF-8 文本附件发送（page.submit(true) 走文本文件分支）。
                ActionButton {
                    text: qsTr("作为文本文件发送")
                    primary: true
                    onClicked: {
                        longText.close();
                        page.submit(true);
                    }
                }
            }
        }
    }

    // 页面主布局：自上而下四段 —— 顶部标题栏 / 消息时间线 / 接收请求条 / 撰写区。
    // 时间线通过 Layout.fillHeight 吃掉剩余空间，其余各段高度固定或按内容自适应。
    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        // ① 顶部标题栏：页面标题、当前过滤状态，以及「配对申请」「过滤」两个入口。
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: page.shell.headerHeight
            color: page.shell.theme.surface
            // 1px 底部分隔线：给标题栏与下方内容区一个清晰的视觉边界。
            Rectangle {
                objectName: "chatHeaderLine"
                anchors.bottom: parent.bottom
                width: parent.width
                height: 1
                color: page.shell.theme.border
            }
            // 标题栏内部：左侧标题区 + 右侧按钮区；窄窗口下自动收窄左右边距。
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: page.shell.drawerLayout ? 60 : page.shell.narrow ? 16 : 30
                anchors.rightMargin: page.shell.drawerLayout ? 8 : 22
                Label {
                    Layout.fillWidth: true
                    text: qsTr("会话")
                    font.weight: Font.DemiBold
                    font.pixelSize: page.shell.theme.px(24)
                    color: page.shell.theme.text
                }
                // 「配对申请」提醒按钮：仅当存在待审批的配对请求时显示，
                // 点击后跳转到设置页的「身份 / 信任」区域完成审批。
                ActionButton {
                    visible: (page.shell.snapshot.pairRequests || []).length > 0
                    text: page.shell.drawerLayout ? "" : qsTr("配对申请")
                    hint: qsTr("配对申请")
                    symbol: "link"
                    onClicked: page.shell.beginSettings("identity")
                }
                // 「过滤」按钮：有过滤条件时 active=true 高亮，提示用户当前处于筛选状态。
                // 它同时作为下方的 Popup（设备选择浮层）的定位锚点和开关。
                ActionButton {
                    id: filterButton
                    text: page.shell.drawerLayout ? "" : qsTr("过滤")
                    hint: qsTr("过滤")
                    symbol: "filter"
                    active: page.shell.filterIds.length > 0
                    onClicked: filter.open()
                    // 过滤浮层：附着在按钮下方、右对齐，内含「按设备勾选」的列表。
                    Popup {
                        id: filter
                        x: filterButton.width - width
                        y: filterButton.height + 6
                        width: 242
                        padding: 12
                        focus: true                                    // 打开后可接收键盘操作
                        // 浮层背景：白底 + 圆角 + 浅色描边，形成卡片感。
                        background: Rectangle {
                            color: page.shell.theme.surface
                            radius: 10
                            border.color: page.shell.theme.border
                        }
                        contentItem: ColumnLayout {
                            // 浮层标题行：左侧标题，右侧「清除」快捷按钮。
                            RowLayout {
                                Label {
                                    text: qsTr("按设备过滤")
                                    font.bold: true
                                    Layout.fillWidth: true
                                }
                                // 「清除」：一键清空已选设备，恢复显示全部记录；无选择时禁用。
                                ActionButton {
                                    text: qsTr("清除")
                                    subtle: true
                                    enabled: !!page.shell.filterIds.length
                                    onClicked: page.shell.filterIds = []
                                }
                            }
                            // 空状态提示：设备列表为空（尚未添加任何设备）时显示。
                            Label {
                                visible: !page.shell.peers.length
                                text: qsTr("暂无设备")
                                color: page.shell.theme.muted
                            }
                            // 设备勾选列表：高度随内容增长，最多 300px，超出则内部滚动。
                            ListView {
                                Layout.fillWidth: true
                                Layout.preferredHeight: Math.min(300, contentHeight)
                                clip: true
                                model: page.shell.peers
                                // 每一行是一个可勾选的设备项：勾选即把该设备加入 / 移出过滤集合。
                                delegate: FluentSwitch {
                                    required property var modelData
                                    width: ListView.view.width
                                    height: 38
                                    text: modelData.name || modelData.id
                                    checked: page.shell.filterIds.indexOf(modelData.id) >= 0
                                    onClicked: page.shell.filterIds = page.shell.toggle(page.shell.filterIds, modelData.id)
                                }
                            }
                        }
                    }
                }
            }
        }
        // ② 消息时间线区：占满剩余高度，内部是可滚动的消息列表，
        //    列表为空时在同一区域内居中叠加「空状态」引导。
        Rectangle {
            id: chatCanvas
            objectName: "chatCanvas"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            color: page.shell.theme.chatCanvas
            ChatBackground {
                id: wallpaper
                objectName: "chatBackground"
                anchors.fill: parent
                source: page.shell.local.chatBackground || ""
                imageOpacity: Number(page.shell.local.backgroundOpacity ?? 30) / 100
                blurPercent: Number(page.shell.local.backgroundBlur || 0)
            }
            // 时间线列表：以 visibleMessages（已按过滤条件筛选后的消息）为数据源，
            // 每条消息由 MessageTile 渲染成一张气泡卡片。
            ListView {
                id: timeline
                // 是否「钉住」在列表底部：用户停在底部时，新消息到达自动滚到最新；
                // 用户主动上翻查看历史时不再打扰。初始为 true。
                property bool pinToEnd: true
                objectName: "timeline"
                anchors.fill: parent
                anchors.margins: page.shell.narrow ? 10 : 20
                clip: true                 // 裁剪超出区域，滚动时内容不溢出
                spacing: 16                // 消息之间的垂直间距
                model: SnapshotListModel {
                    id: messageRows
                    rows: page.visibleMessages
                    keyFor: row => row.sender + "/" + row.id
                }
                cacheBuffer: Math.max(0, height)   // 预渲染一屏缓存，滚动更顺滑
                ScrollBar.vertical: ScrollBar {}   // 右侧垂直滚动条
                // 滚动结束时更新「是否停在底部」，作为后续自动跟随的依据。
                onMovementEnded: pinToEnd = atYEnd
                // 消息数量变化（新消息、过滤变化）：若处于跟随状态，延迟一帧滚到底部。
                onCountChanged: if (pinToEnd)
                    Qt.callLater(positionViewAtEnd)
                // 单条消息气泡：展示收发方向、内容、附件与投递状态；
                // 点击「详情」时抛给页面去打开收件详情弹窗。
                delegate: MessageTile {
                    required property string rowKey
                    shell: page.shell
                    copyFeedback: copied
                    record: messageRows.records.get(rowKey) || ({})
                    width: ListView.view.width
                    onDetailsRequested: page.showReceipt(record.id, record.sender)
                }
            }
            // 有背景图时，文字下方留一层底色，浅色和深色图片上都能看清。
            Rectangle {
                anchors.fill: emptyState
                anchors.margins: -12
                radius: 14
                color: page.shell.theme.surface
                opacity: .92
                visible: emptyState.visible && wallpaper.ready && wallpaper.imageOpacity > 0
            }
            // 空状态引导：列表没有可见消息时居中显示（图标 + 标题 + 说明 + 可选操作）。
            ColumnLayout {
                id: emptyState
                anchors.centerIn: parent
                spacing: chatCanvas.height < 260 ? 5 : 10
                visible: !page.visibleMessages.length
                // 圆形底板 + 会话图标，作为空状态的主视觉。
                Rectangle {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: chatCanvas.height < 260 ? 48 : 66
                    Layout.preferredHeight: chatCanvas.height < 260 ? 44 : 62
                    radius: 18
                    color: page.shell.theme.selected
                    Glyph {
                        symbol: "chat"
                        ink: page.shell.theme.accent
                        width: 33
                        height: 33
                        anchors.centerIn: parent
                    }
                }
                // 空状态标题：区分「被过滤掉了」和「确实还没有消息」两种情况。
                Label {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.maximumWidth: Math.max(1, timeline.width - 24)
                    wrapMode: Text.Wrap
                    horizontalAlignment: Text.AlignHCenter
                    text: page.shell.filterIds.length ? qsTr("暂无匹配记录") : qsTr("还没有会话消息")
                    font.pixelSize: page.shell.theme.px(21)
                    font.weight: Font.DemiBold
                    color: page.shell.theme.text
                }
                // 空状态说明：按「有过滤 / 有设备 / 无设备」三级给出下一步指引。
                Label {
                    objectName: "emptyHint"
                    Layout.alignment: Qt.AlignHCenter
                    Layout.maximumWidth: Math.max(1, timeline.width - 24)
                    wrapMode: Text.Wrap
                    horizontalAlignment: Text.AlignHCenter
                    color: page.shell.theme.muted
                    font.pixelSize: page.shell.theme.px(13)
                    text: page.shell.filterIds.length ? qsTr("清除过滤后可查看全部记录") : page.shell.peers.length ? qsTr("选择收件人，发送第一条消息") : page.shell.drawerLayout ? qsTr("打开左上角侧栏，添加第一台设备") : qsTr("在设置中添加第一台设备")
                }
                // 箭头是空状态插图的一部分。它不接收鼠标或键盘事件。
                Image {
                    objectName: "firstDeviceGuide"
                    visible: !page.shell.drawerLayout && !page.shell.peers.length && !page.shell.filterIds.length
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: chatCanvas.height < 260 ? 68 : 86
                    Layout.preferredHeight: Layout.preferredWidth * 76 / 94
                    source: "../assets/setup-arrow.svg"
                    // 直接按布局目标尺寸栅格化，避免缩放时图像的隐式尺寸反过来参与布局。
                    sourceSize: Qt.size(Math.ceil(Layout.preferredWidth * Screen.devicePixelRatio),
                                        Math.ceil(Layout.preferredHeight * Screen.devicePixelRatio))
                    fillMode: Image.PreserveAspectFit
                    Accessible.ignored: true
                }
                // 「清除过滤」快捷操作：仅在因过滤导致列表为空时出现，便于一键恢复。
                ActionButton {
                    Layout.alignment: Qt.AlignHCenter
                    visible: page.shell.filterIds.length > 0
                    text: qsTr("清除过滤")
                    onClicked: page.shell.filterIds = []
                }
            }
            Image {
                objectName: "mobileDeviceGuide"
                visible: page.shell.drawerLayout && !page.shell.drawerOpen && !page.shell.peers.length
                         && !page.shell.filterIds.length && !page.visibleMessages.length && chatCanvas.height > 220
                x: 12
                y: 8
                width: 58
                height: 48
                rotation: 90
                source: "../assets/setup-arrow.svg"
                fillMode: Image.PreserveAspectFit
                Accessible.ignored: true
            }
        }
        // ③ 接收请求条：对端发来「请求发送文件」时出现，逐条列出并可即时接收 / 拒收。
        //    无请求时整段隐藏（visible=false）且高度为 0，不占版面。
        ScrollView {
            id: offers
            objectName: "incomingOffers"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            contentWidth: availableWidth
            contentHeight: offerList.implicitHeight
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            // 待处理的入站请求列表（后端快照提供）。
            readonly property var requests: page.shell.snapshot.requests || []
            visible: requests.length > 0
            // 按文字换行及按钮实高分配空间；多条请求在这里纵向滚动。
            Layout.preferredHeight: Math.min(offerList.implicitHeight + 4, Math.max(80, Math.min(200, page.height * 0.35)))
            clip: true
            ColumnLayout {
                id: offerList
                width: offers.availableWidth
                Repeater {
                    model: page.shell.snapshot.requests || []
                    delegate: GridLayout {
                        id: requestRow
                        required property var modelData
                        columns: page.shell.drawerLayout ? 2 : 3
                        Layout.fillWidth: true
                        Layout.leftMargin: 14
                        Layout.rightMargin: 12
                        // 请求说明：谁发来、文件名、文件大小。过长时中间省略，保留两端信息。
                        Label {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            Layout.preferredWidth: 0
                            Layout.columnSpan: page.shell.drawerLayout ? 2 : 1
                            maximumLineCount: page.shell.drawerLayout ? 2 : 1
                            wrapMode: page.shell.drawerLayout ? Text.WrapAnywhere : Text.NoWrap
                            elide: Text.ElideRight
                            textFormat: Text.PlainText
                            text: page.shell.peerName(requestRow.modelData.peer) + qsTr(" 请求发送 ") + requestRow.modelData.name + "  ·  " + page.shell.bytes(requestRow.modelData.size)
                        }
                        // 「拒收」：以 allow=false 回应该请求，对方将收到拒绝结果。
                        ActionButton {
                            objectName: "rejectOffer-" + requestRow.modelData.id
                            Layout.fillWidth: page.shell.drawerLayout
                            Layout.minimumWidth: page.shell.androidUi ? 48 : implicitWidth
                            text: qsTr("拒收")
                            onClicked: page.shell.cmd("accept", {
                                id: requestRow.modelData.id,
                                peer: requestRow.modelData.peer,
                                allow: false
                            })
                        }
                        // 「接收」：主操作，以 allow=true 开始接收该文件。
                        ActionButton {
                            objectName: "acceptOffer-" + requestRow.modelData.id
                            Layout.fillWidth: page.shell.drawerLayout
                            Layout.minimumWidth: page.shell.androidUi ? 48 : implicitWidth
                            text: qsTr("接收")
                            primary: true
                            onClicked: page.shell.cmd("accept", {
                                id: requestRow.modelData.id,
                                peer: requestRow.modelData.peer,
                                allow: true
                            })
                        }
                    }
                }
            }
        }
        // ④ 撰写区：收件人提示 + 待发附件条 + 输入框 + 工具按钮 + 发送按钮。
        //    底色与内容区区分，顶部有 1px 分隔线；整体高度随内部内容自适应。
        Rectangle {
            objectName: "composerSurface"
            Layout.fillWidth: true
            implicitHeight: composer.implicitHeight + 28
            color: page.shell.theme.composer
            // 1px 顶部分隔线。
            Rectangle {
                width: parent.width
                height: 1
                color: page.shell.theme.border
            }
            // 撰写区内的垂直布局：所有子项左右对齐并垂直居中。
            ColumnLayout {
                id: composer
                spacing: 6
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: page.shell.narrow ? 12 : 23
                anchors.rightMargin: anchors.leftMargin
                // 收件人提示行：显示当前选中的收件人，未选择时给出提醒。
                Label {
                    Layout.fillWidth: true
                    color: page.shell.theme.muted
                    font.pixelSize: page.shell.theme.px(12)
                    elide: Text.ElideRight
                    textFormat: Text.PlainText
                    text: qsTr("发送给  ") + (page.shell.recipients.length ? page.shell.shownNames(page.shell.recipients) : qsTr("尚未选择收件人"))
                }
                // 待发附件条：横向滚动的胶囊列表，仅在有附件时占高度。
                // 每个胶囊显示截断后的文件名，点击即从草稿中移除该附件。
                ListView {
                    Layout.fillWidth: true
                    Layout.preferredHeight: visible ? (page.shell.androidUi ? 48 : 34) : 0
                    visible: page.draftFiles.length > 0
                    orientation: ListView.Horizontal
                    clip: true
                    spacing: 5
                    model: page.draftFiles
                    delegate: ActionButton {
                        required property var modelData
                        text: page.filename(modelData).slice(0, 26)
                        symbol: "close"
                        hint: qsTr("移除此附件")
                        onClicked: page.draftFiles = page.draftFiles.filter(p => p !== modelData)
                    }
                }
                AndroidShareList {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(contentHeight, page.height * 0.28, 180)
                    visible: count > 0
                    shell: page.shell
                }
                // 输入框外框：白底圆角卡片，获得焦点时描边变绿，提示当前可输入。
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: inputRow.implicitHeight + 12
                    color: page.shell.theme.surface
                    border.color: draft.activeFocus ? page.shell.theme.accent : page.shell.theme.border
                    radius: 11
                    // 输入框内部：上方是文本域，下方是工具按钮行。
                    ColumnLayout {
                        id: inputRow
                        anchors.fill: parent
                        anchors.margins: 6
                        spacing: 0
                        // 文本域滚动容器：高度随内容增长，限制在 35~90px 之间，超出后内部滚动。
                        ScrollView {
                            Layout.fillWidth: true
                            Layout.preferredHeight: Math.min(90, Math.max(35, draft.implicitHeight))
                            // 撰写正文的多行输入框（objectName 供自动化测试定位）。
                            TextArea {
                                id: draft
                                objectName: "draft"
                                wrapMode: TextEdit.Wrap        // 按宽度自动换行
                                selectByMouse: true            // 允许鼠标拖选文本
                                placeholderText: page.shell.androidUi ? qsTr("写消息…") : qsTr("写消息，或将文件拖到这里…")
                                onTextChanged: if (page.shell.androidUi && page.shell.pagesReady && !page.restoringDraft)
                                                   page.shell.cmd("editAndroidDraft", {text: text})
                                background: null               // 去掉自带背景，使用外层 Rectangle 的边框
                                Keys.priority: Keys.BeforeItem // 优先于默认行为处理按键
                                Keys.onPressed: function (event) {
                                    // 文件列表保留原文件名。只有像素的截图则保存为 PNG，文字由文本域处理。
                                    if (event.matches(StandardKey.Paste)) {
                                        const files = page.shell.cmd("clipboardFiles", {});
                                        if (files && files.length) {
                                            page.addFiles(files);
                                            event.accepted = true;
                                        } else if (page.pasteImage()) {
                                            event.accepted = true;
                                        }
                                    }
                                    // 回车（不带 Shift/Ctrl/Alt 且非输入法组字中）= 发送；
                                    // 其余组合键保留原义，便于换行或快捷键操作。
                                    if (!page.shell.androidUi && (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && !inputMethodComposing && !(event.modifiers & (Qt.ShiftModifier | Qt.ControlModifier | Qt.AltModifier))) {
                                        page.send();
                                        event.accepted = true;
                                    }
                                }
                            }
                        }
                        // 工具按钮行：左端是附件 / 图片入口，右端是发送按钮。
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            // 附件按钮（回形针）：打开系统文件选择框，可多选。
                            ActionButton {
                                symbol: "file"
                                subtle: true
                                hint: qsTr("选择附件")
                                objectName: "chooseAttachment"
                                onClicked: if (page.shell.androidUi) page.shell.cmd("pickAndroidFiles"); else picker.open()
                            }
                            // 图片按钮：从剪贴板粘贴图片作为附件；无图片时给出提示。
                            ActionButton {
                                symbol: "image"
                                subtle: true
                                hint: qsTr("粘贴剪贴板图片")
                                onClicked: if (!page.pasteImage())
                                    page.shell.say(qsTr("剪贴板中没有图片"))
                            }
                            // 弹性占位：把发送按钮推到最右侧。
                            Item {
                                Layout.fillWidth: true
                            }
                            // 发送按钮（主操作，objectName 供测试定位）：
                            // 仅当有非空正文或至少一个附件时可用。
                            ActionButton {
                                objectName: "sendButton"
                                text: qsTr("发送")
                                primary: true
                                symbol: "send"
                                enabled: !page.importPending && (draft.text.trim().length > 0 || page.draftFiles.length > 0
                                         || page.shareItems.length > 0 || (page.shell.androidUi && draft.preeditText.trim().length > 0))
                                onClicked: {
                                    // 手机输入法的候选词可能仍在组字，先提交给文本域及持久草稿，再核对和发送。
                                    if (page.shell.androidUi && draft.inputMethodComposing) {
                                        Qt.inputMethod.commit();
                                        Qt.callLater(page.send);
                                    } else {
                                        page.send();
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    // 整页拖放接收区：把文件从资源管理器拖到页面任意位置即可加入附件。
    DropArea {
        anchors.fill: parent
        // 拖入时只接受「带 URL（文件路径）」的拖拽，拒绝纯文本等其他类型。
        onEntered: function (drag) {
            drag.accepted = drag.hasUrls;
        }
        // 放下时把拖入的文件路径批量加入撰写区附件列表。
        onDropped: function (drop) {
            if (drop.hasUrls) {
                page.addFiles(drop.urls);
                drop.acceptProposedAction();
            }
        }
        // 拖拽悬停时覆盖整页的半透明绿色高亮层，明确提示「可放置于此」。
        Rectangle {
            anchors.fill: parent
            visible: parent.containsDrag
            color: Qt.alpha(page.shell.theme.accent, 0.10)
            border.color: page.shell.theme.accent
            border.width: 2
        }
    }
    // 「收件详情」面板：由时间线中的详情按钮打开，逐收件人展示一条消息的投递状态，
    // 并提供重试 / 继续 / 暂停 / 取消投递等控制操作。
    Sheet {
        id: receiptDialog
        objectName: "receiptDialog"
        heading: qsTr("收件详情")
        contentItem: ColumnLayout {
            spacing: 10
            // 收件人投递状态列表：数据来自当前消息的 deliveries 字段，一行一个收件人。
            ListView {
                Layout.fillWidth: true
                // 高度自适应内容，但限制在窗口高度之内（留出标题与底部按钮的空间）。
                Layout.preferredHeight: Math.min(contentHeight, Math.max(150, page.height - 190))
                clip: true
                spacing: 6
                model: SnapshotListModel {
                    id: deliveryRows
                    rows: page.receipt.deliveries || []
                    keyFor: row => row.peer
                }
                // 单个收件人卡片：第一行是设备名 + 状态 + 操作按钮，下方是进度、字节数与详情。
                delegate: Rectangle {
                    id: itemRow
                    required property string rowKey
                    readonly property var modelData: deliveryRows.records.get(rowKey) || ({})
                    width: ListView.view.width
                    height: details.implicitHeight + 18
                    radius: 8
                    color: page.shell.theme.inset
                    // 卡片内部垂直布局。
                    ColumnLayout {
                        id: details
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.margins: 10
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 3
                        // 卡片首行：收件人名称（左）+ 状态文字 + 三个操作按钮。
                        RowLayout {
                            Layout.fillWidth: true
                            // 收件人名称：占满首行剩余宽度，过长省略。
                            Label {
                                Layout.fillWidth: true
                                text: page.shell.peerName(itemRow.modelData.peer)
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                                textFormat: Text.PlainText
                            }
                            // 状态文字：例如「等待连接」「传输中」等（后端给出）。
                            Label {
                                text: itemRow.modelData.state || qsTr("等待连接")
                                color: page.shell.theme.accent
                                textFormat: Text.PlainText
                            }
                            // 「重试 / 继续」：暂停状态下显示「继续」，其余失败可重试的显示「重试」。
                            ActionButton {
                                text: itemRow.modelData.code === "paused" ? qsTr("继续") : qsTr("重试")
                                visible: !itemRow.modelData.finalCancellation && (["paused", "failed", "rejected", "cancelled", "expired"].indexOf(itemRow.modelData.code) >= 0 || itemRow.modelData.retryable === true)
                                onClicked: page.shell.cmd("retry", {
                                    id: page.receiptId,
                                    peer: itemRow.modelData.peer
                                })
                            }
                            // 「暂停」：仅在投递进行中（排队 / 等待 / 传输）时可用。
                            ActionButton {
                                text: qsTr("暂停")
                                visible: ["pending", "waiting", "sending"].indexOf(itemRow.modelData.code) >= 0
                                onClicked: page.shell.cmd("pause", {
                                    id: page.receiptId,
                                    peer: itemRow.modelData.peer
                                })
                            }
                            // 「取消投递」：进行中或已暂停的任务都可取消，终止该收件人的传输。
                            ActionButton {
                                text: qsTr("取消投递")
                                visible: ["pending", "waiting", "sending", "paused"].indexOf(itemRow.modelData.code) >= 0
                                onClicked: page.shell.cmd("cancel", {
                                    id: page.receiptId,
                                    peer: itemRow.modelData.peer
                                })
                            }
                        }
                        // 进度条：传输进行中（0 < progress < 1）才显示。
                        ProgressBar {
                            objectName: "deliveryProgress-" + itemRow.modelData.peer
                            Layout.fillWidth: true
                            visible: itemRow.modelData.progress > 0 && itemRow.modelData.progress < 1
                            value: itemRow.modelData.progress || 0
                        }
                        // 传输量：已确认字节 / 总字节，仅在已知总大小时显示。
                        Label {
                            Layout.fillWidth: true
                            visible: itemRow.modelData.totalBytes > 0
                            text: page.shell.bytes(itemRow.modelData.confirmedBytes) + " / " + page.shell.bytes(itemRow.modelData.totalBytes)
                            color: page.shell.theme.muted
                            font.pixelSize: page.shell.theme.px(12)
                        }
                        // 补充说明：失败原因、等待提示等后端返回的 detail 文本（有内容才显示）。
                        Label {
                            Layout.fillWidth: true
                            visible: !!text
                            text: itemRow.modelData.detail || ""
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            color: page.shell.theme.muted
                            font.pixelSize: page.shell.theme.px(12)
                        }
                        IndirectTrustAction {
                            Layout.fillWidth: true
                            visible: itemRow.modelData.needsIdentityTrust === true
                            shell: page.shell
                            device: page.shell.peers.find(d => d.id === itemRow.modelData.peer) || ({})
                            buttonName: "receiptTrustAction-" + itemRow.modelData.peer
                            forReceipt: true
                        }
                        // 传输路径：若为多跳中继则是「A → B → C」形式的节点名链，否则直接显示路径。
                        Label {
                            Layout.fillWidth: true
                            visible: !!text
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            font.pixelSize: page.shell.theme.px(12)
                            text: !itemRow.modelData.path ? "" : typeof itemRow.modelData.path === "string"
                                ? itemRow.modelData.path : itemRow.modelData.path.map(id => page.shell.peerName(id)).join(" → ")
                        }
                    }
                }
            }
            Label {
                visible: !!page.receipt.id && !page.receipt.outgoing
                Layout.fillWidth: true
                text: qsTr("发件人") + " · " + page.shell.peerName(page.receipt.sender)
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
            }
            RowLayout {
                Layout.fillWidth: true
                ActionButton {
                    objectName: "forceDeleteMessage"
                    text: qsTr("强制删除")
                    danger: true
                    enabled: !!page.receipt.id
                    onClicked: deleteConfirm.open()
                }
                Item { Layout.fillWidth: true }
                ActionButton { text: qsTr("关闭"); onClicked: receiptDialog.close() }
            }
        }
    }
    Sheet {
        id: deleteConfirm
        objectName: "confirmForceDelete"
        heading: qsTr("强制删除这条消息？")
        contentItem: ColumnLayout {
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: qsTr("立即移除本机记录，终止这条消息未完成的投递。已保存的收件文件会保留。")
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                ActionButton { text: qsTr("取消"); onClicked: deleteConfirm.close() }
                ActionButton {
                    objectName: "commitForceDelete"
                    text: qsTr("强制删除")
                    danger: true
                    enabled: !!page.receipt.id
                    onClicked: {
                        if (page.shell.cmd("forceDeleteMessage", {id: page.receipt.id, sender: page.receipt.sender}) !== false) {
                            deleteConfirm.close();
                            receiptDialog.close();
                        }
                    }
                }
            }
        }
    }
}
