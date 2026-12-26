# 生成便携版 zip：以旧版便携包为底（保留 启动器.vbs / 便携版说明.txt / NODEJS-LICENSE.txt / runtime\node），
# 用当前工作树覆盖 src、_build、文档与图标，剔除 _test 与运行期目录。
# 用法：powershell -ExecutionPolicy Bypass -File _build\pack-portable.ps1 -BaseZip ..\release-v1.4.1\github-accelerator-portable-v1.4.1.zip -OutZip ..\release-v1.4.2\github-accelerator-portable-v1.4.2.zip
param(
  [Parameter(Mandatory = $true)][string]$BaseZip,
  [Parameter(Mandatory = $true)][string]$OutZip
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem

$root = Split-Path -Parent $PSScriptRoot
$stage = Join-Path $env:TEMP ('accel-pack-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $stage -Force | Out-Null

[IO.Compression.ZipFile]::ExtractToDirectory((Resolve-Path -LiteralPath $BaseZip).Path, $stage)

# src 整目录替换，避免旧文件残留
$dst = Join-Path $stage 'src'
if (Test-Path -LiteralPath $dst) { Remove-Item -LiteralPath $dst -Recurse -Force }
Copy-Item -LiteralPath (Join-Path $root 'src') -Destination $dst -Recurse

# _build 用合并覆盖：安装器脚本（build-installer.ps1 / installer\Setup.cs）只存在于发布仓库，
# 整目录替换会把它们删掉，导致包里缺件。
Copy-Item -LiteralPath (Join-Path $root '_build') -Destination $stage -Recurse -Force
foreach ($f in @('README.md', '使用说明.txt', 'app.ico', 'SECURITY.md', 'LICENSE', '.gitignore', '便携版说明.txt')) {
  $src = Join-Path $root $f
  if (Test-Path -LiteralPath $src) { Copy-Item -LiteralPath $src -Destination (Join-Path $stage $f) -Force }
}

# 剔除不该进包的东西
foreach ($junk in @('_test', 'runtime\window-profile', 'runtime\state.json', 'runtime\app.log', 'runtime\pid.txt', 'runtime\autostart.lnk')) {
  $p = Join-Path $stage $junk
  if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Recurse -Force }
}

$outDir = Split-Path -Parent $OutZip
if ($outDir -and -not (Test-Path -LiteralPath $outDir)) { New-Item -ItemType Directory -Path $outDir -Force | Out-Null }
if (Test-Path -LiteralPath $OutZip) { Remove-Item -LiteralPath $OutZip -Force }

[IO.Compression.ZipFile]::CreateFromDirectory($stage, (Resolve-Path -LiteralPath $outDir).Path + '\' + (Split-Path -Leaf $OutZip),
  [IO.Compression.CompressionLevel]::Optimal, $false)

Remove-Item -LiteralPath $stage -Recurse -Force
$zip = Get-Item -LiteralPath $OutZip
Write-Output ("已生成便携包: {0} ({1} bytes)" -f $zip.FullName, $zip.Length)
