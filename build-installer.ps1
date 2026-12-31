#requires -Version 5.1
# 编译原生版 Windows 安装程序（.NET Framework csc，无需管理员权限；安装时注册「应用和功能」卸载项与开始菜单卸载入口）
# 用法：pwsh -File build-installer.ps1 [-PayloadZip <安装载荷 zip 路径>] [-OutFile <输出 exe 路径>]
param(
    [string]$PayloadZip = '',
    [string]$OutFile = ''
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$csc = Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
$src = Join-Path $root 'installer\Setup.cs'
$icon = Join-Path $root 'res\app.ico'
if (-not $PayloadZip) { $PayloadZip = Join-Path $root 'build\payload-v2.2.0.zip' }
if (-not $OutFile) { $OutFile = Join-Path $root 'dist\github-accelerator-native-setup-v2.2.0.exe' }

if (-not (Test-Path -LiteralPath $csc)) { throw "未找到 csc.exe: $csc" }
if (-not (Test-Path -LiteralPath $PayloadZip)) { throw "未找到载荷 zip: $PayloadZip" }
if (-not (Test-Path -LiteralPath $src)) { throw "未找到安装器源码: $src" }
if (-not (Test-Path -LiteralPath $icon)) { throw "未找到图标: $icon" }

$outDir = Split-Path -Parent $OutFile
if ($outDir -and -not (Test-Path -LiteralPath $outDir)) { New-Item -ItemType Directory -Path $outDir -Force | Out-Null }

& $csc /nologo /target:winexe /platform:anycpu /optimize+ /codepage:65001 `
    "/win32icon:$icon" `
    /r:System.dll /r:System.Drawing.dll /r:System.Windows.Forms.dll `
    /r:System.IO.Compression.dll /r:System.IO.Compression.FileSystem.dll `
    "/resource:$PayloadZip,payload.zip" `
    "/out:$OutFile" $src
if ($LASTEXITCODE -ne 0) { throw "csc 编译安装程序失败，退出码 $LASTEXITCODE" }
Write-Output ("已生成原生版安装程序: {0} ({1} bytes)" -f $OutFile, (Get-Item -LiteralPath $OutFile).Length)
