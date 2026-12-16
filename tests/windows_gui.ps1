#requires -Version 7.0
# 在本机新建两个独立资料目录。Windows UI Automation 驱动发布包的 Qt 窗口，
# 配对方使用同一份 exe 的标准输入控制接口，两者使用实际 TCP/TLS 会话。
param([Parameter(Mandatory)][string]$Executable)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class LinkDeskFileDialog {
    [DllImport("user32.dll")] static extern IntPtr GetDlgItem(IntPtr window, int id);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string cls, string caption);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr SendMessage(IntPtr window, uint message, IntPtr arg, string text);
    [DllImport("user32.dll")] static extern bool PostMessage(IntPtr window, uint message, IntPtr arg, IntPtr value);
    public static void SelectFile(IntPtr dialog, string file) {
        // Windows IFileOpenDialog 的标准文件名组合框与“打开”按钮。
        IntPtr filename = GetDlgItem(dialog, 1148);
        IntPtr combo = FindWindowEx(filename, IntPtr.Zero, "ComboBox", null);
        IntPtr edit = FindWindowEx(combo != IntPtr.Zero ? combo : filename, IntPtr.Zero, "Edit", null);
        IntPtr open = GetDlgItem(dialog, 1);
        if (filename == IntPtr.Zero || edit == IntPtr.Zero || open == IntPtr.Zero) throw new Exception("未找到文件名输入框或打开按钮");
        SendMessage(edit, 0x000c, IntPtr.Zero, file);
        PostMessage(open, 0x00f5, IntPtr.Zero, IntPtr.Zero);
    }
}
'@
$program = (Resolve-Path -LiteralPath $Executable).Path
$tempRoot = [IO.Path]::GetTempPath()
$runDir = Join-Path $tempRoot ('LinkDesk-gui-' + [Guid]::NewGuid())
New-Item -ItemType Directory -Path $runDir | Out-Null
$automation = [System.Windows.Automation.AutomationElement]
$descendants = [System.Windows.Automation.TreeScope]::Descendants
$all = [System.Windows.Automation.Condition]::TrueCondition
$desktop = $null
$remote = $null
$window = $null
$utf8 = [Text.UTF8Encoding]::new($false)
$script:requestNumber = 0

function Start-Node([string]$name, [bool]$headless) {
    $info = [Diagnostics.ProcessStartInfo]::new()
    $info.FileName = $program
    $info.UseShellExecute = $false
    $info.RedirectStandardError = $true
    $info.StandardErrorEncoding = $utf8
    $info.EnvironmentVariables['QT_ACCESSIBILITY'] = '1'
    $info.EnvironmentVariables['QT_FORCE_STDERR_LOGGING'] = '1'
    if (Test-Path -LiteralPath (Join-Path (Split-Path $program) 'Qt6Core.dll')) {
        # 运行发布包时清除 SDK 搜索路径，只从应用目录和 Windows 加载依赖。
        foreach ($key in @('QT_PLUGIN_PATH','QT_QPA_PLATFORM_PLUGIN_PATH','QML_IMPORT_PATH','QML2_IMPORT_PATH')) {
            $info.EnvironmentVariables.Remove($key)
        }
        $info.EnvironmentVariables['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
    }
    $flags = @('--profile',(Join-Path $runDir $name),'--name',$name,'--bind','127.0.0.1','--port','0')
    if ($headless) {
        $flags += @('--headless','--stdio')
        $info.CreateNoWindow = $true
        $info.RedirectStandardInput = $true
        $info.RedirectStandardOutput = $true
        $info.StandardOutputEncoding = $utf8
        $info.StandardInputEncoding = $utf8
    }
    foreach ($value in $flags) { $info.ArgumentList.Add($value) }
    return [Diagnostics.Process]::Start($info)
}
function Query([string]$action, [hashtable]$params = @{}) {
    $script:requestNumber++
    $request = @{ id=$script:requestNumber; action=$action; args=$params } | ConvertTo-Json -Depth 8 -Compress
    $remote.StandardInput.WriteLine($request)
    $remote.StandardInput.Flush()
    $read = $remote.StandardOutput.ReadLineAsync()
    if (!$read.Wait(12000) -or !$read.Result) { throw "$action 未响应" }
    $reply = $read.Result | ConvertFrom-Json -Depth 32
    if ($reply.error) { throw "$action $($reply.error)" }
    return $reply.result
}
function Await([string]$label, [scriptblock]$condition) {
    $until = [DateTime]::UtcNow.AddSeconds(18)
    do {
        $result = & $condition
        if ($result) { return $result }
        Start-Sleep -Milliseconds 130
    } while ([DateTime]::UtcNow -lt $until)
    throw "等待超时：$label"
}
function Named([string]$name) {
    return $window.FindFirst($descendants,[System.Windows.Automation.PropertyCondition]::new($automation::NameProperty,$name))
}
function Click-Name([string]$name) {
    $element = Await $name { Named $name }
    $element.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
}
function By-IdSuffix([string]$idSuffix) {
    return $window.FindAll($descendants,$all) | Where-Object { $_.Current.AutomationId.EndsWith($idSuffix) } | Select-Object -First 1
}
function Fill($element, [string]$text) {
    $element.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).SetValue($text)
}
function Stop-Node($process) {
    if ($process -and !$process.HasExited) {
        $process.Kill()
        $process.WaitForExit()
    }
}

try {
    $remote = Start-Node 'GuiPeer' $true
    $remoteLog = $remote.StandardError.ReadToEndAsync()
    $peer = (Query 'state').local
    $desktop = Start-Node 'GuiDesktop' $false
    $desktopLog = $desktop.StandardError.ReadToEndAsync()
    # Qt 在 QML 窗口创建前可能短暂建立内部 HWND，以界面中的“设置”识别真实窗口。
    $window = Await 'Qt 主窗口' {
        $desktop.Refresh()
        if ($desktop.HasExited) { throw "GUI 进程退出 $($desktop.ExitCode)" }
        if ($desktop.MainWindowHandle -eq [IntPtr]::Zero) { return }
        $candidate = $automation::FromHandle($desktop.MainWindowHandle)
        if ($candidate.Current.FrameworkId -eq 'Qt' -and $candidate.FindFirst($descendants,[System.Windows.Automation.PropertyCondition]::new($automation::NameProperty,'设置'))) { $candidate }
    }
    Click-Name '设置'
    $whitelist = Await '仅允许白名单设备' { Named '仅允许白名单设备' }
    $whitelist.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern).Toggle()
    Click-Name '保存本机设置'
    Click-Name '设备与通道'
    Click-Name '添加设备'
    $tab = Await '通过邀请或身份卡添加设备' { By-IdSuffix '.addByCard' }
    $selectTab = $null
    if ($tab.TryGetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern, [ref]$selectTab)) {
        $selectTab.Select()
    } else {
        $tab.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    }
    $pairBox = Await '身份卡输入框' { By-IdSuffix '.pairCard' }
    $invitation = Query 'createInvite'
    Fill $pairBox $invitation
    Click-Name '查看身份与指纹'
    $admit = Await '配对需要明确加入白名单' { Named '将此身份加入本范围白名单' }
    $pairButton = Await '配对按钮' { Named '确认指纹并申请配对' }
    if ($pairButton.Current.IsEnabled) { throw '未勾选加入白名单时配对按钮应禁用' }
    $admit.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern).Toggle()
    Click-Name '确认指纹并申请配对'
    $request = Await '对端收到配对申请' { (Query 'state').pairRequests | Select-Object -First 1 }
    Query 'answerPair' @{id=$request.id;allow=$true} | Out-Null
    Await '认证通道建立' { (Query 'state').channels | Where-Object { $_.id -eq $request.peerId -and $_.online } } | Out-Null
    Click-Name '返回会话'
    Click-Name 'GuiPeer'
    $draft = Await '消息输入框' {
        $window.FindAll($descendants,$all) | Where-Object { $_.Current.AutomationId.EndsWith('.draft') } | Select-Object -First 1
    }
    $outgoing = '界面发送的文字 ' + [Guid]::NewGuid()
    Fill $draft $outgoing
    Click-Name '发送'
    Await '对端保存文字' { (Query 'state').messages | Where-Object text -eq $outgoing } | Out-Null
    Click-Name '已送达'
    Await '逐台回执窗口' { Named '收件详情' } | Out-Null
    Click-Name '关闭'

    Query 'setAutoAccept' @{ id=$request.peerId; allow=$true } | Out-Null
    $upload = Join-Path $runDir 'GUI 选取附件.bin'
    $payload = [byte[]]::new(270000)
    [Random]::new(42).NextBytes($payload)
    [IO.File]::WriteAllBytes($upload, $payload)
    Click-Name '选择附件'
    $native = Await 'Windows 文件选择器' { Named '选择要发送的文件' }
    [LinkDeskFileDialog]::SelectFile([IntPtr]$native.Current.NativeWindowHandle, $upload)
    Await '附件加入草稿' { Named 'GUI 选取附件.bin' } | Out-Null
    Click-Name '发送'
    $saved = Await '对端保存 Windows 文件选择器中的附件' {
        (Query 'state').messages | ForEach-Object { $_.items } | Where-Object { $_.name -eq 'GUI 选取附件.bin' -and $_.path -and (Test-Path -LiteralPath $_.path) }
    }
    $uploadHash = (Get-FileHash -LiteralPath $upload).Hash
    if ($uploadHash -ne (Get-FileHash -LiteralPath $saved.path).Hash) { throw '选取附件传输后摘要不一致' }

    # 从对端发送真实附件，桌面确认后核对落盘文件和对端读取的最终回执。
    $sourceFile = Join-Path $runDir 'GUI 文件收件.txt'
    [IO.File]::WriteAllText($sourceFile, '收件内容 ' + [Guid]::NewGuid(), $utf8)
    Query 'sendDraft' @{ recipients=@($request.peerId); text='给桌面的文件'; files=@($sourceFile) } | Out-Null
    Click-Name '接收'
    Await '附件持久化回执' {
        (Query 'state').messages | Where-Object { $_.outgoing -and $_.text -eq '给桌面的文件' -and $_.deliveries[0].code -eq 'delivered' }
    } | Out-Null
    $hash = (Get-FileHash -LiteralPath $sourceFile).Hash
    $received = @(Get-ChildItem -LiteralPath (Join-Path $runDir 'GuiDesktop') -File -Recurse |
        Where-Object Length -eq ([IO.FileInfo]$sourceFile).Length |
        Where-Object { (Get-FileHash -LiteralPath $_.FullName).Hash -eq $hash })
    if ($received.Count -ne 1) { throw "落盘数量 $($received.Count)" }
    Click-Name '设置'
    Click-Name '设备与通道'
    $pathSettings = Await '单条通道设置' {
        $window.FindAll($descendants, $all) | Where-Object { $_.Current.Name -like '配置通道 *' } | Select-Object -First 1
    }
    $pathSettings.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    Await '单通道对端规则' { Named '对端声明' } | Out-Null
    Click-Name '关闭'
    Click-Name '设备网络'
    Click-Name '开始探测'
    Await '两节点拓扑图' { Named '2 台在线设备' } | Out-Null
    # 用另一端收到的设备信息确认平台确实走过网络。自定义图标仅在桌面这份资料中可见。
    Await '对端收到桌面的 Windows 平台信息' {
        (Query 'state').devices | Where-Object { $_.id -eq $request.peerId -and $_.platform -eq 'windows' }
    } | Out-Null
    $resetIcon = Await '已选设备默认使用平台图标' { Named '恢复平台图标' }
    if ($resetIcon.Current.IsEnabled) { throw '新资料中不应已有自定义图标' }
    Add-Type -AssemblyName System.Drawing
    $iconPath = Join-Path $runDir '测试图标 #1.png'
    $bitmap = [Drawing.Bitmap]::new(32, 32)
    try {
        $bitmap.SetPixel(16, 16, [Drawing.Color]::Blue)
        $bitmap.Save($iconPath, [Drawing.Imaging.ImageFormat]::Png)
    } finally { $bitmap.Dispose() }
    Click-Name '更换图标'
    $picker = Await '设备图标文件选择器' { Named '选择设备图标' }
    [LinkDeskFileDialog]::SelectFile([IntPtr]$picker.Current.NativeWindowHandle, $iconPath)
    Await '自定义图标已生效' { (Named '恢复平台图标').Current.IsEnabled } | Out-Null
    if (((Query 'state').devices | Where-Object id -eq $request.peerId).customIcon) { throw '桌面的图标路径出现在对端资料中' }
    Click-Name '恢复平台图标'
    Await '重新采用平台图标' {
        $element = Named '恢复平台图标'
        $element -and !$element.Current.IsEnabled
    } | Out-Null
    Write-Output "Windows GUI 通过：白名单与一次性邀请、文字送达回执、收件确认、通道规则、两节点平台公告、从文件选择器更换并恢复设备图标。"
    Write-Output "GuiDesktop → GuiPeer   $($payload.Length) B   SHA-256 $uploadHash"
    Write-Output "GuiPeer → GuiDesktop   $(([IO.FileInfo]$sourceFile).Length) B   SHA-256 $hash"
    Write-Output "LinkDesk.exe SHA-256 $((Get-FileHash -LiteralPath $program).Hash)"
} finally {
    Stop-Node $desktop
    if ($remote -and !$remote.HasExited) {
        try { Query 'quit' | Out-Null; $null = $remote.WaitForExit(2000) } catch {}
    }
    Stop-Node $remote
    $guiErrors = if ($desktopLog) { $desktopLog.GetAwaiter().GetResult() }
    $peerErrors = if ($remoteLog) { $remoteLog.GetAwaiter().GetResult() }
    if ($guiErrors) { Write-Warning $guiErrors }
    if ($peerErrors) { Write-Warning $peerErrors }
    $resolved = (Resolve-Path -LiteralPath $runDir).Path
    if ([IO.Path]::GetDirectoryName($resolved).TrimEnd('\') -eq $tempRoot.TrimEnd('\') -and
        [IO.Path]::GetFileName($resolved).StartsWith('LinkDesk-gui-')) {
        Remove-Item -Recurse -Force -LiteralPath $resolved
    }
}
if ($guiErrors -match 'qrc:/.+\.qml:\d+|Unable to assign|is not installed|TypeError|ReferenceError') {
    throw "Qt Quick 运行期错误：$guiErrors"
}
