# Read-only verification of the OBS Studio 32.1.2 SDK + real compiled/linked DLL probe.
# Never downloads or modifies .deps/obs-sdk.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/verify-obs-sdk.ps1
. "$PSScriptRoot\common-msvc.ps1"

Assert-BuildPrerequisites -MinSdk '10.0.20348.0' | Out-Null

$sdkDir = Join-Path $script:RepoRoot '.deps\obs-sdk'
if (-not (Test-Path $sdkDir)) {
    throw "OBS SDK directory not found at '$sdkDir'. Run scripts/setup-obs-sdk.ps1 first."
}

$requiredFiles = @(
    'include\obs.h',
    'include\obs-module.h',
    'include\obsconfig.h',
    'include\obs-frontend-api.h',
    'include\simde\simde-common.h',
    'lib\obs.lib',
    'lib\obs-frontend-api.lib',
    'cmake\libobsConfig.cmake',
    'cmake\obs-frontend-apiConfig.cmake',
    'cmake\w32-pthreadsConfig.cmake'
)

$missing = @()
foreach ($rel in $requiredFiles) {
    $full = Join-Path $sdkDir $rel
    if (-not (Test-Path $full)) { $missing += $rel }
}
if ($missing.Count -gt 0) {
    throw "OBS SDK at '$sdkDir' is incomplete. Missing:`n  - " + ($missing -join "`n  - ")
}
Write-Host "[verify-obs-sdk] Required headers, import libs, and CMake configs present."

$probeSrc = Join-Path $script:RepoRoot 'native\sdk-probe'
$probeBld = Join-Path $script:RepoRoot 'build\obs-sdk-probe'
if (Test-Path $probeBld) { Remove-Item $probeBld -Recurse -Force }

$rc = Invoke-VsCommand -CommandLine "cmake -S `"$probeSrc`" -B `"$probeBld`" -G Ninja -DCMAKE_BUILD_TYPE=Release `"-DCMAKE_PREFIX_PATH=$sdkDir`"" -TimeoutSeconds 120
if ($rc -ne 0) { throw "SDK probe CMake configure failed (exit $rc)" }

$rc = Invoke-VsCommand -CommandLine "cmake --build `"$probeBld`" --parallel" -TimeoutSeconds 120
if ($rc -ne 0) { throw "SDK probe CMake build failed (exit $rc)" }

$dll = Join-Path $probeBld 'obs-sdk-probe.dll'
if (-not (Test-Path $dll)) { throw "Probe DLL not produced at '$dll'" }

$dumpOut = Join-Path $probeBld 'dumpbin.txt'
$rc = Invoke-VsCommand -CommandLine "dumpbin /headers /exports /dependents `"$dll`" > `"$dumpOut`"" -TimeoutSeconds 60
if ($rc -ne 0) { throw "dumpbin failed on '$dll' (exit $rc)" }

$text = Get-Content $dumpOut -Raw
foreach ($pattern in @('8664 machine \(x64\)', 'obs_module_load', 'obs_module_ver', 'obs\.dll', 'obs-frontend-api\.dll')) {
    if ($text -notmatch $pattern) {
        throw "Probe DLL '$dll' failed dumpbin assertion for pattern '$pattern'. See $dumpOut"
    }
}

Write-Host "[verify-obs-sdk] PASS: compiled & linked '$dll' (x64, exports obs_module_load/obs_module_ver, imports obs.dll + obs-frontend-api.dll)."
