#requires -Version 5.1
<#
  网络加速器 Windows 原生版 一键构建脚本
  用法：
    .\build.ps1
    .\build.ps1 -MinGW "D:\tools\mingw64\mingw64\bin"
    .\build.ps1 -OutDir "D:\ganative_build"
  产物：build\github-accelerator.exe（静态链接单文件，仅依赖系统 DLL）
  说明：若源码位于含中文的路径下，脚本会自动复制到纯英文临时目录编译（MinGW 对中文路径不友好），
        再把成品复制回 build\。
#>
param(
    [string]$MinGW = "D:\tools\mingw64\mingw64\bin",
    [string]$OutDir = ""
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
if (-not $OutDir) { $OutDir = Join-Path $root "build" }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$gpp = Join-Path $MinGW "g++.exe"
$windres = Join-Path $MinGW "windres.exe"
if (-not (Test-Path $gpp)) { throw "找不到 g++.exe：$gpp（用 -MinGW 指定 MinGW-w64 的 bin 目录）" }
if (-not (Test-Path $windres)) { throw "找不到 windres.exe：$windres" }

# 选择纯 ASCII 的编译工作目录
$needStage = ($root -match '[^\x00-\x7F]') -or ($env:TEMP -match '[^\x00-\x7F]')
if ($needStage) {
    $workRoot = Join-Path $env:TEMP "gha-native-build"
    $workSrc = Join-Path $workRoot "src"
    $workRes = Join-Path $workRoot "res"
    foreach ($d in @($workRoot, $workSrc, $workRes)) { New-Item -ItemType Directory -Force -Path $d | Out-Null }
    Copy-Item -Path (Join-Path $root "src\*") -Destination $workSrc -Force
    Copy-Item -Path (Join-Path $root "res\*") -Destination $workRes -Force
} else {
    $workRoot = $root
    $workSrc = Join-Path $root "src"
    $workRes = Join-Path $root "res"
}
$objDir = Join-Path $workRoot "obj"
New-Item -ItemType Directory -Force -Path $objDir | Out-Null

# 注意：链接对象顺序有依赖（common 在前，main 与资源在最后），不要随意调整
$sources = @("common", "config", "net", "resolver", "proxy", "sysproxy", "selftest", "app", "ui", "main")
$cxxFlags = @("-std=c++17", "-O2", "-DUNICODE", "-D_UNICODE", "-DWIN32_LEAN_AND_MEAN", "-DNOMINMAX", "-I", $workSrc)

$objs = @()
foreach ($name in $sources) {
    $src = Join-Path $workSrc "$name.cpp"
    $obj = Join-Path $objDir "$name.o"
    Write-Host "[compile] $name.cpp"
    & $gpp @cxxFlags -c $src -o $obj
    if ($LASTEXITCODE -ne 0) { throw "编译失败：$name.cpp" }
    $objs += $obj
}

Write-Host "[resource] app.rc"
$resObj = Join-Path $objDir "app_res.o"
Push-Location $workRes
try {
    & $windres "app.rc" -O coff -o $resObj
    if ($LASTEXITCODE -ne 0) { throw "资源编译失败：app.rc" }
} finally { Pop-Location }
$objs += $resObj

$exeWork = Join-Path $workRoot "github-accelerator.exe"
$linkFlags = @(
    "-mwindows", "-municode", "-static", "-static-libgcc", "-static-libstdc++",
    "-s", "-Os", "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
    "-o", $exeWork
)
$libs = @(
    "-lws2_32", "-lwinhttp", "-lwininet", "-lsecur32", "-lcrypt32", "-lshlwapi",
    "-lole32", "-luuid", "-ld2d1", "-ldwrite", "-lgdi32", "-lshell32", "-luser32",
    "-ladvapi32", "-lcomctl32", "-ldwmapi"
)
Write-Host "[link] $exeWork"
& $gpp @linkFlags @($objs + $libs)
if ($LASTEXITCODE -ne 0) { throw "链接失败" }

$exe = Join-Path $OutDir "github-accelerator.exe"
if ((Resolve-Path -LiteralPath $exeWork).Path -ne (Join-Path (Resolve-Path -LiteralPath $OutDir).Path "github-accelerator.exe")) {
    Copy-Item -LiteralPath $exeWork -Destination $exe -Force
}
$item = Get-Item -LiteralPath $exe
$sha = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash
Write-Host ("[done] {0}  {1:N0} bytes  SHA256={2}" -f $item.FullName, $item.Length, $sha)