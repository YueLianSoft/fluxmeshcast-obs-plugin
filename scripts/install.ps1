# 把构建好的插件安装给本机 OBS，或用 -Uninstall 移除。请先退出 OBS。
# 便携模式的 OBS 只加载自己目录里的插件，用 -PortableObs 指定它的根目录（含 bin 的那一层）。
param(
    [string]$Plugin = (Join-Path (Split-Path $PSScriptRoot -Parent) 'build\Release\fluxmeshcast-obs.dll'),
    [string]$PortableObs,
    [switch]$Uninstall
)
$ErrorActionPreference = 'Stop'
if (Get-Process obs64 -ErrorAction SilentlyContinue) { throw '请先退出 OBS' }
$target = Join-Path $env:ProgramData 'obs-studio\plugins\fluxmeshcast-obs'
# OBS 33 起用第一个位置；更早的版本用第二个。两处都放，新版会自动跳过旧位置。
$files = @("$target\fluxmeshcast-obs.dll", "$target\bin\64bit\fluxmeshcast-obs.dll")
$emptyFolders = @("$target\bin\64bit", "$target\bin", $target)
if ($PortableObs) {
    if (-not (Test-Path "$PortableObs\bin\64bit\obs64.exe")) { throw "$PortableObs 不是 OBS 根目录" }
    $target = Join-Path $PortableObs 'plugins\fluxmeshcast-obs'
    $files = @("$target\fluxmeshcast-obs.dll", "$PortableObs\obs-plugins\64bit\fluxmeshcast-obs.dll")
    $emptyFolders = @($target)
}
if ($Uninstall) {
    foreach ($file in $files) { if (Test-Path $file) { Remove-Item $file } }
    foreach ($folder in $emptyFolders) {
        if ((Test-Path $folder) -and -not (Get-ChildItem $folder -Force)) { Remove-Item $folder }
    }
    Write-Host '已移除插件'
    return
}
if (-not (Test-Path $Plugin)) { throw "找不到 $Plugin，请先运行 scripts\build.ps1" }
foreach ($file in $files) {
    New-Item -ItemType Directory -Force (Split-Path $file) | Out-Null
    Copy-Item $Plugin $file -Force
}
Write-Host "已安装到 $target，启动 OBS 后生效"
