[CmdletBinding()]
param(
    [string]$QtKit = 'C:\Qt\6.11.2\mingw_64',
    [string]$Compiler = 'C:\Qt\Tools\mingw1310_64',
    [string]$OpenSsl = 'C:\msys64\ucrt64',
    [string]$InnoCompiler,
    [string]$BuildDir = 'build'
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Split-Path -Parent $PSScriptRoot)).Path
$build = [IO.Path]::GetFullPath((Join-Path $root $BuildDir))
$exe = Join-Path $build 'LinkDesk.exe'
if (!(Test-Path -LiteralPath $exe -PathType Leaf)) { throw 'Run scripts/build.ps1 first.' }
$distRoot = Join-Path $root 'dist'
$dist = Join-Path $distRoot 'windows'
$work = Join-Path $root ('build/package-' + [Guid]::NewGuid().ToString('N'))
$data = Join-Path $work 'payload'
$project = Select-String -LiteralPath "$root/CMakeLists.txt" -Pattern '^project\(LinkDesk VERSION ([0-9]+\.[0-9]+\.[0-9]+)\s'
if (!$project) { throw 'Cannot read the LinkDesk project version from CMakeLists.txt.' }
$version = $project.Matches[0].Groups[1].Value
$exeVersion = (Get-Item -LiteralPath $exe).VersionInfo.ProductVersion
if ($exeVersion -ne $version) { throw "Version mismatch: executable $exeVersion, project $version." }
if (!$InnoCompiler) {
    $InnoCompiler = @("$root/build/tools/InnoSetup/ISCC.exe", "${env:ProgramFiles(x86)}/Inno Setup 6/ISCC.exe",
        "$env:LOCALAPPDATA/Programs/Inno Setup 6/ISCC.exe", (Get-Command ISCC.exe -ErrorAction SilentlyContinue).Source) |
        Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Leaf) } | Select-Object -First 1
}
if (!$InnoCompiler) { throw 'Install Inno Setup 6.7.4 or specify -InnoCompiler <path to ISCC.exe>.' }
$InnoCompiler = (Resolve-Path -LiteralPath $InnoCompiler).Path
$fileName = "LinkDesk-$version-windows-x64-setup.exe"
$originalPath = $env:Path

function Assert-GeneratedChild([string]$candidate, [string]$parent) {
    $real = (Resolve-Path -LiteralPath $candidate).Path
    $base = (Resolve-Path -LiteralPath $parent).Path.TrimEnd('\') + '\'
    if (!$real.StartsWith($base, [StringComparison]::OrdinalIgnoreCase) -or
        ((Get-Item -LiteralPath $real).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Unexpected package path: $real"
    }
}

New-Item -ItemType Directory -Force -Path $distRoot | Out-Null
Assert-GeneratedChild $distRoot $root
New-Item -ItemType Directory -Force -Path $data,$dist | Out-Null
Assert-GeneratedChild $dist $distRoot
Assert-GeneratedChild $work (Join-Path $root 'build')
$packageLock = $null
$keepWork = $false
try {
    $packageLock = [IO.File]::Open("$root/build/package.lock", 'OpenOrCreate', 'ReadWrite', 'None')
    $env:Path = "$QtKit\bin;$Compiler\bin;$OpenSsl\bin;$env:Path"
    Copy-Item -LiteralPath $exe -Destination $data
    & "$QtKit/bin/windeployqt.exe" --release --compiler-runtime --no-system-d3d-compiler --no-system-dxc-compiler --no-opengl-sw --qmldir "$root/ui/qml" --translations zh_CN,zh_TW,en,ja --force-openssl --skip-plugin-types qmltooling --exclude-plugins qsqlibase,qsqlmimer,qsqloci,qsqlodbc,qsqlpsql,qpdf "$data/LinkDesk.exe"
    if ($LASTEXITCODE) { throw "windeployqt failed: $LASTEXITCODE" }
    Copy-Item -LiteralPath "$OpenSsl/bin/libcrypto-3-x64.dll","$OpenSsl/bin/libssl-3-x64.dll" -Destination $data

    # 固定部署目录，便携版和安装版各自加载随包提供的 Qt、QML 和 TLS 插件。
    Set-Content -Encoding ascii -Path "$data/qt.conf" -Value "[Paths]`nPrefix=.`nPlugins=.`nQmlImports=qml`nTranslations=translations"
    foreach ($file in 'LinkDesk.exe','Qt6Core.dll','libstdc++-6.dll','platforms/qwindows.dll',
        'imageformats/qsvg.dll','imageformats/qico.dll','Qt6Svg.dll',
        'tls/qopensslbackend.dll','sqldrivers/qsqlite.dll','qml/QtQuick/Controls/Basic/qmldir',
        'Qt6QuickEffects.dll','qml/QtQuick/Effects/effectsplugin.dll','qml/QtQuick/Effects/qmldir',
        'translations/qt_ja.qm','translations/qt_zh_CN.qm','translations/qt_zh_TW.qm') {
        if (!(Test-Path -LiteralPath "$data/$file" -PathType Leaf)) { throw "Deployment missing: $file" }
    }

    $licenses = Join-Path $data 'licenses'
    New-Item -ItemType Directory -Path "$licenses/qt-sbom" -Force | Out-Null
    $qtRoot = Split-Path -Parent (Split-Path -Parent $QtKit)
    Copy-Item -LiteralPath "$qtRoot/Licenses/LICENSE" -Destination "$licenses/Qt-LICENSE.txt"
    Copy-Item -LiteralPath (Join-Path (Split-Path -Parent $InnoCompiler) "license.txt") -Destination "$licenses/Inno-Setup.txt"
    foreach ($module in 'qtbase','qtdeclarative','qtsvg','qttranslations','qtshadertools') {
        Get-ChildItem -LiteralPath "$QtKit/sbom" -Filter "$module-*.spdx.json" |
            Copy-Item -Destination "$licenses/qt-sbom"
    }
    Copy-Item -LiteralPath "$OpenSsl/share/licenses/openssl/LICENSE" -Destination "$licenses/OpenSSL-LICENSE.txt"
    foreach ($suite in 'gcc','mingw-w64','winpthreads') {
        Copy-Item -LiteralPath "$Compiler/licenses/$suite" -Recurse -Destination $licenses
    }
    Copy-Item -LiteralPath "$root/LICENSE","$root/packaging/ThirdParty.txt" -Destination $data
    New-Item -ItemType Directory -Path "$data/validation" -Force | Out-Null
    Copy-Item -LiteralPath "$root/tests/windows_lan.py","$root/tests/windows_e2e.py","$root/tests/windows_benchmark.py","$root/docs/windows-lan.md" -Destination "$data/validation"
    & $InnoCompiler "/DReleaseVersion=$version" "/DBrandIcon=$root/ui/assets/LinkDesk.ico" `
        "/DBuildOutput=$work" "/DPayload=$data" "$root/packaging/windows/LinkDesk.iss"
    if ($LASTEXITCODE -or !(Test-Path -LiteralPath "$work/$fileName" -PathType Leaf)) { throw "ISCC failed: $LASTEXITCODE" }

    # 版本目录和通用入口各自可移动。所有产物先就绪，再按顺序发布；中途出错逐项还原。
    Set-Content -Encoding ascii -LiteralPath "$data/.linkdesk-package" -Value $version
    $archive = "LinkDesk-$version"
    $sumsName = "LinkDesk-$version-windows-SHA256SUMS"
    $stage = New-Item -ItemType Directory -Path "$work/staged"
    $previous = New-Item -ItemType Directory -Path "$work/previous"
    Move-Item -LiteralPath $data -Destination "$stage/LinkDesk"
    Copy-Item -LiteralPath "$stage/LinkDesk" -Recurse -Destination "$stage/$archive"
    Move-Item -LiteralPath "$work/$fileName" -Destination "$stage/$fileName"
    $setupHash = (Get-FileHash -LiteralPath "$stage/$fileName").Hash.ToLowerInvariant()
    $appHash = (Get-FileHash -LiteralPath "$stage/$archive/LinkDesk.exe").Hash.ToLowerInvariant()
    [IO.File]::WriteAllText("$stage/$sumsName", "$setupHash  $fileName`n$appHash  $archive/LinkDesk.exe`n",
        [Text.Encoding]::ASCII)
    $names = @('LinkDesk', $archive, $fileName, $sumsName)
    foreach ($name in $names) {
        $dest = Join-Path $dist $name
        if (Test-Path -LiteralPath $dest) {
            Assert-GeneratedChild $dest $dist
            if ($name -in 'LinkDesk',$archive -and !(Test-Path -LiteralPath "$dest/.linkdesk-package" -PathType Leaf)) {
                throw "Unmanaged directory: $dest"
            }
        }
    }
    $moved = [Collections.Generic.List[string]]::new()
    try {
        foreach ($name in $names) {
            $dest = Join-Path $dist $name
            if (Test-Path -LiteralPath $dest) {
                Move-Item -LiteralPath $dest -Destination "$previous/$name"
            }
            $moved.Add($name)
            Move-Item -LiteralPath "$stage/$name" -Destination $dest
        }
    } catch {
        $keepWork = $true
        $moved.Reverse()
        foreach ($name in $moved) {
            $dest = Join-Path $dist $name
            if (Test-Path -LiteralPath $dest) {
                Assert-GeneratedChild $dest $dist
                Move-Item -LiteralPath $dest -Destination "$stage/$name"
            }
            if (Test-Path -LiteralPath "$previous/$name") {
                Move-Item -LiteralPath "$previous/$name" -Destination $dest
            }
        }
        throw
    }
    Get-Content -LiteralPath "$dist/$sumsName"
} finally {
    $env:Path = $originalPath
    if ($packageLock) { $packageLock.Dispose() }
    if (!$keepWork) {
        Assert-GeneratedChild $work (Join-Path $root 'build')
        Remove-Item -LiteralPath $work -Recurse -Force
    }
}
