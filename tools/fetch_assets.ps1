# Downloads the released cooked asset pack into a client checkout.
#
#   pwsh tools\fetch_assets.ps1
#   pwsh tools\fetch_assets.ps1 -Client ..\old-checkout
#   pwsh tools\fetch_assets.ps1 -Tag v1.0.0
#   pwsh tools\fetch_assets.ps1 -Source ..\game.pak
#   pwsh tools\fetch_assets.ps1 -Zip ..\TriggerOn-v1.0.0.zip
#
# A checkout older than this script can run it from a newer checkout with
# -Client <path>, or by copying the script into the older checkout. The default
# target is the checkout containing the script.
#
# The pack ships inside the TriggerOn-<tag>.zip release asset; the script
# extracts only resource\game.pak from it. The released pack holds a manifest
# for every client commit that can read it, so one download serves them all;
# this checkout's assets.lock selects its manifest and is checked before the
# file replaces resource\game.pak.
param(
    [string]$Client = '',
    [string]$Repository = 'ProjectTriggerOn/game_client',
    [string]$Tag = 'latest',
    # Local pak path for testing without a release download.
    [string]$Source = '',
    # Local release zip path for testing without a release download.
    [string]$Zip = ''
)

$ErrorActionPreference = 'Stop'

function Assert-PakForLock {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string]$Lock
    )

    $stream = [System.IO.File]::OpenRead($Path)
    try {
        $length = $stream.Length
        if ($length -lt 44) {
            throw "Pack is too small to be a TRIGPAK2 file ($length bytes)."
        }
        $header = New-Object byte[] 44
        $read = 0
        while ($read -lt 44) {
            $n = $stream.Read($header, $read, 44 - $read)
            if ($n -le 0) { throw 'Pack ended before the end of its header.' }
            $read += $n
        }
        $magic = [System.Text.Encoding]::ASCII.GetString($header, 0, 8)
        if ($magic -ne 'TRIGPAK2') {
            if ($magic -eq 'TRIGPAK1') {
                throw 'Downloaded game.pak is a TRIGPAK1 source pack; a cooked TRIGPAK2 pack is required.'
            }
            throw "Downloaded file is not a TriggerOn asset pack (magic '$magic', expected 'TRIGPAK2')."
        }
        $indexLength = [System.BitConverter]::ToUInt32($header, 8)
        if ($indexLength -lt 8 -or $indexLength -gt 8MB) {
            throw "Pack has an invalid index size ($indexLength bytes)."
        }
        if ([int64]44 + $indexLength -gt $length) {
            throw "Pack is truncated: its index is $indexLength bytes but the file is $length bytes."
        }
        $index = New-Object byte[] $indexLength
        $read = 0
        while ($read -lt $indexLength) {
            $n = $stream.Read($index, $read, $indexLength - $read)
            if ($n -le 0) { throw 'Pack index is truncated.' }
            $read += $n
        }
    } finally {
        $stream.Dispose()
    }

    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $actual = $sha.ComputeHash($index)
    } finally {
        $sha.Dispose()
    }
    for ($i = 0; $i -lt 32; $i++) {
        if ($actual[$i] -ne $header[12 + $i]) {
            throw 'Pack index checksum does not match its header.'
        }
    }

    $blobCount = [System.BitConverter]::ToUInt32($index, 0)
    if ($blobCount -gt 65536) { throw "Pack index has an invalid blob count ($blobCount)." }
    $offset = [int64]4 + [int64]$blobCount * 40
    if ($offset + 4 -gt $index.Length) { throw 'Pack index is malformed.' }
    $versionCount = [System.BitConverter]::ToUInt32($index, $offset)
    $offset += 4
    if ($versionCount -gt 1024) { throw "Pack index has an invalid version count ($versionCount)." }

    $locks = New-Object 'System.Collections.Generic.List[string]'
    $found = $false
    for ($v = 0; $v -lt $versionCount; $v++) {
        if ($offset + 44 -gt $index.Length) { throw 'Pack index is truncated in a version record.' }
        $packLock = [System.Text.Encoding]::ASCII.GetString($index, [int]$offset, 40)
        $offset += 40
        $fileCount = [System.BitConverter]::ToUInt32($index, $offset)
        $offset += 4
        if ($fileCount -gt 65536) { throw "Pack version $packLock has an invalid file count ($fileCount)." }
        $locks.Add($packLock)
        if ($packLock -eq $Lock) { $found = $true }
        for ($f = 0; $f -lt $fileCount; $f++) {
            if ($offset + 2 -gt $index.Length) { throw 'Pack index is truncated in a file record.' }
            $pathLength = [System.BitConverter]::ToUInt16($index, [int]$offset)
            $offset += 2
            if ($pathLength -lt 1 -or $pathLength -gt 512) { throw 'Pack index has an invalid file path length.' }
            $offset += $pathLength + 4
            if ($offset -gt $index.Length) { throw 'Pack index is truncated in a file record.' }
        }
    }
    if ($offset -ne $index.Length) { throw 'Pack index has trailing data.' }
    if (-not $found) {
        $available = 'none'
        if ($locks.Count -gt 0) {
            if ($locks.Count -le 8) { $available = $locks -join ', ' }
            else { $available = "$($locks.Count) versions" }
        }
        throw "Pack has no manifest for assets.lock $Lock (available: $available). This checkout needs a newer release or a locally built pack."
    }
}

function Expand-PakFromZip {
    param(
        [Parameter(Mandatory = $true)][string]$ZipPath,
        [Parameter(Mandatory = $true)][string]$Destination
    )

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [System.IO.Compression.ZipFile]::OpenRead($ZipPath)
    try {
        # Compress-Archive on Windows PowerShell uses backslashes; normalise both.
        $entry = $zip.Entries | Where-Object {
            $_.FullName.Replace('\', '/') -ieq 'resource/game.pak'
        } | Select-Object -First 1
        if (-not $entry) {
            throw "Zip does not contain resource/game.pak: $ZipPath"
        }
        $entryStream = $entry.Open()
        try {
            $output = [System.IO.File]::Create($Destination)
            try {
                $entryStream.CopyTo($output)
            } finally {
                $output.Dispose()
            }
        } finally {
            $entryStream.Dispose()
        }
    } finally {
        $zip.Dispose()
    }
}

if (-not $Client) {
    $Client = Split-Path -Parent $PSScriptRoot
}
if (-not (Test-Path -LiteralPath $Client -PathType Container)) {
    throw "Client directory not found: $Client"
}
$Client = (Resolve-Path -LiteralPath $Client).Path
$lockFile = Join-Path $Client 'assets.lock'
if (-not (Test-Path -LiteralPath $lockFile -PathType Leaf)) {
    throw "No assets.lock in $Client; this client commit predates the asset pack."
}
$lock = ([System.IO.File]::ReadAllText($lockFile)).Trim()
if ($lock -notmatch '^[0-9a-f]{40}$') {
    throw "$lockFile does not contain one 40-character lowercase commit ID."
}

$resourceDir = Join-Path $Client 'resource'
if (-not (Test-Path -LiteralPath $resourceDir -PathType Container)) {
    New-Item -ItemType Directory -Force -Path $resourceDir | Out-Null
}
$destination = Join-Path $resourceDir 'game.pak'
$temporary = Join-Path $resourceDir ("game.pak." + [Guid]::NewGuid().ToString('N') + '.tmp')
$temporaryZip = ''

if ($Source -and $Zip) {
    throw 'Use either -Source or -Zip, not both.'
}

try {
    if ($Source) {
        if (-not (Test-Path -LiteralPath $Source -PathType Leaf)) {
            throw "Pak file not found: $Source"
        }
        $sourcePath = (Resolve-Path -LiteralPath $Source).Path
        Copy-Item -LiteralPath $sourcePath -Destination $temporary
    } elseif ($Zip) {
        if (-not (Test-Path -LiteralPath $Zip -PathType Leaf)) {
            throw "Zip file not found: $Zip"
        }
        $zipPath = (Resolve-Path -LiteralPath $Zip).Path
        Expand-PakFromZip -ZipPath $zipPath -Destination $temporary
    } else {
        if ($PSVersionTable.PSVersion.Major -lt 6) {
            [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
        }
        $headers = @{
            Accept = 'application/vnd.github+json'
            'User-Agent' = 'TriggerOn-fetch-assets'
        }
        if ($env:GITHUB_TOKEN) {
            $headers['Authorization'] = "Bearer $($env:GITHUB_TOKEN)"
        }
        if ($Tag -eq 'latest') {
            $releaseUri = "https://api.github.com/repos/$Repository/releases/latest"
        } else {
            $releaseUri = "https://api.github.com/repos/$Repository/releases/tags/" + [Uri]::EscapeDataString($Tag)
        }
        try {
            $release = Invoke-RestMethod -Uri $releaseUri -Headers $headers -UseBasicParsing
        } catch {
            $status = $null
            if ($_.Exception.Response) { $status = [int]$_.Exception.Response.StatusCode }
            if ($Tag -eq 'latest' -and $status -eq 404) {
                # No non-prerelease release yet: fall back to the newest release,
                # including prereleases.
                $listUri = "https://api.github.com/repos/$Repository/releases?per_page=100"
                try {
                    $releases = Invoke-RestMethod -Uri $listUri -Headers $headers -UseBasicParsing
                } catch {
                    throw "Cannot list releases of $Repository from GitHub: $($_.Exception.Message)"
                }
                $release = $releases |
                    Where-Object { -not $_.draft } |
                    Sort-Object { $_.created_at } -Descending |
                    Select-Object -First 1
                if (-not $release) {
                    throw "Cannot read release 'latest' of $Repository from GitHub: no published release found."
                }
                Write-Host "No non-prerelease latest release; using tag '$($release.tag_name)'."
            } else {
                throw "Cannot read release '$Tag' of $Repository from GitHub: $($_.Exception.Message)"
            }
        }
        $releaseTag = $release.tag_name
        if (-not $releaseTag) { $releaseTag = $Tag }
        $assetName = "TriggerOn-$releaseTag.zip"
        $asset = $release.assets | Where-Object { $_.name -eq $assetName } | Select-Object -First 1
        if (-not $asset) {
            throw "Release '$Tag' of $Repository has no $assetName asset."
        }
        $temporaryZip = Join-Path $resourceDir ("release." + [Guid]::NewGuid().ToString('N') + '.zip.tmp')
        $ProgressPreference = 'SilentlyContinue'
        try {
            Invoke-WebRequest -Uri $asset.browser_download_url -Headers @{ 'User-Agent' = 'TriggerOn-fetch-assets' } -OutFile $temporaryZip -UseBasicParsing
        } catch {
            throw "Downloading $assetName from release '$Tag' failed: $($_.Exception.Message)"
        }
        Expand-PakFromZip -ZipPath $temporaryZip -Destination $temporary
    }
    Assert-PakForLock -Path $temporary -Lock $lock
    Move-Item -LiteralPath $temporary -Destination $destination -Force
} finally {
    if (Test-Path -LiteralPath $temporary) {
        Remove-Item -LiteralPath $temporary -Force
    }
    if ($temporaryZip -and (Test-Path -LiteralPath $temporaryZip)) {
        Remove-Item -LiteralPath $temporaryZip -Force
    }
}

$updated = @($destination)
foreach ($config in @('Release', 'Debug')) {
    $buildResource = Join-Path $Client "x64\$config\resource"
    if (Test-Path -LiteralPath $buildResource -PathType Container) {
        $buildPak = Join-Path $buildResource 'game.pak'
        Copy-Item -LiteralPath $destination -Destination $buildPak -Force
        $updated += $buildPak
    }
}
$sizeMiB = [Math]::Round((Get-Item -LiteralPath $destination).Length / 1MB, 1)
Write-Host "Installed game.pak for assets $lock ($sizeMiB MiB):"
foreach ($path in $updated) { Write-Host "  $path" }
