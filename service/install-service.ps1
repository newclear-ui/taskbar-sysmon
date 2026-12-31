#Requires -RunAsAdministrator
# Install the Taskbar SysMon sensor service (requires PawnIO; installs it if missing).
$ErrorActionPreference = 'Stop'

$svcName = 'TaskbarSysMonSvc'
$installDir = 'C:\Program Files\TaskbarSysMon'
$pawnsDir = 'C:\Program Files\PawnIO'
$srcExe = Join-Path $PSScriptRoot 'build\Release\TaskbarSysMonSvc.exe'
if (-not (Test-Path $srcExe)) { throw "Service exe not found: $srcExe (build service first)" }
$srcModules = Join-Path $PSScriptRoot 'modules'
foreach ($m in @('AMDFamily17.bin', 'IntelMSR.bin', 'LpcIO.bin', 'LpcThinkpadEC.bin', 'LpcACPIEC.bin', 'DellSMM.bin')) {
    if (-not (Test-Path (Join-Path $srcModules $m))) { throw "Module not found: $srcModules\$m" }
}

# 1. PawnIO driver
if (-not (Test-Path (Join-Path $pawnsDir 'PawnIOLib.dll'))) {
    Write-Host 'PawnIO not installed; downloading and installing ...'
    $setup = Join-Path $env:TEMP 'PawnIO_setup.exe'
    Invoke-WebRequest 'https://github.com/namazso/PawnIO.Setup/releases/latest/download/PawnIO_setup.exe' -OutFile $setup -UseBasicParsing
    $p = Start-Process -FilePath $setup -ArgumentList '-install', '-silent' -PassThru -Wait
    if ($p.ExitCode -ne 0) { throw "PawnIO installer failed (exit $($p.ExitCode))" }
}
$pawnSvc = Get-Service -Name 'PawnIO' -ErrorAction SilentlyContinue
if (-not $pawnSvc) { throw 'PawnIO service not found after install' }

# 2. Stop existing service, copy files
$existing = Get-Service -Name $svcName -ErrorAction SilentlyContinue
if ($existing) {
    Stop-Service -Name $svcName -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 1200
}
New-Item -ItemType Directory -Force -Path $installDir, (Join-Path $installDir 'modules') | Out-Null
Copy-Item $srcExe (Join-Path $installDir 'TaskbarSysMonSvc.exe') -Force
Copy-Item (Join-Path $srcModules '*') (Join-Path $installDir 'modules') -Force

# 3. Register/update service
$exePath = Join-Path $installDir 'TaskbarSysMonSvc.exe'
if ($existing) {
    & sc.exe config $svcName binPath= "`"$exePath`"" start= auto | Out-Null
} else {
    & sc.exe create $svcName binPath= "`"$exePath`"" start= auto DisplayName= 'Taskbar SysMon Sensor Service' | Out-Null
    & sc.exe description $svcName 'Reads CPU temperature, package power and CPU fan RPM via PawnIO (elevated) and publishes them to shared memory for the Taskbar SysMon Windhawk mod.' | Out-Null
}
& sc.exe failure $svcName reset= 86400 actions= restart/5000/restart/5000/restart/5000 | Out-Null
Start-Service -Name $svcName
Start-Sleep -Seconds 3
$status = (Get-Service -Name $svcName).Status
if ($status -ne 'Running') { throw "Service $svcName is $status" }
Write-Host "Installed and started $svcName ($status). Log: C:\ProgramData\TaskbarSysMon\service.log"
