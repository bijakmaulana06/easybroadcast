# Shared helpers for MSVC-based scripts. Dot-source this file.
# Rationale: cmake/ninja/cl are inside Visual Studio BuildTools and not on the global PATH,
# and vswhere only reports BuildTools when called with -products *.

$ErrorActionPreference = 'Stop'

$script:RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path

function Get-VsInstallPath {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path $vswhere)) {
        throw "vswhere.exe not found at '$vswhere'. Install Visual Studio 2022/2026 or Build Tools with the 'Desktop development with C++' workload."
    }
    $path = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $path) {
        throw "No Visual Studio / Build Tools installation with the MSVC x64/x86 toolset was found. Install the 'MSVC v14x x64/x86 build tools' component."
    }
    return ($path | Select-Object -First 1)
}

function Get-VsGeneratorName {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $major = (& $vswhere -latest -products * -property catalog_productLineVersion | Select-Object -First 1)
    switch ($major) {
        { $_ -in '18', '2026' } { return 'Visual Studio 18 2026' }
        { $_ -in '17', '2022' } { return 'Visual Studio 17 2022' }
        default { throw "Unsupported Visual Studio product line '$major'. Supported: 2022 (17), 2026 (18)." }
    }
}

function Get-WindowsSdkVersion {
    $inc = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\Include'
    if (-not (Test-Path $inc)) { throw "Windows 10/11 SDK not found at '$inc'." }
    $v = Get-ChildItem $inc -Directory | Where-Object { $_.Name -match '^10\.0\.\d+\.\d+$' } |
        ForEach-Object { [version]$_.Name } | Sort-Object -Descending | Select-Object -First 1
    if (-not $v) { throw 'No versioned Windows SDK folder found.' }
    return $v
}

function Assert-BuildPrerequisites {
    param([string]$MinSdk = '10.0.20348.0', [int]$MinFreeGB = 0, [string]$FreeSpacePath = $script:RepoRoot)
    $vs = Get-VsInstallPath
    $sdk = Get-WindowsSdkVersion
    if ($sdk -lt [version]$MinSdk) {
        throw "Windows SDK $sdk is older than required $MinSdk. Install a newer Windows SDK."
    }
    if ($MinFreeGB -gt 0) {
        $drive = (Get-Item $FreeSpacePath).PSDrive
        $freeGB = [math]::Round($drive.Free / 1GB, 1)
        if ($freeGB -lt $MinFreeGB) {
            throw "Only $freeGB GB free on drive $($drive.Name):, need at least $MinFreeGB GB."
        }
    }
    Write-Host "[prereq] VS: $vs | Windows SDK: $sdk"
    return $vs
}

function Invoke-VsCommand {
    <#
      Runs a command line inside a VsDevCmd (x64) environment.
      -TimeoutSeconds bounds the run; on timeout the whole process tree is killed.
      Returns the exit code (does not throw on non-zero; callers decide).
    #>
    param(
        [Parameter(Mandatory)][string]$CommandLine,
        [string]$WorkingDirectory = $script:RepoRoot,
        [int]$TimeoutSeconds = 900,
        [string]$Arch = 'x64'
    )
    $vs = Get-VsInstallPath
    $devcmd = Join-Path $vs 'Common7\Tools\VsDevCmd.bat'
    $tmp = Join-Path ([IO.Path]::GetTempPath()) ("eb-vs-" + [guid]::NewGuid().ToString('N') + '.cmd')
    $body = "@echo off`r`ncall `"$devcmd`" -arch=$Arch -host_arch=x64 >nul`r`nif errorlevel 1 exit /b 9001`r`n$CommandLine`r`nexit /b %ERRORLEVEL%`r`n"
    Set-Content -Path $tmp -Value $body -Encoding ASCII
    try {
        $p = Start-Process -FilePath 'cmd.exe' -ArgumentList '/c', "`"$tmp`"" -WorkingDirectory $WorkingDirectory -NoNewWindow -PassThru
        $null = $p.Handle
        if (-not $p.WaitForExit($TimeoutSeconds * 1000)) {
            & taskkill.exe /PID $p.Id /T /F | Out-Null
            Write-Error "TIMEOUT: command exceeded $TimeoutSeconds s and was killed: $CommandLine" -ErrorAction Continue
            return 9002
        }
        return $p.ExitCode
    }
    finally {
        Remove-Item $tmp -Force -ErrorAction SilentlyContinue
    }
}

function Get-FileSha256 {
    param([string]$Path)
    return (Get-FileHash -Path $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Get-VerifiedDownload {
    <# Bounded download with retries and exact SHA-256 verification. Deletes mismatching files. #>
    param(
        [Parameter(Mandatory)][string]$Url,
        [Parameter(Mandatory)][string]$Destination,
        [Parameter(Mandatory)][string]$Sha256,
        [int]$TimeoutSeconds = 300,
        [int]$MaxRetries = 2
    )
    if (Test-Path $Destination) {
        if ((Get-FileSha256 $Destination) -eq $Sha256) {
            Write-Host "[download] cached OK: $(Split-Path $Destination -Leaf)"
            return
        }
        Write-Warning "[download] cached file hash mismatch, re-downloading: $Destination"
        Remove-Item $Destination -Force
    }
    New-Item -ItemType Directory -Force (Split-Path $Destination -Parent) | Out-Null
    $ProgressPreference = 'SilentlyContinue'
    for ($attempt = 1; $attempt -le ($MaxRetries + 1); $attempt++) {
        try {
            Write-Host "[download] attempt $attempt/$($MaxRetries + 1): $Url"
            Invoke-WebRequest -Uri $Url -OutFile $Destination -TimeoutSec $TimeoutSeconds
            $actual = Get-FileSha256 $Destination
            if ($actual -ne $Sha256) {
                Remove-Item $Destination -Force
                throw "SHA-256 mismatch for $Url`n  expected: $Sha256`n  actual:   $actual"
            }
            Write-Host "[download] verified: $(Split-Path $Destination -Leaf)"
            return
        }
        catch {
            Remove-Item $Destination -Force -ErrorAction SilentlyContinue
            if ($_.Exception.Message -like 'SHA-256 mismatch*') { throw }   # integrity failure: never retry silently
            if ($attempt -gt $MaxRetries) {
                throw "Download failed after $($MaxRetries + 1) attempts: $Url`n$($_.Exception.Message)"
            }
            Write-Warning "[download] failed: $($_.Exception.Message). Retrying..."
            Start-Sleep -Seconds (2 * $attempt)
        }
    }
}
