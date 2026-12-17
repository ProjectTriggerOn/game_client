# Builds and runs the netcode unit tests (Game\tests\test_net_*.cpp) with the
# game's Release code-generation flags, so the shared sim inside them behaves
# exactly as it does in TriggerOn.exe. A test lists any extra translation units
# on its first line: // net-test-sources: Network/a.cpp Network/b.cpp
# Run from anywhere: powershell -File tools/run_net_tests.ps1

$ErrorActionPreference = 'Stop'

# Locate vcvars64.bat through vswhere so any VS edition or install path works;
# fall back to the standard VS 2022 Build Tools path when vswhere is absent.
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vcvars = $null
if (Test-Path $vswhere) {
    $vsPath = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ($vsPath) {
        $candidate = Join-Path ($vsPath | Select-Object -First 1) 'VC\Auxiliary\Build\vcvars64.bat'
        if (Test-Path $candidate) { $vcvars = $candidate }
    }
}
if (-not $vcvars) {
    $vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
}
if (-not (Test-Path $vcvars)) {
    Write-Error "vcvars64.bat not found: $vcvars"
}
# vcvars64.bat may call vswhere from PATH, so keep its directory on PATH.
$installer = Split-Path -Parent $vswhere
if (Test-Path $installer) { $env:PATH = "$installer;$env:PATH" }

# Keep in step with cl_common.props (Release).
$clFlags = '/nologo /std:c++17 /EHsc /O2 /Oi /fp:precise /W4 /WX /sdl /permissive- /DNOMINMAX /MT /I Shared /I Network'

$repo = Split-Path -Parent $PSScriptRoot
Push-Location $repo
try {
    $tests = @(Get-ChildItem 'Game\tests\test_net_*.cpp' | Sort-Object Name)
    if ($tests.Count -eq 0) {
        Write-Error 'no Game\tests\test_net_*.cpp found'
    }

    foreach ($test in $tests) {
        $name = $test.BaseName
        $outDir = "x64\nettests\$name"
        New-Item -ItemType Directory -Force $outDir | Out-Null

        $extra = ''
        $first = Get-Content $test.FullName -TotalCount 1
        if ($first -match '^//\s*net-test-sources:\s*(.+)$') {
            $extra = ($Matches[1].Trim() -split '\s+' | ForEach-Object { $_ -replace '/', '\' }) -join ' '
        }

        $exe = "$outDir\$name.exe"
        cmd /c "call `"$vcvars`" >nul && cl $clFlags $($test.FullName) $extra /Fo:$outDir\ /Fe:$exe"
        if ($LASTEXITCODE -ne 0) {
            Write-Host "BUILD FAILED: $name"
            exit 1
        }

        & ".\$exe"
        if ($LASTEXITCODE -ne 0) {
            Write-Host "TEST FAILED: $name"
            exit 1
        }
    }

    Write-Host "$($tests.Count) test program(s), all passed"
    exit 0
} finally {
    Pop-Location
}
