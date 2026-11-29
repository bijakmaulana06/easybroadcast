# Fetches and verifies the pinned jsoncons release (header-only, BSL-1.0) into .deps/third_party.
# Run: powershell -NoProfile -ExecutionPolicy Bypass -File scripts/fetch-jsoncons.ps1
. "$PSScriptRoot\common-msvc.ps1"

$version = 'v1.10.0'
# SHA-256 of https://github.com/danielaparker/jsoncons/archive/refs/tags/v1.10.0.tar.gz
# (tag commit 9e57e421285422d7aeeb5aa7dc839f6a19121ee6), recorded when first fetched.
$sha256 = 'c829350a2eece662beb378143e2ab1c1cbb07d703687bf168626665a8a7d8bc1'
$url = "https://github.com/danielaparker/jsoncons/archive/refs/tags/$version.tar.gz"
$dir = Join-Path $script:RepoRoot '.deps\third_party'
$archive = Join-Path $dir "jsoncons-$version.tar.gz"
$dest = Join-Path $dir "jsoncons-$($version.TrimStart('v'))"

if (Test-Path (Join-Path $dest 'include\jsoncons\json.hpp')) {
    Write-Host "[jsoncons] already present: $dest"
    exit 0
}

Get-VerifiedDownload -Url $url -Destination $archive -Sha256 $sha256
New-Item -ItemType Directory -Force $dest | Out-Null
& tar.exe -xzf $archive -C $dest --strip-components=1
if ($LASTEXITCODE -ne 0) { throw "tar extraction failed (exit $LASTEXITCODE)" }
if (-not (Test-Path (Join-Path $dest 'include\jsoncons_ext\jsonschema\jsonschema.hpp'))) {
    throw "jsoncons jsonschema header missing after extraction: $dest"
}
Write-Host "[jsoncons] ready: $dest"
