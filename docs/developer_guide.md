# LinkDesk 开发者手册

LinkDesk 1.2.8 的 Android、Windows 桌面、Linux 桌面与 Linux 无头服务共用收发引擎。安装、首次配对与用户设置见[项目首页](../README.md)，发行包和实测范围见[1.2.8 发布与验收](release-1.2.8.md)。除非另有说明，命令均在仓库根目录执行。

[工程目录](#工程目录与阅读路线) · [构建环境](#构建与本地调试) · [桌面与服务入口](#应用入口工作线程和桌面界面) · [网络与传输](#网络协议与文件传输) · [维护与调试](#维护与调试) · [选择测试](#为改动选择测试) · [打包发布](#构建发布包并验证安装)

## 工程目录与阅读路线

| 目录或文件 | 代码放在哪里，改动从哪里开始 |
| --- | --- |
| [CMakeLists.txt](../CMakeLists.txt) | 先选操作系统的密钥保护实现，再组合核心库、可执行文件和界面资源，末尾注册测试。Linux 的安装目标还会放置启动菜单、图标和用户服务。 |
| [app/](../app/) | `main.cpp` 选 GUI 或无头入口并创建引擎线程。`AppController` 连接 QML 与引擎，`Engine` 打开资料并分派命令。`LinuxServer` 接受本机管理命令，`WallpaperBlurProvider` 为软件渲染提供背景图。 |
| [ui/](../ui/) | [qml/](../ui/qml/) 保存实际运行的页面与控件，[i18n/](../ui/i18n/) 保存桌面文案、动态提示和翻译，[assets/](../ui/assets/) 保存品牌图标和空会话箭头。修改窗口从 `Main.qml` 开始，修改发送按钮从 `ChatPage.qml` 开始。 |
| [core/](../core/) | [network/](../core/network/) 管身份、套接字和 TLS，[protocol/](../core/protocol/) 管帧格式，[topology/](../core/topology/) 汇总签名的网络信息，[routing/](../core/routing/) 选择路径，[services/](../core/services/) 沿路径建流、转发，[transfer/](../core/transfer/) 接受收发任务并保存进度与回执。 |
| [platform/](../platform/) | [Android](../platform/android/) 处理 Keystore 密钥、系统分享、文件选择、共享存储授权和目录打开。[Windows](../platform/windows/) 使用 DPAPI 并嵌入 EXE 图标，[Linux](../platform/linux/) 使用密钥环或口令文件。平台相关的文件刷盘与改名代码位于传输模块。 |
| [scripts/](../scripts/) | [build.ps1](../scripts/build.ps1) 配置、编译和测试 Windows。[package.ps1](../scripts/package.ps1) 部署 Qt 并制作离线安装包。[package-appimage.sh](../scripts/package-appimage.sh) 组装 Linux 镜像。[generate-icon.py](../scripts/generate-icon.py) 把 SVG 渲染成 Windows 使用的多尺寸 ICO。 |
| [packaging/](../packaging/) | [windows/](../packaging/windows/) 保存 Windows 安装器及旧卸载记录迁移逻辑。[linux/](../packaging/linux/) 提供 AppImage 入口、QML 部署脚本、桌面菜单及 systemd 单元，[arch/](../packaging/arch/) 提供原生包配方。安装核查脚本和第三方组件说明也在本目录。 |
| [tests/](../tests/) | 顶层 C++ 文件按模块测试，Python 和 PowerShell 驱动多个真实进程。[qml/](../tests/qml/) 用可替换的后台快照测试输入、渲染和点击。[TestCredential.h](../tests/TestCredential.h) 给 Linux 的 C++ 测试提供临时身份凭据。 |
| [docs/](./) | [用户指南](user-guide.md)涵盖安装后的设置和常见问题。各版本发布记录列出适用平台、校验值和测试范围。 |
| 格式与生成目录 | [.clang-format](../.clang-format) 和 [.qmlformat.ini](../.qmlformat.ini) 定义代码排版，[.gitattributes](../.gitattributes) 为 Linux 启动脚本、服务与打包文件保留 LF。[.gitignore](../.gitignore) 将 `build*/`、`dist/`、`out/` 和本地测试资料 `profiles/` 排除在版本控制之外。 |

从 [ChatPage.qml](../ui/qml/ChatPage.qml) 的 `send()` 看收件人如何传入，从 [Engine.cpp](../app/Engine.cpp) 的 `sendDraft` 看任务如何入队，再看 [TransferService.cpp](../core/transfer/TransferService.cpp) 的 `checkpoint()` 和 `publish()`。最后回到 [MessageTile.qml](../ui/qml/MessageTile.qml) 看“已送达”何时出现。需要追查中继或续传时，可对照下文的 A、B、C 投递过程。

## 构建与本地调试

[CMakeLists.txt](../CMakeLists.txt) 要求 CMake 3.24 或以上、C++17 和 OpenSSL 3 开发库。桌面程序使用 Qt 6.5 或以上版本，Android 使用 Qt 6.11 或以上版本。三个平台共用 Core、Network、Sql、Concurrent、Gui、Quick、Qml 和 QuickControls2，桌面程序另用 Widgets。启用桌面测试时还需要 Qt Test 和 `qmltestrunner`，Linux 另需 Python 3。三个平台均构建 `LinkDesk` 和 `linkdesk_core`，Linux 可执行文件名为 `linkdesk`。

### Windows x64

示例使用 PowerShell 7、Qt 6.11.2 MinGW x64、GCC 13.1、Qt 安装目录下的 CMake 和 Ninja，以及 MSYS2 UCRT64 的 OpenSSL 开发头文件、导入库和 DLL。脚本默认路径为 `C:\Qt\6.11.2\mingw_64`、`C:\Qt\Tools\mingw1310_64`、`C:\Qt\Tools`、`C:\msys64\ucrt64`。可按本机环境传 `-QtKit`、`-Compiler`、`-ToolsDir`、`-OpenSsl`。

```powershell
pwsh -File scripts/build.ps1 -BuildDir build-win -Test
```

脚本生成 Release 配置、以 8 路并行编译、将两份 OpenSSL DLL 复制到 `build-win`，并在传入 `-Test` 时执行 CTest。`crypto-headers/openssl` 是指向 OpenSSL 头文件的目录联接。更换 Qt 套件、编译器或 OpenSSL 路径时使用新的 `-BuildDir`，避免沿用先前的 CMake 缓存和头文件联接。脚本退出时会恢复调用者的 `PATH`。开发机从构建目录启动程序时，需让 Windows 能找到该 Qt 套件和 MinGW 的 DLL。分发运行使用下文的便携目录。

### Linux x86-64

Arch 原生开发环境可用 `cmake ninja gcc openssl qt6-base qt6-declarative qt6-svg qt6-tools libsecret python`。桌面会话需要字体、可用的 Wayland 或 X11 平台插件。默认桌面身份存储需要可用的 Secret Service。运行中文界面测试前建议安装支持中文的字体，如 `noto-fonts-cjk`。Linux CTest 使用临时凭据和离屏 Qt 平台，可在无桌面构建机运行。自装 Qt 可在配置时传 `-DQt6_ROOT=/实际的/Qt/套件目录`。

```bash
cmake -S . -B build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build-linux
ctest --test-dir build-linux --output-on-failure
./build-linux/linkdesk --headless --version
```

调试 C++ 时另建构建目录，将 `CMAKE_BUILD_TYPE` 设为 `Debug`。Qt 资源由 CMake 嵌入可执行文件，改动 QML、图标或 `ui/i18n/*.qm` 后须重新构建。`DesktopUiTest` 直接从 `tests/qml` 加载用例，因此发布前还应启动部署目录或实际安装目录中的程序。

### Android 手机和平板

Windows 构建机使用 Qt 6.11.2 的 Windows 宿主工具、Android 目标套件、JDK 21、Android SDK 36、Build Tools 36.0.0 和 NDK r27c（27.2.12479018）。每个目标架构另需 OpenSSL 3 的头文件、用于链接的库以及随 APK 分发的 `libssl_3.so` 和 `libcrypto_3.so`。两个目标分别是实体手机/平板常用的 `arm64-v8a` 和电脑模拟器常用的 `x86_64`。[Qt 6.11 Android 环境要求](https://doc.qt.io/qt-6.11/android-configure-dev-environment.html)

为每个 ABI 准备一套用对应 NDK 工具链编译的 [OpenSSL 3.5.9](https://github.com/openssl/openssl/releases/tag/openssl-3.5.9)。用 `-OpenSsl` 传入根目录，根目录放置 `LICENSE.txt` 以及 `arm64-v8a/`、`x86_64/` 两个子目录。每个子目录应包含 `include/openssl/` 和 `lib/`，后者提供链接时使用的 `libssl.so`、`libcrypto.so` 以及运行时使用的 `libssl_3.so`、`libcrypto_3.so`。确保库的依赖名称与 APK 内的文件名一致。

首次在自己的构建机上运行时，若还没有签名文件，给下面的构建命令加上 `-InitializeSigningKey`。用自有签名生成的 APK 无法覆盖安装其他签名的同包名应用。

运行下列命令可构建两个签名 Release 包。默认输出在 `dist/android/`，每个包包含相应的 Qt 插件和 OpenSSL。SDK、Qt、JDK、OpenSSL 及签名文件的位置均可通过脚本参数指定。只需其中一种架构时传 `-Abi x86_64` 或 `-Abi arm64-v8a`。[Android 构建脚本](../scripts/build-android.ps1)

```powershell
pwsh -File scripts/build-android.ps1
adb -s emulator-5554 install -r dist/android/LinkDesk-1.2.8-android-x86_64.apk
adb -s emulator-5554 shell am start -n org.linkdesk.app/.LinkDeskActivity
```

首次为自己的发行版本建立签名时显式传 `-InitializeSigningKey`。后续更新同一个包名时复用同一签名。默认私钥位于当前用户的 `%LOCALAPPDATA%\LinkDesk\AndroidSigning\release.p12`，口令由该 Windows 用户的 DPAPI 保护。迁移构建机时需要同时备份密钥库和可恢复的口令。版本名称来自 CMake，1.2.8 对应 Android `versionCode=10208`。

**从分享入口追到回执。** [LinkDeskActivity.kt](../platform/android/src/org/linkdesk/app/LinkDeskActivity.kt) 接收分享和系统文件选择器结果。[MobileDraft.kt](../platform/android/src/org/linkdesk/app/MobileDraft.kt) 用 SQLite 留存草稿和导入进度，在临时授权有效时把原始字节写入应用私有目录。`AndroidDraft` 在 Qt 主线程把状态交给会话页，点发送后沿 `Engine::command("sendDraft")` 入队。草稿的提交 UUID 也是发送方的消息 UUID。进程在提交后退出时，恢复流程可先查询原消息，再决定是否清空已提交的草稿。分享源只有在草稿、各范围发件和历史均释放引用后才回收。[Qt 桥接](../platform/android/androiddraft.cpp) · [传输服务](../core/transfer/TransferService.cpp)

## 应用入口、工作线程和桌面界面

QML 页面决定发送哪个命令，`AppController` 处理剪贴板、文件管理器等平台操作，`Engine` 把业务命令交给核心服务，再把结果汇总成界面使用的快照。无头实例也使用这个引擎，可用它对照同一操作在后台产生的结果。

### 从启动参数到第一帧

1. [app/main.cpp](../app/main.cpp) 先解析运行方式。桌面使用 `QApplication`，`--headless` 使用 `QCoreApplication`，帮助、版本及 Linux 管理命令也能在没有图形会话时运行。桌面按资料根路径和范围名计算窗口标识，再次打开同一实例会通过 `QLocalSocket` 唤回原窗口。
2. 主线程创建 `QThread`，把 `Engine` 移入工作线程，然后用 `Qt::BlockingQueuedConnection` 等待 `Engine::open()` 完成。引擎读取根目录的主范围名，其他范围进入 `scopes/<范围名的 SHA-256>/`。它先取得范围内的 `engine.lock`，载入 `settings.json`，再按 `Transport → TransferService → Topology → Router` 的顺序创建对象。范围之间共用资料根目录的设备身份，各自保存邻居、规则和任务。如果配置要求监听而绑定失败，桌面会保留设置入口供用户修正，无头实例会报告启动失败。[Engine 声明](../app/Engine.h) · [Engine::open 与 listen](../app/Engine.cpp)
3. 桌面创建 `AppController`，在首次显示前同步取得初始快照。`QQmlApplicationEngine` 注册名为 `app` 的上下文对象和 `wallpaperblur` 图片提供者，向根窗体传入托盘可用状态，然后加载 `qrc:/ui/qml/Main.qml`。窗口和托盘运行在主线程，套接字、数据库连接和调度计时器归引擎工作线程所有。退出事件循环后，`main` 调用 `worker.quit()` 和 `worker.wait()` 收尾。[桌面入口](../app/main.cpp) · [主窗口](../ui/qml/Main.qml)

### 命令、返回值与状态刷新

以发送文件为例，沿以下顺序设置断点，即可区分草稿没提交、发件箱没受理和对方尚未收到。

| 位置 | 运行时发生的事 |
| --- | --- |
| [ChatPage.qml](../ui/qml/ChatPage.qml) 的 `send()`、`submit()` | 页面检查收件人和草稿。正文超过 65,536 个 UTF-8 字节时，页面让用户选择按文本附件发送。`submit()` 把 `recipients`、`text`、`files`、`textAsFile` 交给 `shell.cmd("sendDraft", …)`，本地命令成功后才清空草稿。 |
| [Main.qml](../ui/qml/Main.qml) 的 `cmd()`，再到 [AppController.h](../app/AppController.h) 和 [AppController.cpp](../app/AppController.cpp) 的 `command()` | `shell` 是主窗口，`backend` 默认指向 `app`。控制器用阻塞队列调用工作线程里的 `Engine::command()`，把返回值交还页面。引擎返回的错误通过 `notice` 显示。剪贴板、打开附件或收件目录、打开另一范围窗口以及退出程序由控制器在 GUI 一侧处理。 |
| [Engine.cpp](../app/Engine.cpp) 的 `sendDraft` 分支 | 引擎按 UUID 去重、检查目标、将本地文件 URL 还原为路径。若选择文本附件，在当前范围的 `drafts/` 下写入临时 UTF-8 文件，再调用 [TransferService::enqueue](../core/transfer/TransferService.cpp)。返回成功表示已进入本地发件箱，每位收件人的送达结果由后续回执决定。 |
| [Engine.cpp](../app/Engine.cpp) 的 `refresh()`、`state()` | 传输、网络和拓扑变化触发刷新。有快照订阅者时，空闲的单次定时器按 `statusRefreshMs` 设置的间隔（默认 200 ms）发出 `updated(state())`。同一时间段的多次进度更新合并为一份快照。 |
| [AppController.cpp](../app/AppController.cpp) 的 `retranslate()`，再到 [MessageTile.qml](../ui/qml/MessageTile.qml) | 主线程收到快照，更新原始 `m_state`，经 `DisplayText::snapshot()` 生成显示用的 `m_displayState`，发出 `stateChanged` 刷新消息历史，设备或设置变化时再发出 `workspaceStateChanged`。按钮判断使用 `deliveries[].code`，显示文字取 `state`，进度使用对端确认字节数。 |

新增业务命令时，在 `Engine::command()` 校验参数，把实际操作交给拥有数据的服务，再确认 `Engine::state()` 提供了页面需要的字段。快照里的 `channels[].online` 表示已与邻居建立连接（可以经过系统代理），`devices[].online` 还计入拓扑中可达的设备。配对申请的 `pairRequests[].id` 是请求编号，`peerId` 才是设备 UUID。关闭窗口和打开收件目录使用同步的 `desktopSettings` 查询，确保设置保存后立即操作也能读到新值。[快照字段](../app/Engine.cpp) · [控制器入口](../app/AppController.cpp)

[Engine::command](../app/Engine.cpp) 按命令名分派请求。维护一个命令时，可以用下表直接找到读写同一份数据的分支。

| 命令组 | 入口与归属 |
| --- | --- |
| 查看状态与设置 | `state` 获取完整快照，`desktopSettings` 读取关闭偏好、当前收件目录和内置收件目录。`saveLocal` 校验并保存本范围的设置，收件目录与配额由 TransferService 持久化。 |
| 身份、通道与审批 | `inspectCard` 预览卡片，`pairAddress/createInvite/requestPair/answerPair` 处理配对。`addChannel/removeChannel/blockChannel` 管理直接通道，`removeDevice` 同时撤销本机对该设备的信任，`saveChannel/saveChannelDefaults` 更新策略。`addChannelPath/saveChannelPath` 管理单条通道的端点和[系统代理开关](#按通道使用系统代理)。`setAutoAccept` 单独管理附件审批。 |
| 连通性与路由 | `testConnection` 检测所选通道的主动拨号能力，`connectChannel` 请求拨号。仅连入通道等待对端连接。`probe` 发起拓扑探测，`saveRoute` 保存该范围发往某目标的路径规则并唤醒等待的任务。 |
| 会话与设备显示 | `saveGroup/deleteGroup` 管理收件人组合，`setDeviceIcon` 更换或恢复图标。`sendDraft` 入队，`accept` 答复附件邀约，`retry/pause/cancel` 针对指定收件人操作。 |
| 收件文件检查 | `scanInbox` 请求检查登记的收件文件，`flattenInbox` 还会把校验通过的旧版收件移到各自原收件根目录。两条命令均异步执行，状态变化由快照送回界面。 |
| 清理 | `clearHistory` 隐藏可清理的记录，`forceDeleteMessage({id,sender})` 和 `forceClearHistory({})` 移除当前范围的消息并停止未完成任务，`removeReceived` 清理登记的收件文件，`clearCache` 按路径保留仍被草稿或消息引用的文件。 |

普通进度刷新拆成两条界面通知。控制器保留完整翻译后快照用于消息历史，并另行比较去掉 `messages` 的 `workspaceState`，后者变化时才通知设备图、设置与收件申请。时间线、附件和投递列表用稳定业务编号同步行，避免更新字节数时重建异步图片、丢失焦点或把历史滚回底部。更改消息编号规则时，应同时验证不同发送者使用相同编号的情况。[控制器](../app/AppController.cpp) · [列表模型](../ui/qml/SnapshotListModel.qml) · [桌面界面回归](../tests/qml/tst_desktop.qml)

### 三项刷新间隔

[RefreshInterval.qml](../ui/qml/RefreshInterval.qml) 每次通过 `saveLocal` 提交一个字段。引擎的 `refreshRules` 校验整数及范围，`applyRefreshIntervals()` 将当前网络范围的 `settings.json` 配置应用到运行中的定时器。旧配置缺少的字段使用默认值。无头实例也可提交下表范围内的整数，界面会保留未列在预设选项中的值。[设置解析与应用](../app/Engine.cpp#L372)

| 设置位置 | 字段及允许值 | 默认行为 |
| --- | --- | --- |
| 本机设置 → 本机配置 → 界面状态刷新间隔 | `statusRefreshMs`，100–2000 毫秒 | 200 毫秒。合并传输进度变化与引擎快照更新。 |
| 本机设置 → 本机存储 → 收件文件检查间隔 | `inboxScanSeconds`，1–3600 秒，0 关闭 | 每 10 秒检查一次。关闭后，启动检查和“立即检查”仍可用。 |
| 设备网络 → 定时探测间隔 | `topologyRefreshSeconds`，30–86400 秒，0 关闭 | 默认关闭。启用后可能唤起按需通道并产生网络流量。 |

[传输服务定时器](../core/transfer/TransferService.cpp#L2390) 控制界面进度通知和收件检查。调整它们不会改变心跳、网络超时或接收端断点提交的周期。[拓扑定时器](../core/topology/Topology.cpp#L255) 在新一轮探测开始时重新计时。已有探测进行或未配置邻居时跳过定时发起。关闭定时探测后仍可手动探测，重连后的补探测也保留。

### 按界面功能定位 QML

| 要改的功能 | 对应文件和修改入口 |
| --- | --- |
| 窗口、侧栏、收件人和关闭行为 | [Main.qml](../ui/qml/Main.qml) 持有当前页、下一次发送的收件人及历史过滤条件。`toggleSidebar()`、`resizeSidebar()` 管理侧栏宽度和折叠。[GroupEditor.qml](../ui/qml/GroupEditor.qml) 管理收件人组合。[CloseWindowDialog.qml](../ui/qml/CloseWindowDialog.qml) 处理关闭、托盘及记住选择，真正隐藏窗口或退出由 `Main.finishClose()` 执行。 |
| 会话时间线、接收审批、粘贴和回执 | [ChatPage.qml](../ui/qml/ChatPage.qml) 处理选文件、拖放、粘贴和待收件列表。`showReceipt()` 按消息 ID 打开逐收件人的回执。[MessageTile.qml](../ui/qml/MessageTile.qml) 绘制单条消息、图片和附件，发出详情信号并调用复制命令。图像像素和可粘贴到文件管理器的文件 URL 由 [AppController.cpp](../app/AppController.cpp) 写入系统剪贴板。 |
| 本机设置、配对、通道、转发和存储 | [SettingsPage.qml](../ui/qml/SettingsPage.qml) 用 `section` 切换页面。“设备与通道”中的添加设备弹窗按地址发起配对走 `pairAddress`，一次性邀请走 `requestPair`，导入身份卡走 `addChannel`。[PairRequestDialog.qml](../ui/qml/PairRequestDialog.qml) 绑定首个待审请求，按请求编号回复 `answerPair`。[ChannelEditor.qml](../ui/qml/ChannelEditor.qml) 保存单个通道或默认策略，[PolicySummary.qml](../ui/qml/PolicySummary.qml) 展示本端、对端及按方向计算的生效规则。 |
| 设备网络、路由及设备图标 | [NetworkPanel.qml](../ui/qml/NetworkPanel.qml) 将在线设备排成节点图，自动视图从 10 台在线设备起切换为矩阵。`point()` 同时供连线绘制、边命中和节点定位使用。`graphFrame` 以 16∶9 为基准，按一至三行节点的最小高度增高。卡片间至少留 40 个逻辑像素。四节点菱形放不下时改排四角，五个以上节点使用可滚动的椭圆布局。`choose()` 加载所选设备的路由草稿，`saveRoute` 提交规则。[DeviceIcon.qml](../ui/qml/DeviceIcon.qml) 在自定义图片加载完成时替换平台图形，供设备网络、收件人和通道列表共用。[Glyph.qml](../ui/qml/Glyph.qml) 绘制平台轮廓、未知设备的通用图标及操作图标。 |
| 主题、字体、语言和会话壁纸 | [ThemePage.qml](../ui/qml/ThemePage.qml) 通过 `saveLocal` 提交选项。[Appearance.qml](../ui/qml/Appearance.qml) 从模式、主题色和字号计算控件使用的颜色及尺寸。[ChatBackground.qml](../ui/qml/ChatBackground.qml) 供主题预览和会话共用，硬件渲染用 `MultiEffect`。软件渲染通过 [WallpaperBlurProvider.h](../app/WallpaperBlurProvider.h) 和 [WallpaperBlurProvider.cpp](../app/WallpaperBlurProvider.cpp) 异步读取本地文件，居中裁切、缩放后依次做横向与纵向高斯卷积。 |
| 共用控件 | [ActionButton.qml](../ui/qml/ActionButton.qml) 管理按钮文字、图形、焦点和悬停，[AppToolTip.qml](../ui/qml/AppToolTip.qml) 管理提示外观。[FluentTextField.qml](../ui/qml/FluentTextField.qml) 与 [FluentTextArea.qml](../ui/qml/FluentTextArea.qml) 共用 [FluentInputBackground.qml](../ui/qml/FluentInputBackground.qml) 的悬停和聚焦底边。[FormField.qml](../ui/qml/FormField.qml) 组合标签与输入项。[FluentComboBox.qml](../ui/qml/FluentComboBox.qml)、[FluentSwitch.qml](../ui/qml/FluentSwitch.qml)、[FluentCheckBox.qml](../ui/qml/FluentCheckBox.qml) 分别管理选择器、开关和复选框。[Sheet.qml](../ui/qml/Sheet.qml) 提供表单与确认弹窗的标题、遮罩和布局。 |

排查“设备图标只在一个页面更新”时，看同一 UUID 的 `devices[]` 和 `channels[]` 是否都带有 `platform`、`customIcon`，再看 `DeviceIcon` 内部的 `Image.status`。导入时，`Engine::command("setDeviceIcon")` 读取本地 PNG、JPEG、BMP 或 ICO，写成最长边不超过 256 像素的 PNG。在当前范围的 `device-icons/` 下，文件名由设备 UUID 和图片摘要组成。`settings.json` 的 `deviceIcons` 保存摘要。恢复平台图标使用空的 `source`。[导入与快照](../app/Engine.cpp) · [图标回归](../tests/qml/tst_desktop.qml)

### 翻译、图标与 Qt 资源

- 页面里的固定文字使用 `qsTr()`。后端产生的提示在 [runtime_messages.inc](../ui/i18n/runtime_messages.inc) 中用 `QT_TRANSLATE_NOOP("Runtime", …)` 标记。[displaytext.h](../ui/i18n/displaytext.h) 和 [displaytext.cpp](../ui/i18n/displaytext.cpp) 负责语言标识归一化、含参数旧提示的匹配，以及快照展示字段的翻译。新增状态时保留原始代码、设备名、消息正文和路径，将需要翻译的显示字段接入 `DisplayText::snapshot()`。
- 简体中文使用源码文字，正體中文、英语和日语分别在 [zh_TW.ts](../ui/i18n/zh_TW.ts)、[en.ts](../ui/i18n/en.ts)、[ja.ts](../ui/i18n/ja.ts) 中维护。使用 Qt 的 `lupdate` 提取新文案时同时扫描 `ui/qml` 和 `ui/i18n/runtime_messages.inc`。编辑译文后，用 `lrelease` 更新同名的 [zh_TW.qm](../ui/i18n/zh_TW.qm)、[en.qm](../ui/i18n/en.qm)、[ja.qm](../ui/i18n/ja.qm)，再构建程序。语言变更后，`main.cpp` 中的 `Translations::select()` 加载对应语言的 Qt 与应用译文，`qml.retranslate()` 刷新已打开的页面。
- [CMakeLists.txt](../CMakeLists.txt) 中的 `qt_add_resources(LinkDesk "interface" …)` 收集顶层 `ui/qml/*.qml`、根目录的 `LICENSE`、当前平台应用图标、空会话提示箭头和三个 QM 文件。新增非 QML 资源时在资源列表登记。应用图标源图为 [LinkDesk.svg](../ui/assets/LinkDesk.svg)，Windows 的多尺寸 [LinkDesk.ico](../ui/assets/LinkDesk.ico) 可用 `uv run scripts/generate-icon.py` 从该 SVG 重新生成。[图标生成脚本](../scripts/generate-icon.py)[LinkDesk.rc.in](../platform/windows/LinkDesk.rc.in) 把图标和 CMake 项目版本嵌入 EXE。Linux 安装目标把 SVG 放入桌面图标目录。空会话提示使用单独的 [setup-arrow.svg](../ui/assets/setup-arrow.svg)。

### Linux 服务及设备身份的操作系统差异

| 入口 | 使用方式和排查位置 |
| --- | --- |
| Windows 无头管道 | `--headless --stdio` 进入 [main.cpp](../app/main.cpp) 的 `startConsole()`。独立线程逐行读标准输入，将 `action` 和 `args` 交给工作线程里的引擎，标准输出逐行返回 `id`、`result`、`error`。EOF 或 `quit` 结束事件循环。可参考 [Windows 端到端测试](../tests/windows_e2e.py) 的 `Node.command()`。 |
| Linux 无头服务及本机命令 | [LinuxServer.h](../app/LinuxServer.h) 和 [LinuxServer.cpp](../app/LinuxServer.cpp) 使用 `signalfd` 处理退出信号，可用非阻塞标准输入或仅本用户可访问的 Unix 套接字收命令。`--command` 连接运行中的本机服务，默认路径为 Qt 的 `RuntimeLocation/linkdesk/control.sock`。文件互传仍走 `Transport` 的网络监听。遇到管理连接错误，可先核对启动时的 `--socket`、父目录的所有者和写权限。[服务运行说明](linux-server.md) · [LinuxServerTest](../tests/linux_server.py) |
| Windows 设备身份 | [platform/keyprotection.h](../platform/keyprotection.h) 定义 `protect/unprotect` 与平台文件名。[Windows 实现](../platform/windows/keyprotection.cpp) 调用当前用户上下文的 DPAPI，身份存入资料根目录的 `identity.dpapi`。解封失败会返回 Win32 错误码，排查时核对运行账户和原资料。设备身份的生成、载入与文件提交在 [identity.cpp](../core/network/identity.cpp)。 |
| Linux 设备身份 | [Linux 实现](../platform/linux/keyprotection.cpp) 按 `identity.linux` 的文件头选择解封方式。默认桌面路径通过 `secret-tool` 访问 Secret Service，资料文件保存钥匙串条目标识。指定 `LINKDESK_PASSPHRASE_FILE` 或 systemd 的 `linkdesk-passphrase` 凭据时，使用 PBKDF2-HMAC-SHA256 派生密钥，以 AES-256-GCM 封存。服务启动失败时检查凭据来源、普通文件所有者及权限，或桌面钥匙串是否可用。[服务凭据示例](linux-server.md) |

### 从附件定位到文件夹

[MessageTile.qml](../ui/qml/MessageTile.qml) 通过 `openContainingFolder` 传入单个附件的 `path`。消息只有一份附件且没有正文时用 `messageFolder`，混合消息和多附件用每行的 `attachmentFolder`。控制器在点击时检查文件是否存在。桌面用 `QUrl::fromLocalFile` 把父目录交给系统，`openFile` 仍打开文件本身，`openInbox` 则打开当前设置的收件根目录。

Android 的 `local.defaultInbox` 指向当前范围资料目录下的 `Inbox`。内置目录无需存储授权。用户在“本机设置”主动申请外部存储权限，Android 9/10 申请读写权限，Android 11 及以上由“授权管理所有文件”打开系统授权页。[LinkDeskActivity.kt](../platform/android/src/org/linkdesk/app/LinkDeskActivity.kt) 在回到前台时重新检查授权状态。

[AndroidInboxPicker.qml](../ui/qml/AndroidInboxPicker.qml) 通过 [AndroidDraft](../platform/android/androiddraft.cpp) 调用 [AndroidStorage.kt](../platform/android/src/org/linkdesk/app/AndroidStorage.kt)，允许选取或新建本机共享存储目录。Android 9/10 枚举主存储，11 及以上还可列出已挂载且可识别的其他卷。路径检查排除符号链接、`Android/data` 和 `Android/obb`。切换目录后，新收件和失败或取消后重新接单的附件使用当前目录。已收文件和正在续传的任务保留原路径。[外部目录保存与重试](#外部目录保存与重试)

[AppController::openAndroidFolder](../app/AppController.cpp#L80) 对外部目录先尝试用 `DocumentsContract.buildDocumentUri` 和 `ACTION_VIEW` 打开系统或第三方文件管理器。系统没有合适的目录处理程序时，和内置目录一样，控制器用 `attachmentFolderRequested` 把普通文件列表与选中项传给 [Main.qml](../ui/qml/Main.qml)。分享单个文件时，Qt 的 [FileProvider](https://developer.android.com/reference/androidx/core/content/FileProvider) 或 [VolumeFileProvider.kt](../platform/android/src/org/linkdesk/app/VolumeFileProvider.kt) 提供文件 URI，只临时授权接收应用读取选中的文件。

### 验证界面修改

从仓库根目录用 `ctest --test-dir build -R DesktopUiTest --output-on-failure` 运行桌面 QML 回归。`DesktopUiTest` 直接读源码目录的 QML，使用离屏平台及软件渲染。发布程序读取上次构建嵌入的 QRC。源码测试已通过但安装版画面仍旧时，先比较可执行文件，再核对资源登记和实际部署的 Qt 插件。[测试注册与资源编译](../CMakeLists.txt)

| 要验证的问题 | 已有测试入口 |
| --- | --- |
| 设备列表与图标、侧栏伸缩、配对弹窗、节点与连线点击 | [tst_desktop.qml](../tests/qml/tst_desktop.qml) 提供可替换的 `backend` 与快照，可分别检查命令参数、几何和渲染像素。涉及托盘、原生文件选择或焦点时，在独立资料上补做系统窗口验证。 |
| 消息状态、复制与文件夹按钮 | [tst_messagetile.qml](../tests/qml/tst_messagetile.qml) 验证按钮位置、点击和消息记录，[ClipboardTest.cpp](../tests/ClipboardTest.cpp) 验证剪贴板内容、文件 URL、附件父目录与默认收件目录。[tst_android.qml](../tests/qml/tst_android.qml) 检查私有目录选中项、分享命令、外部目录选择和文件管理器不可用时的内置列表。 |
| 窄屏拓扑与设备删除 | [tst_nodegraph.qml](../tests/qml/tst_nodegraph.qml) 检查 320 和 360 宽度下的节点间距、本机可见性、三角形各边的点击结果，以及撤销配对后的网络图与收件人列表。 |
| 刷新间隔 | [tst_refreshinterval.qml](../tests/qml/tst_refreshinterval.qml) 验证预设、自定义值及保存失败后的显示。 |
| 输入框与下拉选择器 | [tst_invitationinput.qml](../tests/qml/tst_invitationinput.qml) 检查输入背景、悬停与焦点，[tst_fluentcombobox.qml](../tests/qml/tst_fluentcombobox.qml) 检查选项、弹层和对比度。 |
| 引擎命令或资料重启后结果不同 | [EngineTest.cpp](../tests/EngineTest.cpp) 直接创建临时引擎资料并调用命令。对照无头 `state` 返回的原始字段与 `AppController.state` 的显示副本，可以判断问题出在状态组装、翻译还是页面绑定。 |

## 网络协议与文件传输

```mermaid
flowchart LR
    UI["QML 页面"] --> Controller["AppController"]
    Controller --> Engine
    CLI["标准输入 / Linux 管理套接字"] --> Engine
    Engine -->|enqueue| Transfer["TransferService"]
    Transfer -->|outgoing| Router
    Topology -->|已验证的网络图| Router
    Router -->|发往下一跳| Transport
    Transport -->|received| Router
    Router -->|终端交付| Transfer
```

### 核心模块的接口与实现

文件摘要和收件校验交给 `QtConcurrent`。线程池任务接收路径、长度等值副本。完成后由引擎线程上的 `QFutureWatcher` 更新 SQLite 并推进投递。[引擎初始化](../app/Engine.cpp#L232) · [文件摘要任务](../core/transfer/TransferService.cpp#L1096)

| 要改的行为 | 先读的接口与实现 | 应保留的调用约定 |
| --- | --- | --- |
| 设备编号、证书、公钥指纹 | [Identity 接口](../core/network/identity.h) · [生成与装载](../core/network/identity.cpp#L95) | `idFromCertificate()` 从自签证书得到 UUID，`fingerprintOf()` 对公钥的 SPKI 编码取 SHA-256。显示名称和 IP 都可改变。 |
| 配对、拨号、保活、断线 | [Transport 接口](../core/network/transport.h) · [套接字握手](../core/network/transport.cpp#L457) | `ready(id)` 表示 TLS、HELLO 和连接仲裁完成。`received(id, frame)` 给出当前直邻的 UUID。 |
| 在线成员、邻边与探测轮次 | [Topology 接口](../core/topology/Topology.h) · [快照与验签](../core/topology/Topology.cpp#L138) | `known()` 保留历史来源，已撤销配对的来源仅在本轮成员中可见。`graph()` 依据成员、在线直邻和相互匹配的指纹生成网络图。`Router::configureGraph()` 再从选路候选中排除已撤销的节点。 |
| 判定线路与限额 | [Routes 接口](../core/routing/Routes.h) · [选路实现](../core/routing/Routes.cpp#L81) | `select()` 输入图、目标规则、单项类别和完整大小，输出 UUID 路径和原因。Router 按选定线路请求下一跳连接。 |
| 发起路由、转交数据与回执 | [Router 接口](../core/services/Router.h) · [信号接线](../core/services/Router.cpp#L21) | `sendFrame()` 消费传输层的 `outgoing` 信号，`receive()` 消费直邻帧。终端在 `deliver()` 把真实业务对端交给传输层。 |
| 编解码与端到端加密 | [wire 接口](../core/protocol/wire.h) · [帧解码](../core/protocol/wire.cpp#L84) · [TlsTunnel 接口](../core/network/tlstunnel.h) · [内层 TLS](../core/network/tlstunnel.cpp#L90) | `wire::next()` 处理半帧和粘包。`TlsTunnel` 用内存 BIO 连接 OpenSSL 与路由器，两端各自验证对方的公钥。 |
| 收发任务、文件和历史 | [TransferService 接口](../core/transfer/TransferService.h) · [实现](../core/transfer/TransferService.cpp) | 本机入队后即可返回消息编号。送达状态由收件端完成文件提交后发出的最终回执驱动。 |

### 一份文件从发送到送达

以 A 向 C 发送附件、B 担任中继为例。排查一次投递时，先从 `state.messages` 找出消息编号和单项编号，再按收件人 C 找投递记录。路由会话号 `sid` 可随断线重建，原消息和单项编号会继续使用。[入队](../core/transfer/TransferService.cpp#L1022) · [路由会话结构](../core/services/Router.h)

1. **A 入队。** `Engine::command("sendDraft")` 整理接收名单与附件路径，调用 `TransferService::enqueue()`。同一事务写入一条消息、正文或附件对应的各个单项，以及每个单项发给每位收件人的投递行。正文按 UTF-8 计，最多 64 KiB。每条消息最多 64 个附件、256 位收件人。附件登记原绝对路径、大小和修改时间，`prepareSource()` 在后台计算 SHA-256。源文件在投递期间仍要保持可读。[命令入口](../app/Engine.cpp) · [入队与源文件准备](../core/transfer/TransferService.cpp#L1022)
2. **A 建路。** `TransferService::State::schedule()` 为已准备好的单项发出 `OFFER`。`Router::sendFrame()` 调用 `Routes::select()`，签署包含 `sid`、范围、整条路径、单项编号、类别、总长和有效期的 `OPEN`。每一跳核对来源签名、上一跳、路径位置及本机权限。B 还要允许原始发件人 A 向最终收件人 C 转发。A 和 C 互相持有可信终端证书，沿 A—B—C 建立内层 TLS。B 只传递 `BYTES` 密文。路径只有两台且不限速时，`DIRECT` 复用已有的直邻 TLS。限速直连也走内层 TLS。两个 1.2.8 端点直连时，签名声明包含接收时钟编号，截止值按该连接的单调时间计算。旧端和多跳路径使用 UTC。[传输计时](linux-hpc.md#时钟偏差与等待连接) · [建路](../core/services/Router.cpp#L195) · [接入检查](../core/services/Router.cpp#L303) · [加密与解密](../core/network/tlstunnel.cpp#L139)
3. **C 决定接收。** `Router::deliver()` 将 A 的 UUID 传给 `TransferService::receive()`。`State::offer()` 以来源和单项编号查重，核对原消息、类别、大小、摘要。正文和已设置自动接收的来源可直接进入 `admit()`。其他附件回复 `WAIT`，待 `decide()` 处理。接单时检查暂存配额和所选卷的可用空间，在本机分配的目录创建 `.incoming-part`，回复 `RESUME` 及已经持久化的偏移。[业务帧交接](../core/services/Router.cpp#L556) · [收件邀请与空间检查](../core/transfer/TransferService.cpp#L1357)
4. **A 发块，C 确认断点。** `sendWindow()` 从已确认位置继续，单个 `DATA` 至多 256 KiB。C 只追加紧接已确认前缀和内存尾部的数据。`checkpoint()` 先写暂存文件并刷盘，再将 `items.prefix` 提交 SQLite，最后发送 `RESUME(at)`。满批、窗口边界和文件末尾可触发提交，小批数据另有 80 ms 定时器。[发送窗口](../core/transfer/TransferService.cpp#L1231) · [确认次序](../core/transfer/TransferService.cpp#L1743)
5. **C 提交，A 记送达。** A 收到等于总长的前缀后发 `FINISH`。C 的 `finish()` 后台复算整份 SHA-256 并核对内容，`publish()` 提交最终文件与收件状态，然后回 `RECEIPT`。A 按自身来源、单项、收件人定位投递并核对回执摘要，才写入 `delivered`。如果回执丢失，C 收到同一 `OFFER` 或 `FINISH` 可重放原回执。群发中另一位收件人的进度独立保留。[终验与发布](../core/transfer/TransferService.cpp#L1592) · [回执处理](../core/transfer/TransferService.cpp#L1795)

### M4A 录音的分类和终验

同一份纯音频录音的扩展名可能被 Qt 识别为 `audio/mp4`，文件头却被识别为 `video/mp4`、`video/quicktime` 或 `video/3gpp`。`isom`、`mp42`、`3gp4` 等容器品牌可用于多种内容。旧版在全部字节落盘后才比对扩展名、文件头和声明类型，因而可能在进度已满时拒收录音。

1. **发件分类。** [fileKind()](../core/transfer/TransferService.cpp#L175) 将后缀为 `.m4a` 的新附件统一声明为 `audio`，忽略后缀大小写。Android 系统分享使用导入后的本地文件路径。`OPEN` 和 `OFFER` 沿用原协议，通道的通用上限和音频上限按每份附件的完整大小分别检查。
2. **收件终验。** [inspectIncoming()](../core/transfer/TransferService.cpp#L246) 调用 [matchesMediaKind()](../core/transfer/TransferService.cpp#L228)，要求 `.m4a` 的声明为 `audio`。若 Qt 将文件头识别为 `audio/mp4` 或非音频类型，或文件以 `ftyp` 块开头，就调用 [hasMp4AudioTracksOnly()](../core/transfer/Mp4Audio.cpp#L81) 核对容器。Qt 能明确识别的其他音频（如裸 AAC）仍走原有类型校验。文件长度和 SHA-256 仍须匹配原声明。
3. **容器边界。** [Mp4Audio.cpp](../core/transfer/Mp4Audio.cpp#L10) 检查 `ftyp`、非空 `mdat` 及 `moov/trak/mdia/hdlr`。至少要有一条 `soun` 音轨，可附带章节、时间码、字幕或元数据。视频、图像、未知轨道和越界块会导致拒收。解析器按块长跳过媒体数据，支持 64 位扩展长度和位于 `mdat` 之后的 `moov`。各层合计最多读取 16,384 个块头。校验范围限于容器结构和轨道类型，不解码音频。
4. **旧版重试。** 先升级收件端。旧发件端已声明 `audio` 时，可在原消息入库后七天内对失败的收件人执行 [retry()](../core/transfer/TransferService.cpp#L1985)。发件端复核源文件摘要，保留 `msg`、`item` 和 `kind`，更换 `attempt`。因类型冲突而拒收时，[receiverError()](../core/transfer/TransferService.cpp#L1461) 已清理暂存文件。收件端重新接单后从零开始，已送达的单项保留原回执。超过重试期时需新建消息。若旧客户端用其他类型发送，升级发件端后新建消息。原单项的类型不能改变。

可用 FFmpeg 生成两份中文名的纯音频样本，分别使用 `isom` 和 `mp42` 容器品牌。将两份录音放在同一条消息中发送，核对每份收件的摘要和最终回执。再把含视频轨的 MP4 文件改名为 `.m4a`，确认接收端拒收。

```sh
ffmpeg -f lavfi -i "sine=frequency=440:duration=1" -c:a aac -brand isom "录音一.m4a"
ffmpeg -f lavfi -i "sine=frequency=880:duration=1" -c:a aac -brand mp42 "录音二.M4A"
```

### 外部目录保存与重试

**为什么收齐字节后仍会报错。** `items.prefix == items.size` 表示收件端已确认全部暂存数据。`finish()` 还要核验长度、类型和 SHA-256，`publish()` 再把文件保存到收件目录并更新 SQLite。旧版的“无法提交收件文件，请检查目录权限和可用空间”出现在终验之后。单凭这条提示无法区分目录授权、文件名长度、空间不足和文件系统不支持指定的改名操作。

Android 共享存储通过 FUSE 处理部分文件操作。以 Android 开源项目（AOSP）的 MediaProvider 为例，[Android 14](https://android.googlesource.com/platform/packages/providers/MediaProvider/+/android-14.0.0_r1/jni/FuseDaemon.cpp#1304) 和 [Android 15](https://android.googlesource.com/platform/packages/providers/MediaProvider/+/android-15.0.0_r1/jni/FuseDaemon.cpp#1351) 首版的 `do_rename()` 遇到非零标志返回 `EINVAL`，其中包括 `RENAME_NOREPLACE`。[Android 16 首版](https://android.googlesource.com/platform/packages/providers/MediaProvider/+/android-16.0.0_r1/jni/FuseDaemon.cpp#1393) 已允许这个标志。具体行为取决于设备上的存储卷和系统组件版本。即使获得“管理所有文件”权限并成功写入暂存文件，最后的改名仍可能失败。

**文件命名。** [boundedName()](../core/transfer/TransferService.cpp#L129) 限制名称长度，保留常规扩展名。协议沿用 120 个 UTF-16 代码单元的上限。最终保存时还按 UTF-8 计算，整个文件名最多 255 字节。重名编号 `(1)`、`(2)` 等放在最后一个扩展名前，必要时缩短主体，保留完整的 UTF-16 代理对。

**保存过程。** [moveToInbox()](../core/transfer/TransferService.cpp#L879) 优先尝试同卷改名，已有同名文件时换下一个编号。在 Linux 和 Android 上，只有新附件处于 `committing` 且改名返回 `EINVAL`、`ENOSYS`、`EOPNOTSUPP`、`EXDEV`、`EPERM` 或 `EACCES` 时，才尝试以下复制流程。正文和“整理旧版收件”不走这个分支。

1. [startInboxCopy()](../core/transfer/TransferService.cpp#L820) 用 `O_CREAT | O_EXCL` 创建新目标，拒绝跟随符号链接。核对文件标识后，把 `target`、`file_key` 和 `local_state='copying'` 写入 `items`。复制期间暂存文件和目标文件同时占用空间。
2. [copyInboxFile()](../core/transfer/TransferService.cpp#L408) 在后台分块复制，刷盘后核对目标长度和 SHA-256，检查目标文件标识并同步目录。引擎再次核对提交状态和目标身份，成功后删除暂存文件。[publish()](../core/transfer/TransferService.cpp#L1667) 登记最终文件和收件状态，再发 `RECEIPT`。
3. 重启时若暂存文件和复制目标都在，程序先重新校验暂存文件。目标标识匹配时逐块对比已复制的前缀，只追加缺失部分。若原目标已被替换或前缀不符，则保留该文件，重新选择可用名称。暂存文件已删除时，程序重新核验已登记的目标文件。[中断恢复](#持久化与中断恢复)

**重新接单。** 发送端在七天内手动重试时，`retry()` 复核源文件并更换 `attempt`。对先前为 `rejected` 或 `cancelled` 的可重试附件，收件端使用当前收件目录，分配新的 UUID 子目录，清空旧 `target`，从零开始。之前隐藏的可重试消息重新出现在会话。已送达项保留回执，断线续传仍使用原文件和断点。[重新接单](../core/transfer/TransferService.cpp#L1357) · [手动重试](../core/transfer/TransferService.cpp#L1985)

**收件提示。** `state.messages[].items[]` 保留 `state` 和 `reason`。`rejected` 同时覆盖主动拒绝和接收出错。`declined=true` 时显示“已拒绝”，其余接收错误显示“接收失败”，具体原因以纯文本列在对应附件下方。[错误分类](../core/transfer/TransferService.cpp#L312) · [消息状态](../ui/qml/MessageTile.qml#L51) · [窄屏与混合收件回归](../tests/qml/tst_messagetile.qml#L121)

### 身份、直邻与网络范围

首次启动由 `Identity::open()` 生成 P-256 密钥与自签 X.509 证书，设备 UUID 写在证书主体的 CN。后续启动核验原证书、有效期、自签名与私钥匹配关系。恢复旧资料时，除了身份文件，还需要原 Windows 用户的 DPAPI 凭据，或创建 Linux 身份时使用的密钥环或口令。[证书核验](../core/network/identity.cpp#L209) · [Windows 密钥保护](../platform/windows/keyprotection.cpp) · [Linux 密钥保护](../platform/linux/keyprotection.cpp)

主范围的配置、邻居和收发数据库在资料根目录，其他范围位于 `scopes/<范围名的 SHA-256>/`。所有范围共用根目录的设备身份，各自持有 `engine.lock`。同一 UUID 可以在两个范围拥有不同的白名单和邻居。身份卡、HELLO、拓扑快照与路由 OPEN 都会核对范围。[范围目录与锁](../app/Engine.cpp#L232) · [直邻授权](../core/network/transport.cpp#L569)

- **人工交换身份卡。** `Transport::inspectCard()` 用随卡证书重新计算 UUID 和指纹，`importCard()` 固定公钥。`direct=false` 仅建立终端信任，可用于经过中继收发。`removeChannel()` 关闭直连并删除地址、方向证据和通道策略，保留终端证书与历史。封禁和白名单另外决定该身份能否参与当前范围。[身份卡导入](../core/network/transport.cpp#L1600) · [删除与封禁](../core/network/transport.cpp#L1790)
- **一次性邀请。** `createInvite()` 建立五分钟有效的内存令牌，`requestPair()` 按邀请中的 UUID 和公钥指纹连接。接收端按本范围的审批策略决定是否批准。`manual` 模式要求手工换卡，已生成的邀请也会失效。[邀请与审批策略](../core/network/transport.cpp#L1459)
- **按地址配对。** `pairAddress()` 对用户指定的 IP 和端口建立专用于配对的 TLS 会话。A 发送身份卡，B 批准后回 `wait` 并结束初次连接。只有当 A 的公告 IP 与本次入站 TCP 的源 IP 一致，B 才向 A 声明的端口尝试回拨。A 的等待窗口为 3.5 秒。反向握手成功即可完成交换，否则 A 用同一事务重新连接 B。后续会话检查范围、事务号及首次会话绑定的 UUID 和公钥。B 只将经回拨验证的新增端点加入后续拨号列表。首次配对时若无法验证 A 的监听地址，B 可先保存仅连入通道，之后在原通道上补填 A 的 IP 和端口。默认 `prompt` 逐次询问，`auto` 仍受白名单与封禁约束。[配对状态机](../core/network/transport.cpp#L754)

正常信道由 `setup()` 绑定 TLS 1.3 握手与错误回调，`authenticate()` 核验证书，`greet()` 检查 HELLO 中的范围、版本、设备身份和拨号随机数。重复连接按发起者 UUID 和随机数排序，双方保留同一条业务信道。`hold()` 与 `release()` 分别按探测轮次或传输流号占用、释放信道。按需信道在两端均无占用、队列已清空且空闲超过 12 秒后可以关闭。[握手与仲裁](../core/network/transport.cpp#L384) · [连接定时器](../core/network/transport.cpp#L1255)

非直连终端可以沿已认证的邻居交换身份卡。界面和无头控制共用 `requestIndirectTrust({id})`，参数为目标设备 UUID。答复用 `answerIndirectTrust({id,allow})`，其中 `id` 必须取自 `state.indirectTrustRequests[].requestId`。设备 UUID 在同条的 `peerId`。每个非直连成员的 `devices[].indirectTrust.code` 表示最近的交换状态。`trusted` 指本机已固定对端公钥，`mutual` 表示双方已确认。投递记录的 `needsIdentityTrust` 控制该收件人详情中的操作入口。自动策略通过 `saveLocal` 分别写入布尔值 `allowIndirectTrust` 与 `trustAllIndirect`。旧资料缺少字段时按关闭处理，已固定的证书继续使用。

带签名的 `ask → challenge → offer → result → ack` 消息沿同一范围的有效拓扑传递。已有通道按需唤醒，节点逐跳核验相邻设备、两端指纹和目标路径。签名绑定的事务编号、挑战值及过期时间共同约束应答。事务与待审批请求保存在内存，用户可在重启或超时后重新申请。受信任的终端证书通过 `Transport::importCard(card, false, …)` 保存。文件继续交给 Router 选路，附件审批交给 TransferService。[身份交换](../core/topology/IndirectTrust.cpp) · [三至五节点回归](../tests/indirect_trust.py)

中继恢复一条连接时，`Topology::pushLocal` 会把更新后的签名快照发给所有在线邻居，新接通的邻居另外收到清单摘要。索卡时优先使用在线路径，按需连接可以沿双方签署的邻边重新唤醒。握手中途丢帧会在原事务内补发。已在等待用户确认时，查询沿用原审批编号和截止时间。互信完成后，接收方继续按原有附件规则审批。[拓扑同步](../core/topology/Topology.cpp) · [重连、丢帧和审批回归](../tests/TopologyTest.cpp)

### 一台设备的多条通道

`state.channels` 的每条记录代表一台邻居设备。设备 UUID 标识身份，`paths[].channelId` 标识设备下的某条通道，`selected` 标出当前选择。每台设备最多保存 32 条通道。[设备卡片](../ui/qml/DeviceChannels.qml) 通过 `addChannelPath`、`saveChannelPath`、`selectChannelPath` 和 `removeChannelPath` 管理通道。编辑未选中的通道不会重建当前业务连接。[引擎入口](../app/Engine.cpp#L506) · [保存与重连](../core/network/transport.cpp#L1662)

#### 仅接受对方连入

[ChannelEditor.qml](../ui/qml/ChannelEditor.qml) 使用 `incomingOnly` 读写开关。以下示例给出 `saveChannelPath` 的参数，`id` 和 `channelId` 取自对应设备和通道。添加通道时用 `addChannelPath`，省略 `channelId`。

```json
{
  "id": "<设备 UUID>",
  "channelId": "<通道 UUID>",
  "incomingOnly": true
}
```

| 操作 | 后端行为 |
| --- | --- |
| 开启 | 清空 `remoteHost`，置 `remotePort=0`，锁定 `policy.dial=false`、`policy.acceptDial=true`。`localHost` 仍可限定本机接入地址。对端连入本机统一监听端口，拨号源端口 `localPort` 保留原值，在此模式下不参与匹配。 |
| 关闭并恢复旧端点 | 从普通通道切换而来时，`savedEndpoint` 保留已保存的对方地址、端口和两项拨号设置。传 `incomingOnly=false` 可恢复这些值。仅连入期间，保存的地址不会用于拨号或限制对端的来源地址。 |
| 首次补填地址 | 旧记录没有 `savedEndpoint` 时，在同一次保存中传 `incomingOnly=false`、`remoteHost` 和 `remotePort`。新地址使用有效 IP，端口范围是 1–65535。两项拨号默认开启，可在 `policy` 中分别调整。 |
| 仅改名称、速率等字段 | 省略 `incomingOnly`，保留当前模式。拨号方向不改变 `allowSend`、`allowReceive`、限额或附件审批。 |

[通道更新](../core/network/ChannelPaths.cpp#L149) 以 `remotePort=0` 表示仅连入。[路径匹配](../core/network/transport.cpp#L990) 对入站连接检查本机 IP 和既有身份规则。同一设备的两条仅连入通道不能使用相同的 `localHost`。当前通道切换为仅连入时，符合新规则的已认证入站连接可以保留，原来的出拨会话及拨号尝试会关闭。尚未手动配置的单条配对占位通道可在导入有效端点时补全。用户已明确配置的仅连入通道会保留。[导入端点](../core/network/ChannelPaths.cpp#L113)

**升级兼容。** 打开 `peers.json` 时，[旧通道迁移](../core/network/ChannelPaths.cpp#L78) 会把无远端端口的通道归为仅连入，统一两项拨号设置。若旧策略明确设了 `acceptDial=false`，迁移还会置 `paused=true`，防止升级后自动接受入站连接。用户确认允许连接后，需在该通道的设置中关闭“暂停此通道”。此次升级沿用原传输数据库和配对身份。

#### 按通道使用系统代理

从 1.2.6 起，`peers.json` 的每条通道可保存布尔值 `useSystemProxy`。新建通道和缺少该字段的旧资料都默认关闭。开关只属于本机的这条通道，放在与 `remoteHost` 同级的位置。`policy`、新通道默认规则和向邻居发送的公告都不包含它。用 `saveChannelPath` 单独打开开关时，参数如下。

```json
{
  "id": "<设备 UUID>",
  "channelId": "<通道 UUID>",
  "useSystemProxy": true
}
```

对同一邻居，即使两条通道的本机地址、源端口和对方端点完全相同，也可分别配置直连和系统代理。若修改后与其他通道重复，保存失败，开关回到原值。仅连入通道禁用开关，保留原值供切回拨出时使用。[端点判重](../core/network/transport.cpp#L269) · [开关提交](../ui/qml/ChannelEditor.qml#L339)

**拨号流程。** 邀请配对、按地址配对和入站监听都走直连。[openPath()](../core/network/transport.cpp#L1011) 为普通通道建立出站连接时读取该通道的开关。检测连接、拓扑探测和测速如需另行拨号，也走这个入口。

1. 关闭时直接使用 `NoProxy`。程序启动时，[initializeDirectSockets()](../core/network/transport.cpp#L35) 一次性把 Qt 应用默认代理设为 `NoProxy`，保证先绑定地址的 TCP 套接字也走直连。各通道切换时不会改动进程的默认值或操作系统设置。
2. 开启时，`QtConcurrent::run` 用目标主机和端口发起 TCP 代理查询。[Transport::ProxyLookup](../core/network/transport.h#L17) 默认调用 `QNetworkProxyFactory::systemProxyForQuery()`。引擎收到结果后重新核对通道、端点和授权，丢弃已失效的查询。采用系统返回的第一项，允许 `NoProxy`、HTTP CONNECT 或 SOCKS5。系统绕过规则可能指定直连。首项不受支持、缺少有效的代理地址或连接失败时，本次拨号报错，不再尝试列表末尾的直连。
3. [connectPath()](../core/network/transport.cpp#L1060) 为当前套接字应用选择结果。直连允许指定本机 IP 和源端口。实际使用 HTTP 或 SOCKS5 时，要求 `localHost` 为空、`localPort=0`。两种方式都要通过对端 TLS 身份和网络范围核验。

**为何在启动时设置 Qt 的默认代理。** 在 Qt 6.11.2 中，[QSslSocketPrivate::bind()](https://github.com/qt/qtbase/blob/v6.11.2/src/network/ssl/qsslsocket.cpp#L2433-L2456) 直接绑定内部 `QTcpSocket`。[connectToHost()](https://github.com/qt/qtbase/blob/v6.11.2/src/network/ssl/qsslsocket.cpp#L1856-L1881) 稍后才把外层的代理设置传给它。旧版若先指定本机 IP 或源端口，内部套接字可能选中 [HTTP 代理引擎](https://github.com/qt/qtbase/blob/v6.11.2/src/network/socket/qhttpsocketengine.cpp#L153-L158)，在发起 TLS 握手前报 `Unsupported socket operation`。

**切换与快照。** 只改代理设置时，程序保留已认证的入站连接。空闲的出站连接会关闭，正在传输或测速的出站连接在任务释放后关闭。下次拨号按建连策略使用新设置。切换开关会清除该拨出通道的旧测速结果。[空闲判断](../core/network/transport.cpp#L295) · [通道快照](../core/network/transport.cpp#L1924) · [连接方式显示](../ui/qml/ChannelSpeedLabel.qml#L16)

| `state.channels[].paths[]` 字段 | 读取方式 |
| --- | --- |
| `useSystemProxy` | 本机配置。离线时，设备卡片据此区分同一端点的直连和代理通道。 |
| `connectionMode` | 在线连接的实际方式。`incoming` 表示对方连入，`direct` 表示直连，`http` 与 `socks5` 表示经对应代理连出。启用代理且系统选了直连时，界面显示“系统选择直连”。 |
| `proxyHost`、`proxyPort` | 仅在实际经过代理时显示代理地址和端口。快照不含代理账号和密码。 |
| `pendingReconnect` | 为真时旧连接尚在使用，`connectionMode` 仍代表当前连接。`canMeasure=false`，该通道暂不参与单条或批量测速。 |

#### 连接检测与测速

- **检测连接。** [testConnection()](../core/network/transport.cpp#L1998) 通过当前选中的通道主动拨号。选中仅连入通道时，设备菜单会禁用此操作。拓扑探测可以复用已有连接，不能通过仅连入通道主动拨回。
- **测试此通道。** `testChannelSpeed` 接受 `id` 和 `channelId`。界面读取 `paths[].canMeasure`。仅连入通道须有与该通道编号匹配的已认证入站连接。其他通道在线也不能代替这条连接。测试复用现有连接，无需对方提供监听端口。对端未声明带宽测速能力时，仍会提示版本不支持。[测速条件](../core/network/transport.cpp#L262)
- **测试通道。** 设备卡片调用 `testAllChannelSpeeds` 并传 `id`，按顺序测试这台设备的可用通道。未连接的仅连入通道保留历史成绩，跳过本轮测速。自动选择只考虑本轮参与且仍有测速路径的成功项，同速优先无限制通道。全部失败时保留原选择，用户在测试期间手动改选也会保留。[测速入口](../core/network/transport.cpp#L1755) · [逐条测试与自动选择](../core/network/transport.cpp#L1180)

测速使用实际网络数据，从 4 KiB 样本开始，单通道最多发 4 MiB 测试载荷，以收到应用层确认的字节计算速率。普通通道可复用现有出拨连接，或另建使用 TLS ALPN `linkdesk-bandwidth/1` 和 `Bandwidth` 帧的测速连接。收件端始终核对身份、网络范围、白名单和封禁。业务传输采用选中通道的限速和权限。

#### 监听和公布地址

设置页与会话侧栏共同使用 [NetworkSettings.qml](../ui/qml/NetworkSettings.qml)。`saveLocal` 保存选中的监听及公布端点，`removeEndpointChoice` 移除指定的历史值。每个范围的 `settings.json` 在 `local.endpointHistory` 下分开保存 IP 和端口。旧资料中原有的选中值会出现在历史里。公布地址变更用于下一次配对，监听端点变更会尝试重新绑定。

### 帧、拓扑和选路

线上帧头为 10 字节，依次是大端的 32 位长度、8 位类别、8 位保留标志和大端的 32 位流号。长度从类别字段算起，保留标志必须为零。控制帧使用流 0，当前实现让连接发起方发业务流 1、接入方发业务流 2。载荷是单个定长 CBOR 映射。控制上限 256 KiB，业务上限多 1 KiB 供元数据使用。`wire::next()` 分别返回 `NeedBytes`、`Complete` 或 `Invalid`，由 `Transport::State::read()` 负责保留未收齐的数据、继续解下一帧或结束坏连接。扩展字段时，要同时考虑外层帧和端到端明文都使用的 `decodeMap()` 限制。[帧结构](../core/protocol/wire.h) · [实际解码](../core/protocol/wire.cpp) · [套接字读取](../core/network/transport.cpp#L933)

`Topology::snapshot()` 签署本范围的设备名称、平台、邻边、方向证据和转发授权。当这些内容改变，来源版本递增。`DELTA` 传播已知来源的更新。`probe()` 发起完整轮次，只从已配置的邻居向外扩展。首次收到 `EXPLORE` 的节点记下父节点，交叉边回复 `SEEN`，子树以 `REPORT` 回报成员。根节点对签名快照清单求摘要后分发 `MAP`。节点验签并检查沿双向指纹声明可到达所有成员，保存清单后签署 `APPLIED`。根节点收齐逐台签名，再经 `RELEASE`、`RELEASED` 释放本轮占用。设备进入拓扑图后，本机可查看其邻边。与它收发内容还需导入该终端的身份卡或完成配对。[来源快照](../core/topology/Topology.cpp#L138) · [探测与应用](../core/topology/Topology.cpp#L277) · [根与子节点收尾](../core/topology/Topology.cpp#L456)

`Routes::permission()` 同时检查发送端的发送规则和接收端的接收规则，将两个方向声明中的正限额取较小值。单项大小按完整长度判断，限速以字节每秒交给调度器。`select()` 先处理 `directOnly` 与 `required` 等硬条件，再按配置顺序尝试 `preferred`。自动选路先搜索全程不限速、无单项大小限制的路径，再搜索允许该单项通过的受限路径。每档采用广度优先搜索，整条路径最多六台设备。每个中继还须开启转发，并对原始发件人、最终收件人的有向组合授权，或启用 `forwardAny`。[许可合并](../core/routing/Routes.cpp#L32) · [路径优先级](../core/routing/Routes.cpp#L81)

连接已建立而传输停住时，沿 [Router.cpp](../core/services/Router.cpp) 的 `wire() → drain() → Transport::send()` 跟踪。`wire()` 负责入队，限速通道会把较大的密文段拆小。`drain()` 为同一邻居共享发送额度，并在并发流之间轮换。有帧尚未写入套接字时，它保留队列和额度，等待可写通知或计时器。业务帧从 `pump()` 送入隧道或直连流，在终端由 `deliver()` 转给 TransferService。改动队列时，可用两笔同时发往同一收件人的文件检查它们的合计速率。

### 持久化与中断恢复

1.2.8 沿用 1.2.3 的数据库结构。首次打开 1.2.2 或更早版本的资料时，`State::setup()` 在事务中将传输数据库升级到结构版本 3，增加本地文件状态、文件名、文件标识、提交目标和 `inbox_files` 视图。升级前先退出 LinkDesk，备份整份资料及另存的收件目录。回退旧版应恢复对应的旧备份。升级过程保留旧版收件的原路径。

强制删除以 `(sender, id)` 标识本范围的一条消息。发件方删除时立即隐藏本机消息，停止尚未完成的投递，并在重新联通后同步取消。收件方强删时清理未完成的暂存并将取消通知原发件方。去重与取消标记跨重启保留，迟到的 OFFER 或回执不会重新显示消息。文件在对端已经交付时保留，普通取消仍可在收件详情重试，对端强删后需另发一条新消息。两端均使用 1.1.0 或更高版本时，收件方通过 STOP_MESSAGE / STOP_ACK 主动结束发送方暂停的任务。1.0.10 发送端再次发送 OFFER 时才会收到拒收。

| 文件或表 | 所有者与恢复规则 |
| --- | --- |
| `settings.json`、`peers.json`、`topology.cbor` | 分别由 Engine、Transport 和 Topology 通过 `QSaveFile` 提交。邻居记录保存公钥、地址、策略和方向证据。重启保留历次拓扑快照，在线集合通过新的连接与探测重建。[范围配置](../app/Engine.cpp) · [邻居记录](../core/network/transport.cpp#L231) · [拓扑装载](../core/topology/Topology.cpp#L96) |
| `transfer.sqlite` | `State::setup()` 使用 WAL、`synchronous=FULL`、外键和结构版本 3。数据库中的身份必须与当前设备一致。`messages` 的唯一键是 `(origin,msg)`，`items` 主键是 `(origin,item)`，`deliveries` 主键是 `(origin,item,recipient)`。备份运行中的 WAL 数据库要使用一致性备份方式，单独复制主库可能漏掉已提交事务。[建表与启动恢复](../core/transfer/TransferService.cpp#L672) |
| 附件与正文暂存 | 接收端用 `收件根目录/<UUID>/.incoming-part` 暂存附件。终验通过后，`moveToInbox()` 将候选名写入 `items.target`，再将文件保存到收件根目录，遇到重名则在最后一个扩展名前依次加 `(1)`、`(2)`。Windows 使用 `MoveFileExW`。Linux 和 Android 优先用 `renameat2(RENAME_NOREPLACE)` 拒绝覆盖，不支持时走[独占创建与复制](#外部目录保存与重试)。正文暂存在资料目录的 `TextParts/`，提交后进入 SQLite。[平台文件提交](../core/transfer/TransferService.cpp#L295) · [收件命名](../core/transfer/TransferService.cpp#L879) · [最终发布](../core/transfer/TransferService.cpp#L1667) |
| 历史与收件清理 | `clearHistory` 将可清除的消息记到 `hidden_messages`，保留重试和去重所需的身份、摘要和回执。删除已收文件前，按 `inbox_roots` 核验当前或旧版路径，并检查文件标识和摘要，避免删除被替换或修改的文件。启动时继续处理因中断停在 `removing` 的记录。[清理实现](../core/transfer/TransferService.cpp#L2229) |

调试恢复时，以接收端的 `items.prefix` 为准。若程序在刷盘后、提交 SQLite 前退出，重发 `OFFER` 时 `resume()` 会截去未登记的文件尾部。若文件短于已确认位置，就从零恢复。若在最终提交期间退出，`TransferService::open()` 会重新处理 `verifying`、`committing` 项，`finish()` 根据阶段检查暂存文件或已经改名的最终文件。原消息的自动重试期限从首次入库算七天。[断点恢复](../core/transfer/TransferService.cpp#L1528) · [提交恢复](../core/transfer/TransferService.cpp#L1592) · [过期处理](../core/transfer/TransferService.cpp#L1146)

### 查询收件文件和诊断改名

每个范围自有的 `transfer.sqlite` 通过 `inbox_files` 视图汇总已接收、清理中或已清理的入站附件。可用 SQLite 只读打开该库，按 `origin` 与 `item` 区分内容相同的不同收件。

```sql
SELECT origin, msg, item, original_name, saved_name, path, size, sha256, state
FROM inbox_files
ORDER BY origin, msg, item;
```

[scanInbox()](../core/transfer/TransferService.cpp#L927) 在引擎线程读取登记项，通过 `QtConcurrent` 调用 [checkInbox()](../core/transfer/TransferService.cpp#L461)，完成后由引擎线程写回变化。常规检查比较文件标识、大小和修改时间。“立即检查”对大小符合且可读取的候选文件重算 SHA-256，适合排查内容改变但修改时间保持不变的情况。Windows 文件标识包含卷序列号、文件索引和创建时间，Linux 与 Android 使用设备号、inode 和可取得的创建时间。原路径失效时只在原目录寻找标识唯一匹配的文件，再核对大小及 SHA-256。其他目录中的同内容副本不会自动接管这条记录。

在 `state.messages[].items[]` 中，`originalName` 是入库的原文件名，`name` 显示本机保存名。入站附件只有 `received` 和 `renamed` 的 `ready` 为真并提供可打开的路径。`modified` 表示内容变化，`deleted` 表示原文件在该目录找不到，`unavailable` 表示存储或文件暂不可访问。应用主动清理后为 `removed`。检查结果独立于已经发出的送达回执。

“本机存储 → 整理旧版收件”经确认后调用 `flattenInbox`。它校验已登记的旧版 UUID 子目录中的收件，将合格文件移到各自原收件根目录，复用新收件的编号规则。切换过目录时，旧文件也不会移到新目录。目录中其他文件保留。[收件与整理测试](../tests/TransferTest.cpp)

## 维护与调试

### 用一份临时资料观察真实引擎

要判断问题出在界面还是后台，可直接向本地引擎发送 `state` 命令。为测试进程指定独立的 `--profile`，使用 `--bind 127.0.0.1 --port 0` 让操作系统分配回环端口。回复的 `result.local.actualPort` 是实际端口，`result.local.id` 是该实例的设备编号。两台模拟设备各建一份资料。要复现重启后的行为，就用原来的资料和凭据重新启动。

Windows 可在 PowerShell 中对构建章节中的 `build-win` 执行以下命令。程序的标准输出每行是一条 JSON 回复，第二条命令让测试进程退出。

```powershell
$env:Path = "C:\Qt\6.11.2\mingw_64\bin;C:\Qt\Tools\mingw1310_64\bin;$env:Path"
$profileDir = Join-Path ([IO.Path]::GetTempPath()) ("linkdesk-guide-" + [guid]::NewGuid())
@('{"id":1,"action":"state","args":{}}', '{"id":2,"action":"quit","args":{}}') |
    & ./build-win/LinkDesk.exe --headless --stdio --profile $profileDir --bind 127.0.0.1 --port 0 |
    ForEach-Object { $_ | ConvertFrom-Json } |
    Where-Object id -eq 1 |
    ForEach-Object { $_.result.local | Select-Object id, scope, actualPort, listenStatus }
```

Linux 无桌面会话可为新建的测试资料生成一份口令。在 Linux 本机文件系统上执行以下命令，口令文件只对当前用户可读写。换用自选 Qt 或其他构建目录时，调整程序路径。

```bash
lab=$(mktemp -d)
(umask 077 && openssl rand -hex 32 > "$lab/passphrase")
printf '%s\n' '{"id":1,"action":"state","args":{}}' '{"id":2,"action":"quit","args":{}}' |
  LINKDESK_PASSPHRASE_FILE="$lab/passphrase" ./build-linux/linkdesk \
    --headless --stdio --profile "$lab/profile" --bind 127.0.0.1 --port 0
```

要查看正在运行的 Linux 用户服务，运行 `linkdesk --command state`。服务单元显式传入 `--socket %t/linkdesk/control.sock`。自建服务要把相同的套接字绝对路径传给客户端。服务监听失败或无法读取凭据时，查看 `journalctl --user -u linkdesk.service -n 50`。[服务定义](../packaging/linux/linkdesk.service) · [前台启动与日志](linux-server.md#前台启动与排查)

### 设置断点和读取状态

Qt Creator 打开根目录的 `CMakeLists.txt`，选择与命令行一致的 Qt 套件。调试配置使用独立的 Debug 构建目录。在 Windows 套件中沿用构建脚本给出的 OpenSSL 头文件和导入库路径。将调试目标设为 `LinkDesk`，运行参数填写 `--profile`、临时目录和回环监听地址。Linux 也可用 GDB 启动带调试符号的可执行文件。以下示例使用上一节的临时目录与口令。

```bash
cmake -S . -B build-debug -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build-debug
LINKDESK_PASSPHRASE_FILE="$lab/passphrase" gdb --args ./build-debug/linkdesk \
  --headless --stdio --profile "$lab/profile" --bind 127.0.0.1 --port 0
```

在 GDB 中执行 `break Engine::command`、`run`，然后给运行中的程序输入一行 `{"id":1,"action":"state","args":{}}`。断点应落在引擎线程。用 `bt` 看分派来源，`continue` 后可以看到同一编号的回复。有窗口时，QML 发出的命令名和参数可在 `AppController::command` 检查。出现“命令返回成功，但画面没有变化”时，依次查看 `Engine::state`、`Engine::updated` 和 `AppController::stateChanged`。

| 从 `state` 看什么 | 如何解释结果 |
| --- | --- |
| `local`、`pairRequests` | `local.host/port` 是配置，`actualPort/listenStatus` 是监听结果。批准配对时，`answerPair` 的 `id` 填请求编号 `pairRequests[].id`。授权自动收件时，`setAutoAccept` 的 `id` 填设备编号 `pairRequests[].peerId`。两条命令都使用布尔参数 `allow`。 |
| `channels`、`devices`、`edges`、`probeStatus` | 通道有入站和出站观测。设备可能经过多跳可达。将通道上的时间与本次探测对应，查看图中的直邻和方向。 |
| `messages`、`requests` | 前者是时间线与逐端回执，后者是等待审批的附件。用 `deliveries[].code` 作断言，用 `path` 和 `detail` 解释等待原因。测试记录保留消息 ID、单项 ID 和收发双方 UUID，断线重连后仍能对照同一笔投递。 |

遇到 QML 导入或 Qt 插件错误，可在单次调试进程设置 `QML_IMPORT_TRACE=1`、`QT_DEBUG_PLUGINS=1`，从诊断输出查看 Qt 实际搜索的目录。若两台机器的同款主题背景表现不同，分别在桌面默认渲染和 `QT_QUICK_BACKEND=software` 下检查。修改打包依赖后，用打包后的程序再打开出现问题的页面。

### 从现象追到代码

| 现象 | 先检查什么 | 最接近的回归用例 |
| --- | --- | --- |
| 某一方向显示“远程主机关闭了这个连接” | 对照两端 `state.local.listenStatus`、身份卡的公告 IP/端口，以及 `state.channels` 中双方的 `outEvidence`、`inEvidence` 和离线 `status`。TCP 接通后还要通过对端身份、白名单和范围核验。有对端拨号地址的通道可用 `testConnection` 记录该方向的证据。 | [NetworkTest](../tests/NetworkTest.cpp) · [握手与显式检测](../core/network/transport.cpp#L457) |
| 已开启系统代理，却显示直连或拨号失败 | 先看 `connectionMode` 和 `pendingReconnect`，再核对系统对该目标的绕过规则。若系统指定代理，本机 IP 需留空，本机端口填 0。核对代理地址、认证和目标端口的隧道权限。 | [按通道使用系统代理](#按通道使用系统代理) |
| 代理测速成功，收件端却提示入站端点不匹配 | 代理可能改变收件端看到的来源 IP。专用测速和显式连接检测不执行普通入站连接的端点匹配。检查收件端选中的通道及来源地址，若该设备只需接入，可改为“仅接受对方连入”。 | [入站握手](../core/network/transport.cpp#L569) · [端点匹配](../core/network/transport.cpp#L990) |
| 已配对但无法主动拨号或测速 | 核对 `selected`、`incomingOnly`、`policy.paused`、`online` 和 `canMeasure`。若仅连入通道没有匹配的连接，请先让对方连入。若要改为本机拨出，请关闭开关并恢复或填写对方的监听地址。 | [按地址配对后切换方向](../tests/NetworkTest.cpp#L340) · [在线入站测速](../tests/ChannelPathsTest.cpp#L173) |
| 图中有收件人，发送却等待通道 | 看目标的逐台回执和路径原因。先核对已导入的终端公钥，再将 `directOnly/required/preferred`、每一跳收发规则和中继授权逐项代入 `Routes::select()`。 | [偏好与限额](../tests/RouteTest.cpp) · [多进程中继](../tests/windows_routes.py) |
| 探测已显示成员，但确认数未满 | 跟同一个 `round` 查看 `REPORT`、`MAP` 和各成员 `APPLIED` 的摘要与签名。该轮还有占用时，关注最后未回复的子树及 `RELEASED`。 | [扣留确认与释放的测试](../tests/TopologyTest.cpp#L120) |
| 外部收件打不开或改名后未更新 | 查看 `inbox_files` 的 `state`、`saved_name` 和 `path`，检查卷是否挂载、授权是否有效，再用 `scanInbox` 复查。对比原目录与文件标识，避免把同名新文件当作原收件。 | [收件检查](../core/transfer/TransferService.cpp#L461) · [Android 存储](../platform/android/src/org/linkdesk/app/AndroidStorage.kt) |
| 显示已传完，收件端仍提示保存失败 | 查看对应附件的 `reason`、当前目录和授权。外部目录的兼容保存需要临时容纳两份文件。先升级收件端，必要时切回内置目录，再由发送端重试。文件名仍过长时，改短后新建消息。 | [外部目录保存与重试](#外部目录保存与重试) |
| M4A 传完后报“文件扩展名、文件头与声明类型不符” | 先查收件端版本与 `items.kind`。对旧版误判的 `audio` 任务升级接收端后重试。仍失败时检查容器和实际轨道。 | [M4A 录音的分类和终验](#m4a-录音的分类和终验) |
| 文件进度已满但还未送达，或重启后回退 | 对照收件端 `items.phase/prefix`、文件大小、终验结果，再看发送端对应收件人的 `deliveries.state/confirmed`。分别验证最后一批 DATA、最终改名、回执丢失三个中断点。 | [断点、重放与最终改名](../tests/TransferTest.cpp) |
| 某台机器传得慢 | 在测试实例启动前设 `LINKDESK_PERF_TRACE=1`，从 stderr 的 `LINKDESK_PERF` JSON 比较 `source-hash`、`send-window`、`receive-checkpoints`、`receive-verify`。其中 `fileMs` 与 `sqlMs` 区分刷盘和断点事务用时。回环压测用于区分本机开销，双机链路需要另外测同方向裸 TCP。 | [诊断计时](../core/transfer/TransferService.cpp#L71) · [回环基线](../tests/windows_benchmark.py) · [双机验收](../tests/windows_lan.py) |

下面的查询列出同一条消息发给每位收件人的路径、状态和确认字节数。发送侧的 `confirmed` 为界面进度合并写入，短时落后于接收侧的持久断点属正常行为。[SQLite 字段](../core/transfer/TransferService.cpp#L706) · [窗口进度更新](../core/transfer/TransferService.cpp#L1231)

```sql
SELECT i.msg, i.item, d.recipient, d.state, d.confirmed, i.size, d.route, d.reason
FROM items AS i
JOIN deliveries AS d ON d.origin = i.origin AND d.item = i.item
WHERE i.origin = :sender AND i.msg = :message
ORDER BY i.position, d.recipient;
```

在 SQLite 客户端以只读方式打开测试资料中的 `transfer.sqlite`。把 `:sender` 绑定为发件设备 UUID，`:message` 绑定为回执对应的消息 ID。再用同一组 `origin` 和 `item` 到收件端查询 `items.phase`、`prefix`、`size`，即可对照两端的进度。

### 修改现有行为

| 改动 | 要一起检查的地方 |
| --- | --- |
| 给设置页增加选项 | 为旧资料选定缺省值，在 `Engine::command("saveLocal", …)` 中校验、保存。`Engine::state()` 提供界面使用的值。检查重新打开窗口、重启引擎、切换网络范围，以及无头 `state` 的结果。参考现有 `compact` 向 `fontSize` 的迁移和 [EngineTest](../tests/EngineTest.cpp)。 |
| 调整通道许可或路由 | 从 `Routes::permission()` 开始，核对本端发送与对端接收的方向，确认设置页、拓扑声明与实际建路使用同一规则。修改中继权限时同时测正反方向，再用三个真实进程核对路径和回执。 |
| 增加消息字段、变更磁盘结构 | 定义字段归属（消息、单项或逐端投递），明确旧数据缺省值，更新写入、读取、重放与清理。表结构升级应从现存的 `PRAGMA user_version` 出发，在事务中迁移，至少用一份旧库验证重开与续传。 |
| 修改接收端落盘顺序 | 在独立资料内分别中断接收写入、最终改名和回执返回，再重启原实例。比较两端 SHA-256、最终文件份数和逐端回执。调试当前身份时应保留原密钥、资料锁的正常生命周期及数据库的 WAL 状态。 |
| 增加 QML 页面或平台资源 | 组件放入 `ui/qml/`，操作系统相关行为走控制器或平台实现。检查正文与动态提示的译文、键盘焦点及深浅色。新增资源同时核对 CMake 嵌入、Windows 部署以及 Linux 的导入扫描和安装项。 |

C++ 接口在头文件交代输入、返回值和所有权，QML 的布局段说明状态来自哪个对象、点击后触发什么命令。在身份核验、跨线程交接、流控和断点提交的关键分支，把判断条件和顺序的理由写在相邻代码行旁。更新行为时一并核对这些注释和对应测试。类型和 QML 组件使用大驼峰，函数和属性使用小驼峰。时间、速率和字节数字段保留单位。[C++ 排版](../.clang-format) · [QML 排版](../.qmlformat.ini)

## 为改动选择测试

`ctest --test-dir build-linux -N` 可列出已注册的测试。按名称运行示例为 `ctest --test-dir build-linux -R '^(NetworkTest|TopologyTest)$' --output-on-failure`。Windows 可用 Qt 安装目录下的 `ctest.exe` 指定 `--test-dir build-win`，并在当前进程的 `PATH` 中加入构建时的 Qt 和 MinGW `bin` 目录。两个平台的全量命令见[构建与本地调试](#构建与本地调试)。

| 变更 | CTest 名称 | 应观察的行为 |
| --- | --- | --- |
| 收件保存与重试 | [TransferTest](../tests/TransferTest.cpp) · `DesktopUiTest` | [复制中断与目标冲突（Linux）](../tests/TransferTest.cpp#L542)、[长中文名和四字节字符](../tests/TransferTest.cpp#L765)、[切换目录并恢复隐藏的失败收件](../tests/TransferTest.cpp#L693)、[接收失败和手动拒绝](../tests/qml/tst_messagetile.qml#L121) |
| M4A 录音 | [TransferTest](../tests/TransferTest.cpp) | [m4aRecordings](../tests/TransferTest.cpp#L174) 验证同一条消息中的两份中文名录音及回执。[m4aInvalid](../tests/TransferTest.cpp#L220) 验证视频轨、缺失音轨、块越界及摘要不符时拒收并清理暂存。 |
| 发送、收件、任务恢复 | [TransferTest](../tests/TransferTest.cpp) | 逐端回执、确认偏移、重放去重、批次续传、配额、同名编号、文件状态、旧版收件整理、最终改名与恢复 |
| 邻居拨号、地址配对、身份 | [NetworkTest](../tests/NetworkTest.cpp) | 真实套接字与 TLS、代理环境直连、信任核验、反向探测与单向回退 |
| 多通道与测速 | [ChannelPathsTest](../tests/ChannelPathsTest.cpp) | 旧端点迁移、[恢复原端点](../tests/ChannelPathsTest.cpp#L101)、[旧策略拒绝拨入时自动暂停](../tests/ChannelPathsTest.cpp#L160)、固定源地址和端口、单条与批量测速、跳过离线通道 |
| 系统代理 | [ChannelPathsTest](../tests/ChannelPathsTest.cpp) · `DesktopUiTest` | [HTTP 隧道与延迟切换](../tests/ChannelPathsTest.cpp#L217)、[固定绑定和系统绕过](../tests/ChannelPathsTest.cpp#L275)、[局部与完整保存](../tests/qml/tst_desktop.qml#L689)、[实际连接方式](../tests/qml/tst_desktop.qml#L726)、[手机窄屏触控](../tests/qml/tst_android.qml#L91) |
| 通道设置界面 | [桌面通道回归](../tests/qml/tst_desktop.qml#L575) · [手机通道回归](../tests/qml/tst_android.qml#L60) | 新建、切换模式、保存失败回退、旧通道补填地址、实时测速按钮与手机触控 |
| 选路与拓扑 | [RouteTest](../tests/RouteTest.cpp)、[TopologyTest](../tests/TopologyTest.cpp) | 转发授权与路径约束、平台公告签名、丢失确认及释放后的收敛 |
| 设置持久化、图标和限流 | [EngineTest](../tests/EngineTest.cpp) | 范围隔离、公布地址与关闭偏好、刷新间隔即时生效与重启恢复、删除设备后的拓扑可见性、外观、图标和限流 |
| 剪贴板、收件目录入口 | [ClipboardTest](../tests/ClipboardTest.cpp) | 文件 URL、图片数据、附件父目录、文件丢失和当前收件目录。使用离屏平台 |
| Qt Quick 页面 | `DesktopUiTest` | 会话与回执、控件焦点及选择、长身份卡、主题与侧栏、自适应拓扑布局和连线点击 |
| 无头服务与本地管理 | `LinuxServerTest`（仅 Linux） | 无显示环境中的 Unix 套接字、凭据、配对、收件及信号终止后的重启 |

### 发布程序上的收发与界面测试

Windows 打包后可运行下列命令。基准和安装验收使用 Python 3.11 或以上。多进程脚本为节点创建独立资料并通过真实套接字收发。[windows_gui.ps1](../tests/windows_gui.ps1) 要求 PowerShell 7、可交互的 Windows 桌面和原生文件选择器。它用 UI Automation 驱动窗口，启动另一个无头节点充当收发对端。哈希、消息编号、实际路径和最终回执比单看“已连接”更容易定位回归。

```powershell
$app = (Resolve-Path 'dist/windows/LinkDesk-1.2.8/LinkDesk.exe').Path
python tests/windows_e2e.py $app --report build-win/e2e.json
python tests/windows_demand.py $app --report build-win/demand.json
python tests/windows_routes.py $app --report build-win/routes.json
python tests/indirect_trust.py $app
pwsh -File tests/windows_gui.ps1 -Executable $app
```

[windows_e2e.py](../tests/windows_e2e.py) 验证真实 TLS 直连、文件收发与逐端回执、断点恢复、中继及备用路径。[windows_demand.py](../tests/windows_demand.py) 专测按需拨号，[windows_routes.py](../tests/windows_routes.py) 组合设置转发授权、方向、大小限制和路径偏好。Linux 可单独运行 `python3 tests/linux_server.py ./build-linux/linkdesk`，脚本会生成权限受限的临时凭据、套接字与资料，强制终止并重启自己的测试进程。实际 systemd 用户服务的凭据交付、就绪通知和重启策略另见 [无头服务器指南](linux-server.md)。

跨系统验收在可从 WSL 调用 Windows EXE 的环境中执行。以下示例从 Windows 磁盘的 WSL 挂载目录复测两个 1.2.8 发布包。`eth0` 应换成 Windows 可拨入的 WSL 网卡，`--windows-work` 需指向现存、Windows 可写且 `wslpath` 可转换的目录。

```bash
mkdir -p build-interop
python3 tests/wsl_windows_interop.py \
  dist/linux/LinkDesk-1.2.8-linux-x86_64.AppImage \
  dist/windows/LinkDesk-1.2.8/LinkDesk.exe --expect-version 1.2.8 \
  --linux-address "$(ip -4 -o addr show dev eth0 | awk '{print $4}' | cut -d/ -f1)" \
  --windows-work "$PWD/build-interop"
```

脚本从 Windows 发起按地址配对，核对平台标识、双向文件哈希、回执、强制中断后的实际续传字节数。要检查 Windows 本机性能，可运行 `python tests/windows_benchmark.py $app --size-mib 128 --runs 1 --report build-win/loopback.json`。它比较同机回环 TCP 和应用吞吐。跨机吞吐使用 `tests/windows_lan.py`，双方先分别执行 `prepare` 创建空白资料和身份卡，交换卡后启动 `receive`、再启动 `send`。完整命令见 [Windows 双机验收步骤](windows-lan.md)。默认三轮各 2 GiB，需预留发送端至少 2 GiB 加 64 MiB、接收端至少 6 GiB 加 64 MiB，并使双方应用端口与接收端裸 TCP 基线端口可达。两个 Windows 吞吐脚本都按轮次核对收件根目录新增的唯一文件，检查同名编号、原文件保留情况及多余文件或未完成暂存。脚本会保留指定工作目录中的测试文件和报告。

### 关于页面的版本与许可证

“设置 → 关于”通过 `Qt.application.version` 获取运行版本。`app/main.cpp` 将 CMake 项目版本传给 `QCoreApplication::setApplicationVersion()`，命令行的 `--version` 与桌面共用这个值。根目录的 `LICENSE` 嵌入 `:/LICENSE`，由 `AppController.licenseText` 提供给页面。Windows 安装与便携目录另附同一文件，AppImage 和 Arch 将它放在 `usr/share/licenses/linkdesk/LICENSE`。Arch 包的 `license` 元数据为 `MIT`。[项目许可证](../LICENSE)

### 桌面配置和复制反馈

本机设置以及已有通道的编辑器在选择控件的点击或单行输入框的 Enter 事件中只提交对应字段。关闭“仅接受对方连入”时，若没有已保存的端点，先保留表单草稿。补齐对方 IP 和端口后按 Enter 或点击保存，连同模式、两项拨号设置和系统代理开关一起提交。手动保存入口收集待确认的值。初始化表单或刷新进度快照时，应保留正在编辑的内容，避免触发额外的保存。测试覆盖无效输入、后端拒绝以及其他字段同期编辑。[本机设置](../ui/qml/SettingsPage.qml) · [通道规则](../ui/qml/ChannelEditor.qml)

可编辑端点与普通下拉框共享圆角弹层和列表行。选中项、普通项及删除图标跟随窗口色板。会话复制命令返回成功后，页面按发送者、消息和附件编号保存两秒反馈，即使气泡因进度快照而重建，勾号仍属于原来的按钮。[列表行](../ui/qml/FluentChoiceRow.qml) · [复制反馈](../ui/qml/CopyFeedback.qml)

`removeChannelPath` 删除所选通道，`removeChannel` 删除本机与该设备之间的全部直连。两项操作都保留配对身份和其他可用路径。设备操作菜单中的 `removeDevice` 还撤销当前范围的配对、自动接收和关联授权，停止该设备未完成的收发，保留历史和已收文件。若 A 删除 C 后仍能经 B 探测到 C，A 的网络图继续显示 C 与 B—C 边。`devices[].forgotten` 使该设备退出可选收件人和自动信任流程，路由也排除该节点。要重新收发，需要在“设备与通道”重新配对。[探测成员](../core/topology/Topology.cpp#L622) · [选路过滤](../core/services/Router.cpp#L46)

测试时先建立三角形，删除一端的配对后核对在线设备数、签名邻边与收件人列表，再断开剩余路径并完成新一轮探测，确认节点退出在线图。另测重启、重新配对、群发中的其他收件人，以及 Android 持久草稿不再选中已删除设备。[引擎回归](../tests/EngineTest.cpp#L385) · [多进程信任回归](../tests/indirect_trust.py)

## 构建发布包并验证安装

发布版本写在 `CMakeLists.txt`。Windows 安装包沿用 CMake 的版本，并与已构建 EXE 的 ProductVersion 核对。Arch 同步 `packaging/arch/PKGBUILD` 的 `pkgver`，打包配方会与 CMake 缓存核对。AppImage 从 CMake 缓存取版本。`build*/` 和 `dist/` 被 Git 忽略，项目中的报告和哈希清单分别记录各次交付物。

Android 包沿用同一项目版本，每种架构分别签名并校验 APK。覆盖安装使用同一发行证书，可保留配对身份、草稿和收发记录。[Android 构建命令](#android-手机和平板) · [版本与验收记录](release-1.2.8.md)

### 打包文件分工

| 文件 | 维护时核对的内容 |
| --- | --- |
| [LinkDesk.iss](../packaging/windows/LinkDesk.iss) | Windows 每用户安装目录、固定 AppId、升级时的进程检查、旧 Qt IFW 卸载记录迁移及开始菜单入口。以后发布新版本时须沿用同一个 AppId。 |
| [check_shortcut.ps1](../packaging/check_shortcut.ps1)、[smoke.py](../packaging/smoke.py)、[ThirdParty.txt](../packaging/ThirdParty.txt) | 安装验收通过快捷方式实际读取目标与图标，比较安装版、便携版，再驱动两端收发和卸载。替换随包库时一并核对第三方组件说明。 |
| [AppRun](../packaging/linux/AppRun)、[deploy-qml.py](../packaging/linux/deploy-qml.py) | AppRun 设置进程内查找 secret-tool 的路径，按桌面环境选择文件选择器的门户插件，最后启动镜像内的程序。deploy-qml.py 依据 qmlimportscanner 输出复制 Qt 的 QML 模块。 |
| [linkdesk.desktop](../packaging/linux/linkdesk.desktop)、[linkdesk.service](../packaging/linux/linkdesk.service) | 前者声明菜单命令与图标。后者指定服务资料、控制套接字、凭据文件、就绪通知和失败重启行为。 |
| [PKGBUILD](../packaging/arch/PKGBUILD)、[Arch 生成目录规则](../packaging/arch/.gitignore) | 配方从检出目录编译，通过 `DESTDIR` 收集安装树。配方目录内的 `src/`、`pkg/` 和本地包不提交。 |

### Windows 离线安装包与便携目录

Windows 1.1.1 开始使用 Inno Setup 生成离线安装包，数据目录位于当前用户的 `%LOCALAPPDATA%\LinkDesk\LinkDesk\profile`。打包脚本自动查找 Inno Setup 6.7.4 的 `ISCC.exe`，也可以通过 `-InnoCompiler` 指定其完整路径。下面的示例使用前面构建的 `build-win`。

```powershell
pwsh -File scripts/package.ps1 -BuildDir build-win
$setup = (Resolve-Path 'dist/windows/LinkDesk-1.2.8-windows-x64-setup.exe').Path
$app = (Resolve-Path 'dist/windows/LinkDesk-1.2.8/LinkDesk.exe').Path
Get-FileHash -Algorithm SHA256 -LiteralPath $setup, $app
```

`windeployqt` 从 `ui/qml` 收集导入及插件，发布脚本补入 OpenSSL、许可证和验收材料。安装器使用稳定的应用标识，让不同版本共用卸载记录。旧 Qt IFW 每次安装生成 GUID 卸载项。在旧安装目录迁移时，程序应只接管与该目录匹配的 LinkDesk 项，保留单独安装的副本和用户文件。在应用仍运行或停在托盘时升级，应先退出再重试。[Inno Setup 的 AppId 规则](https://jrsoftware.org/inno-setup/documentation/topic_setup_appid.htm)

Windows 升级需要同时测安装和资料迁移。用真正的旧包创建一个已配对的资料目录，启动新版后核对设备 UUID、通道和既有消息，再重启一次。读取旧 `peers.json` 后必须关闭读句柄，才可使用 `QSaveFile::commit()` 原子替换同一文件。这个错误能在 Windows 上复现，Linux 的重命名语义允许文件被打开时替换。

在启用了 Windows 沙盒的机器上，可用以下命令验收安装包。在一次性 Windows 账户内安装旧版、升级、重复安装与卸载。宿主的设备资料和卸载列表可继续正常使用。

```powershell
$old = (Resolve-Path 'dist/windows/LinkDesk-1.1.0-windows-x64-setup.exe').Path
python packaging/windows_upgrade_test.py $old $setup $app --report build-win/windows-upgrade.json
```

### Linux AppImage、Arch 与 HPC 包

可分发的 AppImage 应在目标范围内最老的 glibc 环境中构建。1.1.0 的基线为 x86-64 Ubuntu 22.04、GCC 11.4、Qt 6.8.3、CMake 3.31.10、OpenSSL 3。[Linux 打包说明](linux-packaging.md) 给出了这套环境的 apt 和 Qt 安装命令。脚本依赖 Bash、Ninja、Python 3、QML 扫描器、Qt Wayland 等插件、`secret-tool`、`desktop-file-validate`、`mksquashfs` 和 linuxdeploy 所需工具。下面的 `QMAKE` 按该文档的目录设置。

```bash
QMAKE="$HOME/Qt/6.8.3/gcc_64/bin/qmake" \
  bash scripts/package-appimage.sh build-linux-release dist/linux
APPIMAGE_EXTRACT_AND_RUN=1 dist/linux/LinkDesk-1.2.8-linux-x86_64.AppImage --headless --version
```

脚本将指定的构建目录配置为 `BUILD_TESTING=OFF`，查询 Qt 安装路径，从 `ui/qml` 收集依赖，并在临时 AppDir 中执行 `cmake --install`。首次使用时会下载并校验固定版本的 linuxdeploy 和 AppImage 启动器，缓存于 `${XDG_CACHE_HOME:-$HOME/.cache}/linkdesk-packaging`。脚本在镜像内试运行 `--headless --version` 后替换同名输出。AppImage 依赖宿主的 glibc、图形栈和字体。桌面密钥环与无头口令凭据的配置见 [无头服务器指南](linux-server.md)。

在 Arch 的普通用户账户中，从完整源码检出目录构建包。需安装 `base-devel` 及 PKGBUILD 声明的依赖。仅构建使用下列命令。缺少依赖时，`makepkg -s` 会通过 pacman 安装缺项，`makepkg -si` 还会安装生成的 LinkDesk 包。

```bash
(cd packaging/arch && makepkg)
pacman -Qlp dist/linux/archlinux/linkdesk-1.2.8-1-x86_64.pkg.tar.zst
```

`PKGDEST` 可指定其他输出目录。默认归档包含 `/usr/bin/linkdesk`、desktop entry、SVG 图标和 systemd 用户单元。用户服务的启用是单独的部署操作。核对 1.2.8 的发行包可运行 `(cd dist/linux && sha256sum -c LinkDesk-1.2.8-linux-SHA256SUMS)`。自行重建后应为自己的文件计算 SHA-256，记录源码提交、工具链及测试结果。

HPC 包由同版本的 AppImage 生成，默认输出到 `dist/linux/hpc/`。其中的校时脚本供时间准确的电脑运行，不需要在集群安装系统程序。详见[集群兼容包的构建与校验](linux-hpc.md#构建与校验)。

### 查阅验收记录

[1.2.8 发布与验收](release-1.2.8.md) 记录时钟偏差对照、双向文件校验和集群兼容包的使用范围。

[1.2.7 发布与验收](release-1.2.7.md) 记录三端发行包、外部收件目录兼容性和保存失败后的重试验证。

[1.2.6 发布与验收](release-1.2.6.md) 记录三端发行包、通道代理与本机绑定的验证结果。

[1.2.5 发布与验收](release-1.2.5.md) 记录三端发行包、仅连入通道的配置与迁移，以及复用入站连接测速的验证。

[1.2.4 发布与验收](release-1.2.4.md) 记录三端发行包和 M4A 录音兼容性验证。

[1.2.3 发布与验收](release-1.2.3.md) 记录三端发行包及收件目录、文件状态、刷新间隔和拓扑的验收情况。

[1.2.2 发布与验收](release-1.2.2.md) 记录文件夹入口、窄屏拓扑、三端安装包校验值与测试环境。

[1.2.1 发布与验收](release-1.2.1.md) 记录各平台发行包的校验值、安装验证及跨系统收发结果。

[1.2.0 发布与验收](release-1.2.0.md) 记录首批 Android 安装包、系统分享与手机、平板布局的验证。

[1.1.0 验收记录](release-1.1.0.md) 覆盖新控件、多通道、离线清理与发布包。

[Linux 1.0.10 验收记录](linux-acceptance.md) 记录 **1.0.10** 的 Linux 8 项、Windows 7 项 CTest、WSL 与 Windows 双向断点恢复、远程 Arch KDE 桌面以及 AppImage、Arch 包的验证。[Linux 1.0.6 验收记录](linux-1.0.6-acceptance.md) 对应较早版本，当时的用例数量和环境应随版本一并引用。Windows 首版功能验收在 [Windows 首次验收](windows-acceptance.md)，局域网与代理复测在 [1.0.1 双机 Wi-Fi 复测](windows-wifi-1.0.1-2026-11-22.md)。**1.0.2** 的报告记录了三轮 2 GiB 单向测试的链路条件、应用吞吐、裸 TCP 基线与收件哈希，可用来设计新一轮对照。见 [1.0.2 吞吐报告](windows-wifi-1.0.2-2026-11-22.md)。

Windows 的[首次双机报告](windows-wifi-2026-11-22.md)保留了修复前的基线。公开仓库从 1.2.7 开始，较早记录中的提交号和包名仅用于标识当时的构建。
