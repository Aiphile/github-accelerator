#requires -Version 5.1
<#
  组装安装程序内部载荷 zip（不随 Release 发布）：
    1) 编译独立卸载程序（build-uninstaller.ps1）
    2) 把 build\github-accelerator.exe 复制为「网络加速器.exe」，与卸载程序、文档、LICENSE 一起压成 zip
    3) build-installer.ps1 会把该 zip 作为嵌入资源打入安装程序，安装时解压到用户目录
  用法：pwsh -File build-payload.ps1 [-Exe <exe 路径>] [-OutZip <zip 路径>]
#>
param(
    [string]$Exe = '',
    [string]$OutZip = ''
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem

$root = $PSScriptRoot
if (-not $Exe) { $Exe = Join-Path $root 'build\github-accelerator.exe' }
if (-not $OutZip) { $OutZip = Join-Path $root 'build\payload-v2.1.0.zip' }
if (-not (Test-Path -LiteralPath $Exe)) { throw "缺少原生可执行文件: $Exe（先运行 build.ps1）" }

$uninstaller = Join-Path $root 'build\tools\卸载程序.exe'
& (Join-Path $root 'build-uninstaller.ps1') -OutFile $uninstaller | Out-Host
if (-not (Test-Path -LiteralPath $uninstaller)) { throw "卸载程序编译产物缺失: $uninstaller" }

$outDir = Split-Path -Parent $OutZip
if ($outDir -and -not (Test-Path -LiteralPath $outDir)) { New-Item -ItemType Directory -Path $outDir -Force | Out-Null }
$stage = Join-Path ([IO.Path]::GetTempPath()) ('gha-payload-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $stage -Force | Out-Null
try {
    Copy-Item -LiteralPath $Exe -Destination (Join-Path $stage '网络加速器.exe') -Force
    Copy-Item -LiteralPath $uninstaller -Destination (Join-Path $stage '卸载程序.exe') -Force
    foreach ($f in @('README.md', '使用说明.txt', 'LICENSE')) {
        $src = Join-Path $root $f
        if (Test-Path -LiteralPath $src) { Copy-Item -LiteralPath $src -Destination (Join-Path $stage $f) -Force }
    }
    if (Test-Path -LiteralPath $OutZip) { Remove-Item -LiteralPath $OutZip -Force }
    [IO.Compression.ZipFile]::CreateFromDirectory($stage, $OutZip, [IO.Compression.CompressionLevel]::Optimal, $false)
} finally {
    if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
}

$zip = Get-Item -LiteralPath $OutZip
Write-Output ("已生成安装载荷（仅内部构建使用，不发布）: {0} ({1:N1} KB)" -f $zip.FullName, ($zip.Length / 1KB))
