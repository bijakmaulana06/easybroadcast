# Bootstraps the OBS Studio 32.1.2 Windows x64 Development SDK into .deps/obs-sdk.
# Isolated from verification (see scripts/verify-obs-sdk.ps1).
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/setup-obs-sdk.ps1
param([switch]$ForceRebuild)
. "$PSScriptRoot\common-msvc.ps1"

$obsVersion = '32.1.2'
$depsVersion = '2025-08-23'

$artifacts = @(
    @{
        Name   = 'OBS-Studio-32.1.2-Sources.tar.gz'
        Url    = 'https://github.com/obsproject/obs-studio/releases/download/32.1.2/OBS-Studio-32.1.2-Sources.tar.gz'
        Sha256 = 'c6532380c68a75327fe8b551461adeca8f184dcbe4015096251a6de76362a554'
    },
    @{
        Name   = 'windows-deps-2025-08-23-x64.zip'
        Url    = 'https://github.com/obsproject/obs-deps/releases/download/2025-08-23/windows-deps-2025-08-23-x64.zip'
        Sha256 = '8de229cff6f1981508c0eb646b35e644633a5855787b9f5d3b90ae2aeb87ffc1'
    },
    @{
        Name   = 'windows-deps-2025-08-23-x86.zip'
        Url    = 'https://github.com/obsproject/obs-deps/releases/download/2025-08-23/windows-deps-2025-08-23-x86.zip'
        Sha256 = 'fb3c68b75911f292b3206e346053638db1c73605957207445a0a92b33ab5e00a'
    },
    @{
        Name   = 'windows-deps-qt6-2025-08-23-x64.zip'
        Url    = 'https://github.com/obsproject/obs-deps/releases/download/2025-08-23/windows-deps-qt6-2025-08-23-x64.zip'
        Sha256 = 'c62e82483bc7c0bf199e8ac3220c66a85a6e8a0cd69a05b6d44f873b830e415f'
    }
)

Assert-BuildPrerequisites -MinSdk '10.0.20348.0' -MinFreeGB 4 | Out-Null
$vsGenerator = Get-VsGeneratorName

$sdkDir = Join-Path $script:RepoRoot '.deps\obs-sdk'
$workDir = Join-Path $script:RepoRoot '.deps\obs-sdk-work'
$dlDir = Join-Path $workDir 'downloads'
$srcDir = Join-Path $workDir "obs-studio-$obsVersion"
$buildDir = Join-Path $srcDir 'build_x64'
$marker = Join-Path $sdkDir '.obs-sdk-32.1.2-installed'

if (-not $ForceRebuild -and (Test-Path $marker) -and (Test-Path (Join-Path $sdkDir 'lib\obs.lib'))) {
    Write-Host "[setup-obs-sdk] OBS $obsVersion SDK already installed at '$sdkDir'. Use -ForceRebuild to rebuild."
    exit 0
}

foreach ($a in $artifacts) {
    Get-VerifiedDownload -Url $a.Url -Destination (Join-Path $dlDir $a.Name) -Sha256 $a.Sha256 -TimeoutSeconds 300 -MaxRetries 2
}

if ($ForceRebuild -and (Test-Path $srcDir)) {
    Remove-Item $srcDir -Recurse -Force
}

if (-not (Test-Path (Join-Path $srcDir '.extracted-ok'))) {
    if (Test-Path $srcDir) { Remove-Item $srcDir -Recurse -Force }
    Write-Host "[setup-obs-sdk] Extracting OBS-Studio-$obsVersion-Sources.tar.gz..."
    New-Item -ItemType Directory -Force $srcDir | Out-Null
    & tar.exe --exclude="*/build-aux/run-*" -xzf (Join-Path $dlDir 'OBS-Studio-32.1.2-Sources.tar.gz') -C $srcDir --strip-components=1
    if ($LASTEXITCODE -ne 0) { throw "tar extraction of OBS sources failed (exit $LASTEXITCODE)" }
    New-Item -ItemType File -Force (Join-Path $srcDir '.extracted-ok') | Out-Null
}

# Stage prebuilt obs-deps & qt6 into <obs-src>/.deps so OBS CMake buildspec_common finds them offline.
$obsDepsDir = Join-Path $srcDir '.deps'
New-Item -ItemType Directory -Force $obsDepsDir | Out-Null

$stages = @(
    @{
        Zip     = 'windows-deps-2025-08-23-x64.zip'
        Dest    = "obs-deps-$depsVersion-x64"
        ShaFile = '.dependency_prebuilt_x64.sha256'
        Sha256  = '8de229cff6f1981508c0eb646b35e644633a5855787b9f5d3b90ae2aeb87ffc1'
    },
    @{
        Zip     = 'windows-deps-2025-08-23-x86.zip'
        Dest    = "obs-deps-$depsVersion-x86"
        ShaFile = '.dependency_prebuilt_x86.sha256'
        Sha256  = 'fb3c68b75911f292b3206e346053638db1c73605957207445a0a92b33ab5e00a'
    },
    @{
        Zip     = 'windows-deps-qt6-2025-08-23-x64.zip'
        Dest    = "obs-deps-qt6-$depsVersion-x64"
        ShaFile = '.dependency_qt6_x64.sha256'
        Sha256  = 'c62e82483bc7c0bf199e8ac3220c66a85a6e8a0cd69a05b6d44f873b830e415f'
    }
)

foreach ($st in $stages) {
    $destPath = Join-Path $obsDepsDir $st.Dest
    $shaPath = Join-Path $obsDepsDir $st.ShaFile
    $needsExtract = -not (Test-Path $destPath) -or -not (Test-Path $shaPath) -or ((Get-Content $shaPath -Raw).Trim() -ne $st.Sha256)
    if ($needsExtract) {
        if (Test-Path $destPath) { Remove-Item $destPath -Recurse -Force }
        New-Item -ItemType Directory -Force $destPath | Out-Null
        Write-Host "[setup-obs-sdk] Extracting $($st.Zip)..."
        Expand-Archive -Path (Join-Path $dlDir $st.Zip) -DestinationPath $destPath -Force
        [System.IO.File]::WriteAllText($shaPath, $st.Sha256, [System.Text.UTF8Encoding]::new($false))
    } else {
        Write-Host "[setup-obs-sdk] Staged OK: $($st.Dest)"
    }
    $stagedZip = Join-Path $obsDepsDir $st.Zip
    if (-not (Test-Path $stagedZip)) {
        Copy-Item (Join-Path $dlDir $st.Zip) $stagedZip -Force
    }
}

$prefixPaths = @(
    (Join-Path $obsDepsDir "obs-deps-$depsVersion-x64"),
    (Join-Path $obsDepsDir "obs-deps-qt6-$depsVersion-x64")
) -join ';'

$compatFile = (Join-Path $PSScriptRoot 'obs-sdk-compat.cmake') -replace '\\', '/'
Write-Host "[setup-obs-sdk] Configuring OBS Studio $obsVersion (generator: $vsGenerator)..."
$cfgCmd = "cmake -Wno-dev -S `"$srcDir`" -B `"$buildDir`" -G `"$vsGenerator`" -A x64 " +
          "-DOBS_CMAKE_VERSION:STRING=3.0.0 -DOBS_VERSION_OVERRIDE:STRING=$obsVersion " +
          "-DENABLE_PLUGINS:BOOL=OFF -DENABLE_FRONTEND:BOOL=OFF -DENABLE_UI:BOOL=OFF " +
          "-DENABLE_SCRIPTING:BOOL=OFF -DENABLE_BROWSER:BOOL=OFF " +
          "`"-DCMAKE_PROJECT_obs-studio_INCLUDE=$compatFile`" " +
          "`"-DCMAKE_PREFIX_PATH=$prefixPaths`""
$rc = Invoke-VsCommand -CommandLine $cfgCmd -WorkingDirectory $srcDir -TimeoutSeconds 900
if ($rc -ne 0) { throw "OBS CMake configure failed (exit $rc)" }

Write-Host "[setup-obs-sdk] Building obs-frontend-api (and libobs) Release x64..."
$bldCmd = "cmake --build `"$buildDir`" --target obs-frontend-api --config Release --parallel"
$rc = Invoke-VsCommand -CommandLine $bldCmd -WorkingDirectory $srcDir -TimeoutSeconds 900
if ($rc -ne 0) { throw "OBS CMake build failed (exit $rc)" }

if (Test-Path $sdkDir) { Remove-Item $sdkDir -Recurse -Force }
Write-Host "[setup-obs-sdk] Installing Development component to '$sdkDir'..."
$instCmd = "cmake --install `"$buildDir`" --component Development --config Release --prefix `"$sdkDir`""
$rc = Invoke-VsCommand -CommandLine $instCmd -WorkingDirectory $srcDir -TimeoutSeconds 300
if ($rc -ne 0) { throw "OBS CMake install failed (exit $rc)" }

# Ensure libobsConfig.cmake's find_dependency(SIMDe) is self-contained inside .deps/obs-sdk.
$simdeSrc = Join-Path $obsDepsDir "obs-deps-$depsVersion-x64\include\simde"
$simdeDst = Join-Path $sdkDir 'include\simde'
if (Test-Path $simdeSrc) {
    Copy-Item $simdeSrc $simdeDst -Recurse -Force
}

[System.IO.File]::WriteAllText($marker, "obsVersion=$obsVersion`n", [System.Text.UTF8Encoding]::new($false))
Write-Host "[setup-obs-sdk] Installed OBS $obsVersion SDK to '$sdkDir'. Run scripts/verify-obs-sdk.ps1 next."
