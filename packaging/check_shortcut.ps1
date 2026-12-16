param(
    [Parameter(Mandatory)][string]$Shortcut,
    [Parameter(Mandatory)][string]$Application,
    [Parameter(Mandatory)][string]$Setup,
    [Parameter(Mandatory)][string]$BrandIcon
)
$ErrorActionPreference = 'Stop'

# 读取装到开始菜单的 .lnk，检查它保存的目标和图标位置。
$shell = New-Object -ComObject WScript.Shell
$link = $shell.CreateShortcut($Shortcut)
$iconPath, $index = $link.IconLocation -split ',(?=[^,]+$)'
if ($link.TargetPath -ne $Application -or [IO.Path]::GetFullPath($iconPath.Trim('"')) -ne $Application -or $index.Trim() -ne '0') {
    throw "Unexpected shortcut target or icon location: $($link.TargetPath), $($link.IconLocation)"
}

Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies 'System.Drawing' -TypeDefinition @'
using System;
using System.Drawing;
using System.Runtime.InteropServices;

public static class LinkDeskShellIcon {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct FileInfo {
        public IntPtr icon;
        public int index;
        public uint attributes;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] public string displayName;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 80)] public string typeName;
    }
    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr SHGetFileInfo(string path, uint attributes, out FileInfo info, uint size, uint flags);
    [DllImport("user32.dll")] static extern bool DestroyIcon(IntPtr icon);

    public static Bitmap Read(string path, bool useFileAttributes) {
        FileInfo info;
        // SHGFI_ICON | SHGFI_LARGEICON. 读取通用 EXE 图标时只按文件类型查询。
        uint flags = 0x100u | (useFileAttributes ? 0x10u : 0);
        if (SHGetFileInfo(path, 0x80, out info, (uint)Marshal.SizeOf(typeof(FileInfo)), flags) == IntPtr.Zero)
            throw new InvalidOperationException("Shell could not read icon: " + path);
        try {
            using (var icon = Icon.FromHandle(info.icon)) return icon.ToBitmap();
        } finally { DestroyIcon(info.icon); }
    }
}
'@

# Windows 可在图标底部叠加快捷方式箭头和 UAC 徽标。比较上半部的 ARGB 像素。
function Get-IconPixels([Drawing.Bitmap]$Image) {
    $stream = [IO.MemoryStream]::new()
    try {
        for ($y = 0; $y -lt [int]($Image.Height / 2); $y++) {
            for ($x = 0; $x -lt $Image.Width; $x++) {
                $bytes = [BitConverter]::GetBytes($Image.GetPixel($x,$y).ToArgb())
                $stream.Write($bytes, 0, $bytes.Length)
            }
        }
        $sha = [Security.Cryptography.SHA256]::Create()
        try { return [BitConverter]::ToString($sha.ComputeHash($stream.ToArray())).Replace('-', '') }
        finally { $sha.Dispose() }
    } finally { $stream.Dispose() }
}

$reference = [LinkDeskShellIcon]::Read($BrandIcon, $false)
try { $expected = Get-IconPixels $reference } finally { $reference.Dispose() }
foreach ($file in @($Shortcut, $Application, $Setup)) {
    $image = [LinkDeskShellIcon]::Read($file, $false)
    try {
        if ((Get-IconPixels $image) -ne $expected) { throw "Incorrect product icon: $file" }
    } finally { $image.Dispose() }
}
$generic = [LinkDeskShellIcon]::Read('unused.exe', $true)
try {
    if ((Get-IconPixels $generic) -eq $expected) { throw 'Brand icon matches the Windows generic executable icon.' }
} finally { $generic.Dispose() }
Write-Output $expected
