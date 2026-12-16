[CmdletBinding()]
param(
    [string]$QtKit = 'C:\Qt\6.11.2\mingw_64',
    [string]$Compiler = 'C:\Qt\Tools\mingw1310_64',
    [string]$ToolsDir = 'C:\Qt\Tools',
    [string]$OpenSsl = 'C:\msys64\ucrt64',
    [string]$BuildDir = 'build',
    [switch]$Test
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$build = [IO.Path]::GetFullPath((Join-Path $root $BuildDir))
$cmake = Join-Path $ToolsDir 'CMake_64/bin/cmake.exe'
$ninja = Join-Path $ToolsDir 'Ninja/ninja.exe'
$previousPath = $env:Path
try {
    $env:Path = "$QtKit\bin;$Compiler\bin;$env:Path"
    $headers = Join-Path $build 'crypto-headers'
    New-Item -ItemType Directory -Path $headers -Force | Out-Null
    # 单独暴露 OpenSSL 的头文件，避免 MSYS2 与 Qt kit 的 Windows 运行库头文件混用。
    if (!(Test-Path "$headers/openssl")) {
        New-Item -ItemType Junction -Path "$headers/openssl" -Target "$OpenSsl/include/openssl" | Out-Null
    }
    & $cmake -S $root -B $build -G Ninja "-DCMAKE_MAKE_PROGRAM=$ninja" "-DCMAKE_PREFIX_PATH=$QtKit" "-DCMAKE_CXX_COMPILER=$Compiler/bin/g++.exe" "-DOPENSSL_INCLUDE_DIR=$headers" "-DLIB_EAY=$OpenSsl/lib/libcrypto.dll.a" "-DSSL_EAY=$OpenSsl/lib/libssl.dll.a" -DCMAKE_BUILD_TYPE=Release
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    & $cmake --build $build --parallel 8
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    Copy-Item "$OpenSsl/bin/libssl-3-x64.dll","$OpenSsl/bin/libcrypto-3-x64.dll" -Destination $build -Force
    if ($Test) {
        & (Join-Path $ToolsDir 'CMake_64/bin/ctest.exe') --test-dir $build --output-on-failure
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
    }
} finally {
    $env:Path = $previousPath
}
