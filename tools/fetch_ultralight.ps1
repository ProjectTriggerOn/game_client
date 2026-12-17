# Downloads the Ultralight Free SDK 1.4.0 for windows-x64 into a client checkout.
#
#   pwsh tools\fetch_ultralight.ps1
#   pwsh tools\fetch_ultralight.ps1 -Client ..\old-checkout
#   pwsh tools\fetch_ultralight.ps1 -Archive ..\ultralight-1.4.0-win64.7z
#
# A checkout older than this script can run it from a newer checkout with
# -Client <path>, or by copying the script into the older checkout. The default
# target is the checkout containing the script.
#
# The script downloads the official SDK archive, verifies its SHA-256, extracts
# it and installs bin\, include\, lib\, resources\ and license\ into
# ThirdParty\ultralight\. It also adds ThirdParty/ultralight/ to the checkout's
# info/exclude so the fetched files stay out of git status.
param(
    [string]$Client = '',
    # Local SDK archive for testing without a download.
    [string]$Archive = ''
)

$ErrorActionPreference = 'Stop'

$SdkVersion = '1.4.0'
$SdkUri = 'https://ultralig.ht/api/v1/sdk/download?platform=windows-x64&version=1.4.0'
$SdkSha256 = '136D5D166DA07B2029D915CC3C809288E56DD0BCE0F0E54C5102F3ED16CE385A'
$SdkDirectories = @('bin', 'include', 'lib', 'resources', 'license')

function Assert-ArchiveHash {
    param(
        [Parameter(Mandatory = $true)][string]$Path
    )

    $actual = (Get-FileHash -Algorithm SHA256 -LiteralPath $Path).Hash
    if ($actual -ne $SdkSha256) {
        throw "Archive SHA-256 mismatch for $Path (got $actual, expected $SdkSha256)."
    }
}

function Expand-SdkArchive {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string]$Destination
    )

    $sevenZip = Get-Command 7z -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($sevenZip) {
        & $sevenZip.Source x -y "-o$Destination" $Path | Out-Null
        if ($LASTEXITCODE -ne 0) {
            throw "7z failed to extract $Path (exit code $LASTEXITCODE)."
        }
        return
    }

    # bsdtar reads 7z archives; GNU tar does not, so prefer the system copy.
    $tar = Join-Path $env:SystemRoot 'System32\tar.exe'
    if (-not (Test-Path -LiteralPath $tar -PathType Leaf)) {
        $tarCommand = Get-Command tar.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($tarCommand) { $tar = $tarCommand.Source }
    }
    if ($tar -and (Test-Path -LiteralPath $tar -PathType Leaf)) {
        & $tar -xf $Path -C $Destination | Out-Null
        if ($LASTEXITCODE -ne 0) {
            throw "tar.exe failed to extract $Path (exit code $LASTEXITCODE). Windows 11 or Server 2022 is required when 7z is not installed."
        }
        return
    }

    throw 'No 7z on PATH and no Windows tar.exe found; install 7-Zip or run on Windows 11 / Server 2022.'
}

function Add-ExcludeEntry {
    param(
        [Parameter(Mandatory = $true)][string]$ClientPath,
        [Parameter(Mandatory = $true)][string]$Pattern
    )

    $git = Get-Command git.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $git) {
        Write-Host "Warning: git not found; skipped adding $Pattern to info/exclude."
        return
    }

    $excludePath = $null
    try {
        # Collect the output before selecting: in Windows PowerShell 5.1
        # stopping a native command's pipeline early leaves $LASTEXITCODE = -1.
        $excludeOutput = @(& $git.Source -C $ClientPath rev-parse --path-format=absolute --git-path info/exclude 2>$null)
        if ($LASTEXITCODE -eq 0 -and $excludeOutput.Count -gt 0) {
            $excludePath = ([string]$excludeOutput[0]).Trim()
        }
    } catch {
        $excludePath = $null
    }
    if (-not $excludePath) {
        Write-Host "Warning: $ClientPath is not a git checkout; skipped adding $Pattern to info/exclude."
        return
    }

    $existing = ''
    if (Test-Path -LiteralPath $excludePath -PathType Leaf) {
        $existing = [System.IO.File]::ReadAllText($excludePath)
    }
    foreach ($line in ($existing -split "`r?`n")) {
        if ($line.Trim() -eq $Pattern) { return }
    }

    $excludeDir = Split-Path -Parent $excludePath
    if (-not (Test-Path -LiteralPath $excludeDir -PathType Container)) {
        New-Item -ItemType Directory -Force -Path $excludeDir | Out-Null
    }
    $newline = [Environment]::NewLine
    $prefix = ''
    if ($existing.Length -gt 0 -and -not $existing.EndsWith("`n")) {
        $prefix = $newline
    }
    $utf8 = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::AppendAllText($excludePath, $prefix + $Pattern + $newline, $utf8)
}

if (-not $Client) {
    $Client = Split-Path -Parent $PSScriptRoot
}
if (-not (Test-Path -LiteralPath $Client -PathType Container)) {
    throw "Client directory not found: $Client"
}
$Client = (Resolve-Path -LiteralPath $Client).Path

$tempRoot = Join-Path ([System.IO.Path]::GetTempPath()) ('ultralight-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $tempRoot | Out-Null

try {
    if ($Archive) {
        if (-not (Test-Path -LiteralPath $Archive -PathType Leaf)) {
            throw "Archive not found: $Archive"
        }
        $archivePath = (Resolve-Path -LiteralPath $Archive).Path
    } else {
        $archivePath = Join-Path $tempRoot 'ultralight-sdk.7z'
        if ($PSVersionTable.PSVersion.Major -lt 6) {
            [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
        }
        $ProgressPreference = 'SilentlyContinue'
        try {
            Invoke-WebRequest -Uri $SdkUri -OutFile $archivePath -UseBasicParsing
        } catch {
            throw "Downloading Ultralight SDK $SdkVersion failed: $($_.Exception.Message)"
        }
    }

    Assert-ArchiveHash -Path $archivePath

    $extractDir = Join-Path $tempRoot 'sdk'
    New-Item -ItemType Directory -Force -Path $extractDir | Out-Null
    Expand-SdkArchive -Path $archivePath -Destination $extractDir

    $installRoot = Join-Path $Client 'ThirdParty\ultralight'
    New-Item -ItemType Directory -Force -Path $installRoot | Out-Null
    foreach ($name in $SdkDirectories) {
        $source = Join-Path $extractDir $name
        if (-not (Test-Path -LiteralPath $source -PathType Container)) {
            throw "Extracted SDK is missing $name\."
        }
        $target = Join-Path $installRoot $name
        if (Test-Path -LiteralPath $target) {
            Remove-Item -LiteralPath $target -Recurse -Force
        }
        Copy-Item -LiteralPath $source -Destination $target -Recurse
    }

    Add-ExcludeEntry -ClientPath $Client -Pattern 'ThirdParty/ultralight/'

    $licensePath = Join-Path $installRoot 'license\LICENSE.txt'
    Write-Host "Ultralight is licensed under the Ultralight Free License Agreement. By using the SDK you accept its terms; see $licensePath."
    Write-Host "Installed Ultralight SDK $SdkVersion into $installRoot."
} finally {
    if (Test-Path -LiteralPath $tempRoot) {
        Remove-Item -LiteralPath $tempRoot -Recurse -Force
    }
}
