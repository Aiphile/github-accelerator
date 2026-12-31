#requires -Version 5.1
<#
  一键构建原生版发布物（仅安装版）：
    1) build.ps1 编译 build\github-accelerator.exe
    2) build-payload.ps1 生成安装程序内部载荷 build\payload-v2.2.0.zip（不发布）
    3) build-installer.ps1 生成 dist\github-accelerator-native-setup-v2.2.0.exe
    4) 写出 dist\SHA256SUMS.txt（只列安装程序）
  用法：pwsh -File build-release.ps1 [-MinGW "D:\tools\mingw64\mingw64\bin"]
#>
param(
    [string]$MinGW = 'D:\tools\mingw64\mingw64\bin'
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
& (Join-Path $root 'build.ps1') -MinGW $MinGW | Out-Host
if ($LASTEXITCODE -ne 0) { throw "build.ps1 失败" }

$payload = Join-Path $root 'build\payload-v2.2.0.zip'
$setup = Join-Path $root 'dist\github-accelerator-native-setup-v2.2.0.exe'
& (Join-Path $root 'build-payload.ps1') -Exe (Join-Path $root 'build\github-accelerator.exe') -OutZip $payload | Out-Host
& (Join-Path $root 'build-installer.ps1') -PayloadZip $payload -OutFile $setup | Out-Host

$h = (Get-FileHash -LiteralPath $setup -Algorithm SHA256).Hash.ToLowerInvariant()
$sumFile = Join-Path $root 'dist\SHA256SUMS.txt'
[IO.File]::WriteAllLines($sumFile, [string[]](@(("{0}  {1}" -f $h, (Split-Path -Leaf $setup)))), (New-Object System.Text.UTF8Encoding($false)))
Write-Output "已生成 dist\SHA256SUMS.txt"
