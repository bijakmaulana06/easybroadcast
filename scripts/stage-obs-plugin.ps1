# Stages obs-easybroadcast.dll, locale files, and contract schemas into the system-wide
# OBS Studio plugins directory (C:\ProgramData\obs-studio\plugins\obs-easybroadcast).
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/stage-obs-plugin.ps1 [-Uninstall]
param([switch]$Uninstall)
$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$targetRoot = Join-Path $env:ProgramData 'obs-studio\plugins\obs-easybroadcast'

if ($Uninstall) {
    if (Test-Path $targetRoot) {
        Remove-Item $targetRoot -Recurse -Force
        Write-Host "[stage-obs-plugin] Removed '$targetRoot'."
    } else {
        Write-Host "[stage-obs-plugin] Nothing to remove at '$targetRoot'."
    }
    exit 0
}

$dllSrc = Join-Path $repoRoot 'build\native\bin\obs-easybroadcast.dll'
$localeSrc = Join-Path $repoRoot 'native\obs-plugin\data\locale\en-US.ini'
$schemasSrc = Join-Path $repoRoot 'packages\contracts\schemas'

if (-not (Test-Path $dllSrc)) {
    throw "Plugin DLL not found at '$dllSrc'. Run scripts/build-native.ps1 -Plugin first."
}
if (-not (Test-Path $localeSrc)) {
    throw "Locale file not found at '$localeSrc'."
}
if (-not (Test-Path $schemasSrc)) {
    throw "Schemas directory not found at '$schemasSrc'."
}

$binDir = Join-Path $targetRoot 'bin\64bit'
$localeDir = Join-Path $targetRoot 'data\locale'
$schemasDir = Join-Path $targetRoot 'data\schemas'

New-Item -ItemType Directory -Force $binDir, $localeDir, $schemasDir | Out-Null

Copy-Item $dllSrc (Join-Path $binDir 'obs-easybroadcast.dll') -Force
Copy-Item $localeSrc (Join-Path $localeDir 'en-US.ini') -Force
Copy-Item (Join-Path $schemasSrc '*.schema.json') $schemasDir -Force

$stagedDll = Join-Path $binDir 'obs-easybroadcast.dll'
$stagedLocale = Join-Path $localeDir 'en-US.ini'
$schemaCount = (Get-ChildItem $schemasDir -Filter '*.schema.json').Count

if (-not (Test-Path $stagedDll) -or -not (Test-Path $stagedLocale) -or $schemaCount -lt 1) {
    throw "Staging verification failed under '$targetRoot'."
}

Write-Host "[stage-obs-plugin] Staged '$stagedDll'"
Write-Host "[stage-obs-plugin] Staged '$stagedLocale'"
Write-Host "[stage-obs-plugin] Staged $schemaCount schema files to '$schemasDir'"
