# 构建插件。首次运行会从 GitHub 拉取 OBS 30.0.0 的头文件到 deps/。
param(
    [ValidateSet('Release', 'Debug')][string]$Configuration = 'Release',
    [switch]$Test
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$obs = Join-Path $root 'deps\obs-studio'
$obsCommit = '34ef67e212f24a085a63705a0ab81e3401c8eca4' # 标签 30.0.0

function Invoke-Checked([string]$Program, [string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Program 失败，退出码 $LASTEXITCODE" }
}

if (-not (Test-Path "$obs\libobs\obs-module.h")) {
    Invoke-Checked git @('-c', 'advice.detachedHead=false', 'clone', '--quiet', '--depth', '1', '--branch', '30.0.0',
        '--filter=blob:none', '--sparse', 'https://github.com/obsproject/obs-studio.git', $obs)
    Invoke-Checked git @('-C', $obs, 'sparse-checkout', 'set', 'libobs')
}
$actual = (& git -C $obs rev-parse HEAD).Trim()
if ($actual -ne $obsCommit) { throw "OBS 源码版本不符：$actual" }

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw '没有找到带 C++ 工具的 Visual Studio 或生成工具' }
$cmakeRoot = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake"
$cmake = "$cmakeRoot\CMake\bin\cmake.exe"
# 载入 x64 编译环境。
& cmd.exe /d /s /c "`"$vs\Common7\Tools\VsDevCmd.bat`" -no_logo -arch=x64 -host_arch=x64 && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { Set-Item "env:$($Matches[1])" $Matches[2] }
}

$build = Join-Path $root "build\$Configuration"
Invoke-Checked $cmake @('-S', $root, '-B', $build, '-G', 'Ninja', "-DCMAKE_BUILD_TYPE=$Configuration",
    "-DCMAKE_MAKE_PROGRAM=$cmakeRoot\Ninja\ninja.exe")
Invoke-Checked $cmake @('--build', $build)
if ($Test) { Invoke-Checked "$cmakeRoot\CMake\bin\ctest.exe" @('--test-dir', $build, '--output-on-failure') }
Write-Host "插件：$build\fluxmeshcast-obs.dll"
