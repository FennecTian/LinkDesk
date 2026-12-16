# 在 Windows 上按 ABI 构建和验证发布 APK。签名凭据属于发布者，保存在仓库之外。
[CmdletBinding()]
param(
    [ValidateSet('arm64-v8a', 'x86_64')][string[]]$Abi = @('arm64-v8a', 'x86_64'),
    [string]$QtRoot = 'C:\Qt\6.11.2',
    [string]$QtTools = 'C:\Qt\Tools',
    [string]$Sdk = "$env:LOCALAPPDATA\Android\Sdk",
    [string]$Jdk = $env:JAVA_HOME,
    [string]$OpenSsl = "$env:LOCALAPPDATA\Android\LinkDesk-dev\openssl-3.5.9",
    [string]$BuildDir,
    [string]$OutputDir = 'dist/android',
    [string]$KeyStore = "$env:LOCALAPPDATA\LinkDesk\AndroidSigning\release.p12",
    [string]$Alias = 'linkdesk-release',
    [switch]$InitializeSigningKey
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$project = Select-String -LiteralPath (Join-Path $root 'CMakeLists.txt') -Pattern '^project\(LinkDesk VERSION ([\d.]+) '
$version = $project.Matches[0].Groups[1].Value
if (!$Jdk) {
    $Jdk = (Get-ChildItem "$env:ProgramFiles\Java" -Directory -Filter 'jdk-21*' |
        Sort-Object Name -Descending | Select-Object -First 1).FullName
}
if (!$Jdk -or !(Test-Path "$Jdk/bin/keytool.exe")) { throw 'Specify -Jdk with a JDK 21 installation.' }
if (!$BuildDir) { $BuildDir = "build-android-$version" }
if (![IO.Path]::IsPathRooted($BuildDir)) { $BuildDir = Join-Path $root $BuildDir }
if (![IO.Path]::IsPathRooted($OutputDir)) { $OutputDir = Join-Path $root $OutputDir }
$KeyStore = [IO.Path]::GetFullPath($KeyStore)
if ($KeyStore.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'The release keystore must be stored outside this repository.'
}
$keyDir = Split-Path $KeyStore -Parent
$credential = "$KeyStore.dpapi"
$ndk = Join-Path $Sdk 'ndk/27.2.12479018'
$sdkTools = Join-Path $Sdk 'build-tools/36.0.0'
$cmake = Join-Path $QtTools 'CMake_64/bin/cmake.exe'
$saved = @{}
foreach ($name in @('JAVA_HOME','ANDROID_HOME','ANDROID_SDK_ROOT','ANDROID_NDK_ROOT','PATH','LINKDESK_ANDROID_STORE_PASSWORD')) {
    $saved[$name] = [Environment]::GetEnvironmentVariable($name)
}
function Invoke-Checked([string]$Program, [string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$([IO.Path]::GetFileName($Program)) exited with $LASTEXITCODE." }
}
try {
    $env:JAVA_HOME = $Jdk
    $env:ANDROID_HOME = $Sdk
    $env:ANDROID_SDK_ROOT = $Sdk
    $env:ANDROID_NDK_ROOT = $ndk
    $env:PATH = "$Jdk\bin;$QtTools\Ninja;$QtTools\CMake_64\bin;$QtRoot\msvc2022_64\bin;$env:PATH"
    if ($InitializeSigningKey) {
        # 仅显式初建时写入签名材料。后续发布必须重用同一证书，仓库内不会保存密码。
        if (Test-Path -LiteralPath $KeyStore) { throw 'A release keystore already exists. Omit -InitializeSigningKey.' }
        if ($keyDir -ne "$env:LOCALAPPDATA\LinkDesk\AndroidSigning") { throw 'Initialize keys only in the dedicated user signing directory.' }
        New-Item -ItemType Directory -Path $keyDir -Force | Out-Null
        $sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
        Invoke-Checked icacls.exe @($keyDir, '/inheritance:r', '/grant:r', "*${sid}:(OI)(CI)F", '*S-1-5-18:(OI)(CI)F')
        if (!(Test-Path -LiteralPath $credential)) {
            $randomBytes = [byte[]]::new(36)
            $rng = [Security.Cryptography.RandomNumberGenerator]::Create()
            try { $rng.GetBytes($randomBytes) } finally { $rng.Dispose() }
            $secret = ConvertTo-SecureString ([Convert]::ToBase64String($randomBytes)) -AsPlainText -Force
            $encrypted = ConvertFrom-SecureString $secret
            $tmp = Join-Path $keyDir ([guid]::NewGuid().ToString('N') + '.dpapi')
            [IO.File]::WriteAllText($tmp, $encrypted)
            [IO.File]::Move($tmp, $credential)
        }
    }
    if (Test-Path -LiteralPath $credential) {
        $secret = ConvertTo-SecureString ([IO.File]::ReadAllText($credential))
        $env:LINKDESK_ANDROID_STORE_PASSWORD = [Net.NetworkCredential]::new('', $secret).Password
    }
    if (!$env:LINKDESK_ANDROID_STORE_PASSWORD) { throw 'Restore the signing credentials or provide LINKDESK_ANDROID_STORE_PASSWORD for your external keystore.' }
    if ($InitializeSigningKey) {
        $pendingKey = Join-Path $keyDir ([guid]::NewGuid().ToString('N') + '.p12')
        Invoke-Checked "$Jdk/bin/keytool.exe" @('-genkeypair','-storetype','PKCS12','-keystore',$pendingKey,
            '-alias',$Alias,'-keyalg','RSA','-keysize','3072','-sigalg','SHA256withRSA','-validity','10950',
            '-dname','CN=LinkDesk Android Release','-storepass:env','LINKDESK_ANDROID_STORE_PASSWORD','-noprompt')
        [IO.File]::Move($pendingKey, $KeyStore)
    }
    if (!(Test-Path -LiteralPath $KeyStore -PathType Leaf)) { throw 'Restore the release keystore, or pass -InitializeSigningKey for a new product.' }
    # Gradle 常驻守护进程及 C++ 工具链无需访问签名口令；只在启动签名器的瞬间提供。
    $signingPassword = $env:LINKDESK_ANDROID_STORE_PASSWORD
    $env:LINKDESK_ANDROID_STORE_PASSWORD = $null
    New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null
    foreach ($targetAbi in $Abi) {
        $kit = if ($targetAbi -eq 'arm64-v8a') { 'android_arm64_v8a' } else { 'android_x86_64' }
        $build = Join-Path $BuildDir $targetAbi
        $ssl = Join-Path $OpenSsl $targetAbi
        Invoke-Checked "$QtRoot/$kit/bin/qt-cmake.bat" @('-S',$root,'-B',$build,'-G','Ninja',
            "-DQT_HOST_PATH=$QtRoot/msvc2022_64","-DANDROID_SDK_ROOT=$Sdk","-DANDROID_NDK_ROOT=$ndk",
            "-DOPENSSL_ROOT_DIR=$ssl","-DCMAKE_FIND_ROOT_PATH=$ssl",'-DCMAKE_BUILD_TYPE=Release',
            '-DQT_ANDROID_DEPLOYMENT_TYPE=RELEASE','-DBUILD_TESTING=OFF')
        Invoke-Checked $cmake @('--build',$build,'--target','apk','--parallel','12')
        $unsigned = Get-ChildItem "$build/android-build*/build/outputs/apk/release/*-unsigned.apk" -File
        if (@($unsigned).Count -ne 1) { throw "Expected one unsigned release APK for $targetAbi." }
        $signed = Join-Path $build "LinkDesk-$version-android-$targetAbi.apk"
        try {
            $env:LINKDESK_ANDROID_STORE_PASSWORD = $signingPassword
            Invoke-Checked "$sdkTools/apksigner.bat" @('sign','--ks',$KeyStore,'--ks-key-alias',$Alias,
                '--ks-pass','env:LINKDESK_ANDROID_STORE_PASSWORD','--v4-signing-enabled','false','--out',$signed,$unsigned.FullName)
        } finally {
            $env:LINKDESK_ANDROID_STORE_PASSWORD = $null
        }
        Invoke-Checked "$sdkTools/apksigner.bat" @('verify','--verbose','--print-certs',$signed)
        Invoke-Checked "$sdkTools/zipalign.exe" @('-c','-P','16','4',$signed)
        $badging = & "$sdkTools/aapt.exe" dump badging $signed
        if ($LASTEXITCODE -ne 0 -or ($badging -match '^application-debuggable') -or
            !($badging -match "^native-code: '$targetAbi'$") -or
            !($badging -match ("^package: name='org.linkdesk.app' .*versionName='" + [regex]::Escape($version) + "'"))) {
            throw "Release manifest or ABI mismatch for $targetAbi."
        }
        $destination = Join-Path $OutputDir ([IO.Path]::GetFileName($signed))
        $pending = Join-Path $OutputDir ([guid]::NewGuid().ToString('N') + '.tmp')
        Copy-Item -LiteralPath $signed -Destination $pending
        [IO.File]::Move($pending, $destination, $true)
        Get-FileHash -Algorithm SHA256 -LiteralPath $destination
        $sbom = Join-Path $OutputDir "licenses/qt-sbom/$targetAbi"
        New-Item -ItemType Directory -Path $sbom -Force | Out-Null
        foreach ($module in 'qtbase','qtdeclarative','qtsvg','qtshadertools','qttranslations') {
            Get-ChildItem -LiteralPath "$QtRoot/$kit/sbom" -Filter "$module-*.spdx.json" |
                Copy-Item -Destination $sbom -Force
        }
    }
    $licenses = Join-Path $OutputDir 'licenses'
    Copy-Item -LiteralPath "$root/LICENSE","$root/packaging/android/ThirdParty.txt" -Destination $OutputDir -Force
    Copy-Item "$root/packaging/android/licenses/*.txt" -Destination $licenses -Force
    Copy-Item -LiteralPath "$(Split-Path -Parent $QtRoot)/Licenses/LICENSE" -Destination "$licenses/Qt-LICENSE.txt" -Force
    Copy-Item -LiteralPath "$OpenSsl/LICENSE.txt" -Destination "$licenses/OpenSSL-LICENSE.txt" -Force
    Copy-Item -LiteralPath "$ndk/NOTICE" -Destination "$licenses/Android-NDK-NOTICE.txt" -Force
    $checksums = Get-ChildItem -LiteralPath $OutputDir -Filter 'LinkDesk-*-android-*.apk' -File |
        Sort-Object Name | ForEach-Object {
            $digest = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
            "$digest  $($_.Name)"
        }
    [IO.File]::WriteAllText((Join-Path $OutputDir 'SHA256SUMS'), ($checksums -join "`n") + "`n")
} finally {
    foreach ($name in $saved.Keys) { [Environment]::SetEnvironmentVariable($name, $saved[$name]) }
}
