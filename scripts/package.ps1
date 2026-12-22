param([string]$Compiler = 'ISCC.exe')
$ErrorActionPreference = 'Stop'
Set-Location (Split-Path $PSScriptRoot)
$dll = 'build\Release\fluxmeshcast-obs.dll'
$version = (Get-Item $dll).VersionInfo.ProductVersion
if ($version -notmatch '^\d+\.\d+\.\d+$' -or
    !(Select-String -Path CMakeLists.txt -SimpleMatch -Pattern "VERSION $version LANGUAGES" -Quiet)) {
    throw 'CMake and DLL versions must match'
}
if ($env:GITHUB_REF_TYPE -eq 'tag' -and $env:GITHUB_REF_NAME -cne "v$version") {
    throw 'Tag does not match DLL version'
}
& $Compiler /Qp scripts\setup.iss
if ($LASTEXITCODE) { throw 'Installer build failed' }
$dist = 'build\dist'
$portable = 'build\portable'
New-Item -ItemType Directory -Force "$portable\plugins\fluxmeshcast-obs", "$portable\obs-plugins\64bit" | Out-Null
Copy-Item $dll "$portable\plugins\fluxmeshcast-obs"
Copy-Item $dll "$portable\obs-plugins\64bit"
Copy-Item LICENSE,README.md $portable
Compress-Archive "$portable\*" "$dist\fluxmeshcast-obs-x64.zip" -Force
git archive --format=zip -o "$dist/source.zip" HEAD
if ($LASTEXITCODE) { throw 'Source export failed' }
$files = 'fluxmeshcast-obs-setup-x64.exe','fluxmeshcast-obs-x64.zip','source.zip'
$files | ForEach-Object {
    "$((Get-FileHash "$dist\$_").Hash.ToLowerInvariant())  $_"
} | Set-Content "$dist\SHA256SUMS.txt" -Encoding ascii
@{
    version = "v$version"
    installerSha256 = (Get-FileHash "$dist\$($files[0])").Hash.ToLowerInvariant()
    dllSha256 = (Get-FileHash $dll).Hash.ToLowerInvariant()
    commit = (git rev-parse HEAD)
    notes = (Get-Content RELEASE.md -Raw -Encoding utf8).Trim()
} | ConvertTo-Json | Set-Content build\latest.json -Encoding utf8NoBOM
