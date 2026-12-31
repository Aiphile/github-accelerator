#requires -Version 5.1
# 编译原生版独立卸载程序（.NET Framework csc，无需额外工具）
# 用法：pwsh -File build-uninstaller.ps1 [-OutFile <输出 exe 路径>]
param(
    [string]$OutFile = ''
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$csc = Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
$src = Join-Path $root 'installer\Uninstaller.cs'
$icon = Join-Path $root 'res\app.ico'
if (-not $OutFile) { $OutFile = Join-Path $root 'build\tools\卸载程序.exe' }

if (-not (Test-Path -LiteralPath $csc)) { throw "未找到 csc.exe: $csc" }
if (-not (Test-Path -LiteralPath $src)) { throw "未找到卸载器源码: $src" }
if (-not (Test-Path -LiteralPath $icon)) { throw "未找到图标: $icon" }
$outDir = Split-Path -Parent $OutFile
if ($outDir -and -not (Test-Path -LiteralPath $outDir)) { New-Item -ItemType Directory -Path $outDir -Force | Out-Null }

& $csc /nologo /target:winexe /platform:anycpu /optimize+ /codepage:65001 `
    "/win32icon:$icon" `
    /r:System.dll /r:System.Core.dll /r:System.Drawing.dll /r:System.Windows.Forms.dll /r:System.Web.Extensions.dll `
    "/out:$OutFile" $src
if ($LASTEXITCODE -ne 0) { throw "csc 编译卸载程序失败，退出码 $LASTEXITCODE" }
Write-Output ("已生成原生版卸载程序: {0} ({1} bytes)" -f $OutFile, (Get-Item -LiteralPath $OutFile).Length)
