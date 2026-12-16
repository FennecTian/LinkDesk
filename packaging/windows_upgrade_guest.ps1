# 由 windows_upgrade_test.py 在一次性 Windows Sandbox 内调用。
$ErrorActionPreference = 'Stop'
if ($env:USERNAME -ne 'WDAGUtilityAccount' -or
    -not (Test-Path -LiteralPath 'C:\UpgradeInput\expected.txt') -or
    -not (Test-Path -LiteralPath 'C:\UpgradeResult' -PathType Container)) {
    throw 'Run packaging/windows_upgrade_test.py to create the disposable guest.'
}

$evidence = [ordered]@{ ok = $false; account = [Security.Principal.WindowsIdentity]::GetCurrent().Name }
$stage = 'initialization'
$running = $null
$target = Join-Path $env:LOCALAPPDATA 'Programs\Custom LinkDesk QA'
$application = Join-Path $target 'LinkDesk.exe'
$setup = 'C:\UpgradeInput\setup.exe'
$legacy = 'C:\UpgradeInput\legacy.exe'
$base = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall'
$otherKeyName = [guid]::NewGuid().ToString('B')

function Set-Stage([string]$Name) {
    $script:stage = $Name
    Set-Content -LiteralPath C:\UpgradeResult\stage.txt -Encoding UTF8 -Value $Name
}
function Assert-Result([bool]$Ok, [string]$Message) {
    if (!$Ok) { throw $Message }
}
function Run-Installer([string]$Path, [string[]]$Arguments, [int]$Timeout = 150) {
    # Windows PowerShell 的 Start-Process 用空格拼接 ArgumentList，因此分别为含空格的参数加双引号。
    $quoted = @($Arguments | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } })
    $p = Start-Process -FilePath $Path -ArgumentList $quoted -WindowStyle Hidden -PassThru
    if (!$p.WaitForExit($Timeout * 1000)) { throw "Timed out during $stage" }
    return $p.ExitCode
}
function Product-Entries {
    foreach ($hive in 'HKCU:', 'HKLM:') {
        foreach ($prefix in 'Software\Microsoft','Software\WOW6432Node\Microsoft') {
            $key = "$hive\$prefix\Windows\CurrentVersion\Uninstall"
            if (!(Test-Path -LiteralPath $key)) { continue }
            foreach ($entry in (Get-ChildItem -LiteralPath $key)) {
                $r = Get-ItemProperty -LiteralPath $entry.PSPath
                if ($r.DisplayName -match '^LinkDesk(\s|$)' -and $entry.PSChildName -ne $otherKeyName) { $r }
            }
        }
    }
}
function Check-Shortcut {
    $shell = New-Object -ComObject WScript.Shell
    $links = @(foreach ($group in 'Programs','CommonPrograms') {
        $root = [Environment]::GetFolderPath($group)
        foreach ($file in (Get-ChildItem -LiteralPath $root -Filter '*.lnk' -Recurse -File -ErrorAction SilentlyContinue)) {
            $link = $shell.CreateShortcut($file.FullName)
            if ([IO.Path]::GetFileName($link.TargetPath) -eq 'LinkDesk.exe') {
                [pscustomobject]@{ Path = $file.FullName; Target = $link.TargetPath }
            }
        }
    })
    Assert-Result ($links.Count -eq 1 -and $links[0].Target -eq $application) "Unexpected LinkDesk start menu links: $($links | ConvertTo-Json -Compress)"
    return $links[0].Path
}
function Start-Node {
    $psi = New-Object Diagnostics.ProcessStartInfo
    $psi.FileName = $application
    $psi.Arguments = '--headless --stdio --bind 127.0.0.1 --port 0'
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardInput = $true
    $psi.RedirectStandardOutput = $true
    return [Diagnostics.Process]::Start($psi)
}
function Command($Process, [string]$Action, $Parameters = @{}) {
    $msg = @{ id = 1; action = $Action; args = $Parameters } | ConvertTo-Json -Compress
    $Process.StandardInput.WriteLine($msg)
    $Process.StandardInput.Flush()
    $reader = $Process.StandardOutput.ReadLineAsync()
    if (!$reader.Wait(20000) -or !$reader.Result) { throw "No headless response for $Action" }
    $result = $reader.Result | ConvertFrom-Json
    if ($result.error) { throw $result.error }
    return $result.result
}
function Stop-Node($Process) {
    $null = Command $Process 'quit'
    if (!$Process.WaitForExit(10000)) { throw 'LinkDesk did not exit after quit' }
    Assert-Result ($Process.ExitCode -eq 0) "LinkDesk exit code $($Process.ExitCode)"
    $Process.Dispose()
}
function Check-NewEntry {
    $entries = @(Product-Entries)
    Assert-Result ($entries.Count -eq 1) "Expected a single uninstall entry; found $($entries.Count)"
    $row = $entries[0]
    Assert-Result ($row.PSChildName -eq 'LinkDesk_is1') "Unexpected stable product key $($row.PSChildName)"
    $location = $row.InstallLocation.TrimEnd('\','/')
    Assert-Result ($location -eq $target -and $row.DisplayVersion -eq $newVersion) 'Wrong registered location/version'
    Assert-Result ($row.UninstallString -match '^"([^"]+)"') "Invalid UninstallString $($row.UninstallString)"
    $tool = $Matches[1]
    Assert-Result ((Split-Path -Parent $tool) -eq $target -and (Test-Path -LiteralPath $tool -PathType Leaf)) "Missing registered uninstaller $tool"
    Assert-Result ((Get-FileHash -LiteralPath $application -Algorithm SHA256).Hash -eq $appHash) 'Installed binary differs from portable release'
    return $tool
}

try {
    Set-Stage 'old installation'
    Assert-Result (@(Product-Entries).Count -eq 0 -and !(Test-Path -LiteralPath $target)) 'Guest not clean'
    $appHash = (Get-Content -LiteralPath C:\UpgradeInput\expected.txt -Raw).Trim()
    $evidence.legacyInstallerSha256 = (Get-FileHash -LiteralPath $legacy).Hash.ToLowerInvariant()
    $evidence.installerSha256 = (Get-FileHash -LiteralPath $setup).Hash.ToLowerInvariant()
    $legacyCode = Run-Installer $legacy @('--root', $target, '--accept-licenses', '--confirm-command', '--default-answer', 'install')
    Assert-Result ($legacyCode -eq 0 -and (Test-Path -LiteralPath $application)) "IFW install failed: $legacyCode"
    $before = @(Product-Entries)
    Assert-Result ($before.Count -eq 1) "Old IFW did not create exactly one entry: $($before.Count)"
    $evidence.oldVersion = (Get-Item -LiteralPath $application).VersionInfo.ProductVersion
    $oldHash = (Get-FileHash -LiteralPath $application).Hash
    $oldLink = Check-Shortcut
    $running = Start-Node
    $null = Command $running 'saveLocal' @{ name = 'Upgrade QA' }
    $oldState = (Command $running 'state').local
    Assert-Result ($oldState.id -and $oldState.fingerprint -and $oldState.name -eq 'Upgrade QA') 'Legacy identity or settings missing'
    $profile = Split-Path -Parent $oldState.draftDirectory
    $identity = Join-Path $profile 'identity.dpapi'
    $identityHash = (Get-FileHash -LiteralPath $identity).Hash

    Set-Stage 'locked old installation'
    $quiet = @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART')
    $log = Join-Path $env:TEMP 'LinkDesk-install.log'
    $exitCode = Run-Installer $setup ($quiet + "/LOG=$log")
    Assert-Result ($exitCode -ne 0 -and !$running.HasExited) "Locked installer returned $exitCode; running=$(!$running.HasExited)"
    Assert-Result ((Get-FileHash -LiteralPath $application).Hash -eq $oldHash) 'Old executable changed during failed upgrade'
    Assert-Result (@(Product-Entries).Count -eq 1 -and (Test-Path -LiteralPath $oldLink)) 'Failed upgrade damaged old registration/shortcut'
    Assert-Result ((Command $running 'state').local.id -eq $oldState.id) 'Old node stopped working during failed upgrade'
    Stop-Node $running
    $running = $null
    $evidence.lockedUpgradeExit = $exitCode

    # 一个旧维护程序可能被多个 GUID 指向。复制真实旧键以覆盖这一历史情况。
    Set-Stage 'duplicate uninstall keys'
    $duplicate = Join-Path $base ([guid]::NewGuid().ToString('B'))
    Copy-Item -LiteralPath $before[0].PSPath -Destination $duplicate -Recurse
    Assert-Result (@(Product-Entries).Count -eq 2) 'Could not seed duplicate legacy registration'
    # 另一个目录可能位于离线移动盘，不能从本次升级推断其登记已失效。
    $otherKey = Join-Path $base $otherKeyName
    $otherTarget = Join-Path $env:LOCALAPPDATA 'Offline LinkDesk QA'
    $otherCommand = '"' + $otherTarget + '\LinkDeskMaintenance.exe" --start-uninstaller'
    Copy-Item -LiteralPath $before[0].PSPath -Destination $otherKey -Recurse
    Set-ItemProperty -LiteralPath $otherKey -Name InstallLocation -Value $otherTarget
    Set-ItemProperty -LiteralPath $otherKey -Name UninstallString -Value $otherCommand

    foreach ($pass in 1..2) {
        if ($pass -eq 1) { Set-Stage 'automatic upgrade to existing directory' } else { Set-Stage 'repeat install' }
        $exitCode = Run-Installer $setup ($quiet + "/LOG=$log")
        Assert-Result ($exitCode -eq 0) "Setup failed in $stage with $exitCode"
        $newVersion = (Get-Item -LiteralPath $application).VersionInfo.ProductVersion
        Assert-Result ([version]$newVersion -gt [version]$evidence.oldVersion) 'The legacy binary is still present'
        $uninstaller = Check-NewEntry
        Assert-Result (!(Test-Path -LiteralPath (Join-Path $target 'LinkDeskMaintenance.exe'))) 'Old maintenance program remains'
        $shortcut = Check-Shortcut
        if ($pass -eq 1) {
            $evidence.startMenuBrandPixelsSha256 = & 'C:\UpgradeInput\check_shortcut.ps1' -Shortcut $shortcut -Application $application -Setup $setup -BrandIcon 'C:\UpgradeInput\LinkDesk.ico'
        }
        $running = Start-Node
        $state = (Command $running 'state').local
        Assert-Result ($state.id -eq $oldState.id -and $state.fingerprint -eq $oldState.fingerprint -and $state.name -eq 'Upgrade QA') "Profile changed during $stage"
        Stop-Node $running
        $running = $null
    }
    $evidence.newVersion = $newVersion
    $evidence.legacyDuplicatesBeforeUpgrade = 2
    $evidence.finalUninstallKey = 'LinkDesk_is1'
    $evidence.installedSha256 = $appHash

    Set-Stage 'registered uninstall'
    $exitCode = Run-Installer $uninstaller $quiet
    Assert-Result ($exitCode -eq 0) "Uninstall failed: $exitCode"
    Assert-Result (!(Test-Path -LiteralPath $application) -and !(Test-Path -LiteralPath $shortcut) -and
        !(Test-Path -LiteralPath $oldLink) -and @(Product-Entries).Count -eq 0) 'Uninstall left an executable, shortcut or uninstall row'
    Assert-Result ((Get-FileHash -LiteralPath $identity).Hash -eq $identityHash) 'Uninstall changed the profile identity'
    Assert-Result ((Get-ItemProperty -LiteralPath $otherKey).UninstallString -eq $otherCommand) 'Unrelated installation registration changed'
    $evidence.otherUninstallEntryPreserved = $true
    $evidence.profilePreservedAfterUninstall = $true
    $evidence.ok = $true
} catch {
    $evidence.failedStage = $stage
    $evidence.error = $_.Exception.Message
    if ($log -and (Test-Path -LiteralPath $log)) { $evidence.installerLogTail = @(Get-Content -LiteralPath $log -Tail 22) }
} finally {
    if ($running -and !$running.HasExited) { $running.Kill(); $running.WaitForExit() }
    $evidence | ConvertTo-Json -Depth 6 | Set-Content -Encoding UTF8 -LiteralPath C:\UpgradeResult\result.tmp
    Move-Item -LiteralPath C:\UpgradeResult\result.tmp -Destination C:\UpgradeResult\result.json
    shutdown.exe /s /t 0
}
