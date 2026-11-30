# Configures and builds the native C++ targets with MSVC + Ninja.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-native.ps1 [-Config Release|Debug] [-Plugin] [-Clean]
# -Plugin additionally builds obs-easybroadcast.dll; it requires a verified SDK in .deps/obs-sdk
# (scripts/setup-obs-sdk.ps1 then scripts/verify-obs-sdk.ps1).
param(
    [ValidateSet('Release', 'Debug')][string]$Config = 'Release',
    [switch]$Plugin,
    [switch]$Clean
)
. "$PSScriptRoot\common-msvc.ps1"

Assert-BuildPrerequisites | Out-Null
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$PSScriptRoot\fetch-jsoncons.ps1"
if ($LASTEXITCODE -ne 0) { throw 'fetch-jsoncons failed' }

$src = Join-Path $script:RepoRoot 'native'
$bld = Join-Path $script:RepoRoot 'build\native'
if ($Clean -and (Test-Path $bld)) { Remove-Item $bld -Recurse -Force }

$extra = ''
if ($Plugin) {
    $sdk = Join-Path $script:RepoRoot '.deps\obs-sdk'
    if (-not (Test-Path (Join-Path $sdk 'include'))) {
        throw "OBS SDK not found at '$sdk'. Run scripts/setup-obs-sdk.ps1 and scripts/verify-obs-sdk.ps1 first."
    }
    $extra = "-DEB_ENABLE_OBS_PLUGIN=ON `"-DCMAKE_PREFIX_PATH=$sdk`""
}

$configure = "cmake -S `"$src`" -B `"$bld`" -G Ninja -DCMAKE_BUILD_TYPE=$Config $extra"
$rc = Invoke-VsCommand -CommandLine $configure -TimeoutSeconds 600
if ($rc -ne 0) { throw "CMake configure failed (exit $rc)" }

$rc = Invoke-VsCommand -CommandLine "cmake --build `"$bld`" --parallel" -TimeoutSeconds 900
if ($rc -ne 0) { throw "CMake build failed (exit $rc)" }
Write-Host "[build-native] OK ($Config)  ->  $bld"
