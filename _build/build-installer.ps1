# 编译 Windows 安装程序（使用系统自带的 .NET Framework csc，无需安装额外工具）
# 用法：
#   powershell -ExecutionPolicy Bypass -File _build\build-installer.ps1 `
#       -PayloadZip <便携包 zip 路径> -OutFile <输出 exe 路径>
param(
    [Parameter(Mandatory = $true)][string]$PayloadZip,
    [Parameter(Mandatory = $true)][string]$OutFile
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
$csc = Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
$src = Join-Path $PSScriptRoot 'installer\Setup.cs'
$icon = Join-Path $repoRoot 'app.ico'

if (-not (Test-Path -LiteralPath $csc)) { throw "未找到 csc.exe: $csc" }
if (-not (Test-Path -LiteralPath $PayloadZip)) { throw "未找到载荷 zip: $PayloadZip" }
if (-not (Test-Path -LiteralPath $src)) { throw "未找到安装器源码: $src" }
if (-not (Test-Path -LiteralPath $icon)) { throw "未找到图标: $icon" }

$outDir = Split-Path -Parent $OutFile
if ($outDir -and -not (Test-Path -LiteralPath $outDir)) {
    New-Item -ItemType Directory -Path $outDir -Force | Out-Null
}

# 从 csc 所在框架目录解析依赖，避免受 PATH / 工作目录影响
& $csc /nologo /target:winexe /platform:anycpu /optimize+ /codepage:65001 `
    "/win32icon:$icon" `
    /r:System.dll /r:System.Drawing.dll /r:System.Windows.Forms.dll `
    /r:System.IO.Compression.dll /r:System.IO.Compression.FileSystem.dll `
    "/resource:$PayloadZip,payload.zip" `
    "/out:$OutFile" $src

if ($LASTEXITCODE -ne 0) { throw "csc 编译失败，退出码 $LASTEXITCODE" }
Write-Output "已生成安装程序: $OutFile ($( (Get-Item -LiteralPath $OutFile).Length ) bytes)"