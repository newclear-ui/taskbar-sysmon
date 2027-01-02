# Build the Taskbar SysMon installer and portable zip.
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File .\installer\package.ps1
#   powershell -NoProfile -ExecutionPolicy Bypass -File .\installer\package.ps1 -SkipBuild
param(
    [string]$Version = '0.1.8',
    [string]$Configuration = 'Release',
    [switch]$SkipBuild,
    [string]$InnoSetupPath = ''
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$nativeBuild = Join-Path $root "native\build\$Configuration"
$serviceBuild = Join-Path $root "service\build\$Configuration"

if (-not $SkipBuild) {
    Write-Host 'Building native v2 binaries ...'
    & cmake --build (Join-Path $root 'native\build') --config $Configuration
    if ($LASTEXITCODE -ne 0) { throw 'native build failed' }
    Write-Host 'Building sensor service ...'
    & cmake --build (Join-Path $root 'service\build') --config $Configuration
    if ($LASTEXITCODE -ne 0) { throw 'service build failed' }
}

$required = @(
    (Join-Path $nativeBuild 'TaskbarSysMonV2Agent.exe'),
    (Join-Path $nativeBuild 'TaskbarSysMonV2Bootstrap.dll'),
    (Join-Path $nativeBuild 'TaskbarSysMonV2Widget.dll'),
    (Join-Path $nativeBuild 'TaskbarSysMonPluginSample.exe'),
    (Join-Path $nativeBuild 'TaskbarSysMonPluginMouseBattery.exe'),
    (Join-Path $nativeBuild 'TaskbarSysMonPluginDiskIO.exe'),
    (Join-Path $nativeBuild 'TaskbarSysMonPluginNetworkIO.exe'),
    (Join-Path $root 'native\plugins\disk.ini'),
    (Join-Path $root 'native\plugins\mouse.ini'),
    (Join-Path $root 'native\plugins\disk_io.ini'),
    (Join-Path $root 'native\plugins\network_io.ini'),
    (Join-Path $serviceBuild 'TaskbarSysMonSvc.exe'),
    (Join-Path $root 'service\modules\AMDFamily17.bin'),
    (Join-Path $root 'service\modules\IntelMSR.bin'),
    (Join-Path $root 'service\modules\LpcIO.bin'),
    (Join-Path $root 'service\modules\LpcThinkpadEC.bin'),
    (Join-Path $root 'service\modules\LpcACPIEC.bin'),
    (Join-Path $root 'service\modules\DellSMM.bin'),
    (Join-Path $root 'service\modules\COPYING')
)
foreach ($f in $required) {
    if (-not (Test-Path -LiteralPath $f)) { throw "Required build file missing: $f" }
}

if (-not $InnoSetupPath) {
    $candidates = @(
        'C:\Tools\InnoSetup6\ISCC.exe',
        'C:\Program Files (x86)\Inno Setup 6\ISCC.exe',
        'C:\Program Files\Inno Setup 6\ISCC.exe'
    )
    foreach ($c in $candidates) {
        if (Test-Path -LiteralPath $c) { $InnoSetupPath = $c; break }
    }
}
if (-not $InnoSetupPath -or -not (Test-Path -LiteralPath $InnoSetupPath)) {
    throw 'ISCC.exe not found. Install Inno Setup 6 or pass -InnoSetupPath.'
}

$dist = Join-Path $root 'dist'
New-Item -ItemType Directory -Force -Path $dist | Out-Null

# ---- Third-party PawnIO setup (bundled; GPL-2.0) ---------------------------
$pawnioVersion = '2.2.0'
$pawnioUrl = "https://github.com/namazso/PawnIO.Setup/releases/download/$pawnioVersion/PawnIO_setup.exe"
$pawnioHash = '1F519A22E47187F70A1379A48CA604981C4FCF694F4E65B734AAA74A9FBA3032'
$vendorDir = Join-Path $PSScriptRoot 'vendor'
$pawnioExe = Join-Path $vendorDir 'PawnIO_setup.exe'
New-Item -ItemType Directory -Force -Path $vendorDir | Out-Null
if (-not (Test-Path -LiteralPath $pawnioExe)) {
    Write-Host "Downloading PawnIO_setup.exe $pawnioVersion ..."
    Invoke-WebRequest -Uri $pawnioUrl -OutFile $pawnioExe -UseBasicParsing
}
$gotHash = (Get-FileHash -LiteralPath $pawnioExe -Algorithm SHA256).Hash
if ($gotHash -ne $pawnioHash) {
    throw "PawnIO_setup.exe SHA256 mismatch: $gotHash (expected $pawnioHash)"
}

# ---- Portable package -------------------------------------------------------
$stageRoot = Join-Path $dist "stage\TaskbarSysMon-Portable-$Version"
$stageTools = Join-Path $stageRoot 'tools'
$stageModules = Join-Path $stageRoot 'modules'
$stageRedist = Join-Path $stageRoot 'redist'
$stagePlugins = Join-Path $stageRoot 'plugins'
New-Item -ItemType Directory -Force -Path $stageRoot, $stageTools, $stageModules, $stageRedist, $stagePlugins | Out-Null

Copy-Item (Join-Path $nativeBuild 'TaskbarSysMonV2Agent.exe') $stageRoot -Force
Copy-Item (Join-Path $nativeBuild 'TaskbarSysMonV2Bootstrap.dll') $stageRoot -Force
Copy-Item (Join-Path $nativeBuild 'TaskbarSysMonV2Widget.dll') $stageRoot -Force
Copy-Item (Join-Path $nativeBuild 'TaskbarSysMonPluginSample.exe') $stagePlugins -Force
Copy-Item (Join-Path $nativeBuild 'TaskbarSysMonPluginMouseBattery.exe') $stagePlugins -Force
Copy-Item (Join-Path $nativeBuild 'TaskbarSysMonPluginDiskIO.exe') $stagePlugins -Force
Copy-Item (Join-Path $nativeBuild 'TaskbarSysMonPluginNetworkIO.exe') $stagePlugins -Force
Copy-Item (Join-Path $root 'native\plugins\disk.ini') $stagePlugins -Force
Copy-Item (Join-Path $root 'native\plugins\mouse.ini') $stagePlugins -Force
Copy-Item (Join-Path $root 'native\plugins\disk_io.ini') $stagePlugins -Force
Copy-Item (Join-Path $root 'native\plugins\network_io.ini') $stagePlugins -Force
Copy-Item (Join-Path $serviceBuild 'TaskbarSysMonSvc.exe') $stageRoot -Force
Copy-Item (Join-Path $root 'service\modules\AMDFamily17.bin') $stageModules -Force
Copy-Item (Join-Path $root 'service\modules\IntelMSR.bin') $stageModules -Force
Copy-Item (Join-Path $root 'service\modules\LpcIO.bin') $stageModules -Force
Copy-Item (Join-Path $root 'service\modules\LpcThinkpadEC.bin') $stageModules -Force
Copy-Item (Join-Path $root 'service\modules\LpcACPIEC.bin') $stageModules -Force
Copy-Item (Join-Path $root 'service\modules\DellSMM.bin') $stageModules -Force
Copy-Item (Join-Path $root 'service\modules\COPYING') $stageModules -Force
Copy-Item $pawnioExe $stageRedist -Force
Copy-Item (Join-Path $PSScriptRoot 'licenses\PawnIO-GPL-2.0.txt') $stageRedist -Force
Copy-Item (Join-Path $PSScriptRoot 'licenses\Intel-IGCL-License.txt') $stageRedist -Force
Copy-Item (Join-Path $PSScriptRoot 'licenses\THIRD-PARTY-NOTICES.txt') $stageRedist -Force
Copy-Item (Join-Path $PSScriptRoot 'runtime.ps1') $stageTools -Force
Copy-Item (Join-Path $PSScriptRoot 'portable\sensors-elevate.ps1') $stageTools -Force
Copy-Item (Join-Path $root 'native\set-settings.ps1') $stageTools -Force
Copy-Item (Join-Path $PSScriptRoot 'portable\Install-Sensors.cmd') $stageRoot -Force
Copy-Item (Join-Path $PSScriptRoot 'portable\Uninstall-Sensors.cmd') $stageRoot -Force
Copy-Item (Join-Path $PSScriptRoot 'README-Portable.txt') $stageRoot -Force

$zip = Join-Path $dist "TaskbarSysMon-Portable-$Version.zip"
Compress-Archive -Path $stageRoot -DestinationPath $zip -CompressionLevel Optimal -Force

# ---- Installer --------------------------------------------------------------
$iss = Join-Path $PSScriptRoot 'TaskbarSysMon.iss'
Write-Host 'Compiling installer ...'
& $InnoSetupPath $iss
if ($LASTEXITCODE -ne 0) { throw "ISCC failed (exit $LASTEXITCODE)" }
$setup = Join-Path $dist "TaskbarSysMon-Setup-$Version.exe"
if (-not (Test-Path -LiteralPath $setup)) { throw "Installer output missing: $setup" }

Write-Host ''
foreach ($out in @($setup, $zip)) {
    $item = Get-Item -LiteralPath $out
    $hash = (Get-FileHash -LiteralPath $out -Algorithm SHA256).Hash
    Write-Host ("{0}  {1} bytes  SHA256 {2}" -f $item.Name, $item.Length, $hash)
}
