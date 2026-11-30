# Runs the native CTest suite (build first with scripts/build-native.ps1).
param([string]$Filter = '')
. "$PSScriptRoot\common-msvc.ps1"

$bld = Join-Path $script:RepoRoot 'build\native'
if (-not (Test-Path $bld)) { throw "Build directory not found: $bld. Run scripts/build-native.ps1 first." }
$f = ''
if ($Filter) { $f = "-R `"$Filter`"" }
$rc = Invoke-VsCommand -CommandLine "ctest --test-dir `"$bld`" --output-on-failure --timeout 120 $f" -TimeoutSeconds 900
if ($rc -ne 0) { throw "CTest failed (exit $rc)" }
Write-Host '[test-native] OK'
