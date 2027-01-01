# Taskbar SysMon install/uninstall runtime helper.
# Invoked elevated by the installer / uninstaller, or by the portable helper launchers.
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('prepare', 'install', 'uninstall', 'install-service', 'uninstall-service')]
    [string]$Action,
    [string]$InstallDir = ''
)

$ErrorActionPreference = 'Stop'
$svcName = 'TaskbarSysMonSvc'
$svcDisplay = 'Taskbar SysMon Sensor Service'
$logDir = 'C:\ProgramData\TaskbarSysMon'
$logPath = Join-Path $logDir 'install.log'
if (-not (Test-Path -LiteralPath $logDir)) {
    New-Item -ItemType Directory -Force -Path $logDir | Out-Null
}
if (-not $InstallDir) {
    $InstallDir = Split-Path -Parent $PSScriptRoot
}

function Log([string]$msg) {
    $line = '{0} [{1}] {2}' -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'), $Action, $msg
    try { Add-Content -LiteralPath $logPath -Value $line -Encoding UTF8 } catch {}
    Write-Output $line
}

if (-not ('TsmInstallerNative' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class TsmInstallerNative {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    public static extern IntPtr OpenEventW(uint access, bool inherit, string name);
    [DllImport("kernel32.dll")]
    public static extern bool SetEvent(IntPtr h);
    [DllImport("kernel32.dll")]
    public static extern bool CloseHandle(IntPtr h);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr FindWindowW(string cls, string title);
    [DllImport("user32.dll")]
    public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    public static uint ShellPid() {
        IntPtr h = FindWindowW("Shell_TrayWnd", null);
        if (h == IntPtr.Zero) return 0;
        uint pid;
        GetWindowThreadProcessId(h, out pid);
        return pid;
    }
    public static bool EventExists(string name) {
        IntPtr h = OpenEventW(0x00100000, false, name);
        if (h == IntPtr.Zero) return false;
        CloseHandle(h);
        return true;
    }
    public static bool Signal(string name) {
        IntPtr h = OpenEventW(0x0002, false, name);
        if (h == IntPtr.Zero) return false;
        bool ok = SetEvent(h);
        CloseHandle(h);
        return ok;
    }
}
'@
}

function Wait-EventState([string]$name, [bool]$wantedExists, [int]$timeoutMs) {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $timeoutMs) {
        if ([TsmInstallerNative]::EventExists($name) -eq $wantedExists) { return $true }
        Start-Sleep -Milliseconds 100
    }
    return ([TsmInstallerNative]::EventExists($name) -eq $wantedExists)
}

function Stop-Agent {
    $agents = @(Get-Process -Name 'TaskbarSysMonV2Agent' -ErrorAction SilentlyContinue)
    if ($agents.Count -eq 0) {
        Log 'agent not running'
        return
    }
    Log ('stopping agent ({0} process(es))' -f $agents.Count)
    [void][TsmInstallerNative]::Signal('Local\TaskbarSysMonV2AgentStop')
    for ($i = 0; $i -lt 45; $i++) {
        if (-not (Get-Process -Name 'TaskbarSysMonV2Agent' -ErrorAction SilentlyContinue)) {
            return
        }
        Start-Sleep -Milliseconds 100
    }
    Get-Process -Name 'TaskbarSysMonV2Agent' -ErrorAction SilentlyContinue | ForEach-Object {
        try { Stop-Process -Id $_.Id -Force -ErrorAction Stop } catch {}
    }
    Start-Sleep -Milliseconds 400
}

function Stop-Widget {
    $shellPid = [TsmInstallerNative]::ShellPid()
    if ($shellPid -eq 0) { return $false }
    $boot = 'Local\TaskbarSysMonV2Boot_{0}' -f $shellPid
    if (-not [TsmInstallerNative]::EventExists($boot)) { return $false }
    Log ('stopping widget in explorer pid={0}' -f $shellPid)
    [void][TsmInstallerNative]::Signal(('Local\TaskbarSysMonV2Stop_{0}' -f $shellPid))
    [void](Wait-EventState ('Local\TaskbarSysMonV2Loaded_{0}' -f $shellPid) $false 5000)
    return $true
}

function Restart-ShellAfterUnlock {
    $old = [TsmInstallerNative]::ShellPid()
    if ($old -eq 0) { return }
    Log ('restarting explorer to release bootstrap dll (pid={0})' -f $old)
    try { Stop-Process -Id $old -Force -ErrorAction Stop } catch {}
    for ($i = 0; $i -lt 120; $i++) {
        $cur = [TsmInstallerNative]::ShellPid()
        if ($cur -ne 0 -and $cur -ne $old) {
            Log ('explorer restarted (pid={0})' -f $cur)
            return
        }
        Start-Sleep -Milliseconds 150
    }
    Log 'warning: explorer did not report a new shell pid'
}

function Stop-SensorService {
    $svc = Get-Service -Name $svcName -ErrorAction SilentlyContinue
    if (-not $svc) { return }
    if ($svc.Status -ne 'Stopped') {
        Log ('stopping service {0}' -f $svcName)
        Stop-Service -Name $svcName -Force -ErrorAction SilentlyContinue
        for ($i = 0; $i -lt 80; $i++) {
            $svc = Get-Service -Name $svcName -ErrorAction SilentlyContinue
            if (-not $svc -or $svc.Status -eq 'Stopped') { break }
            Start-Sleep -Milliseconds 100
        }
    }
    Start-Sleep -Milliseconds 300
}

function Ensure-PawnIO {
    $lib = 'C:\Program Files\PawnIO\PawnIOLib.dll'
    if (Test-Path -LiteralPath $lib) {
        $svc = Get-Service -Name 'PawnIO' -ErrorAction SilentlyContinue
        if ($svc) {
            Log 'PawnIO present'
            return
        }
    }
    $bundled = Join-Path $InstallDir 'redist\PawnIO_setup.exe'
    $setup = $bundled
    if (Test-Path -LiteralPath $bundled) {
        Log ('using bundled PawnIO setup: {0}' -f $bundled)
    } else {
        Log 'PawnIO not installed; downloading official PawnIO setup'
        $setup = Join-Path $env:TEMP 'PawnIO_setup.exe'
        $url = 'https://github.com/namazso/PawnIO.Setup/releases/latest/download/PawnIO_setup.exe'
        try {
            [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
        } catch {}
        Invoke-WebRequest -Uri $url -OutFile $setup -UseBasicParsing
    }
    $p = Start-Process -FilePath $setup -ArgumentList '-install', '-silent' -PassThru -Wait
    if ($p.ExitCode -ne 0) {
        throw ('PawnIO installer failed (exit {0})' -f $p.ExitCode)
    }
    if (-not (Test-Path -LiteralPath $lib)) {
        throw 'PawnIO installed but PawnIOLib.dll not found'
    }
    if (-not (Get-Service -Name 'PawnIO' -ErrorAction SilentlyContinue)) {
        throw 'PawnIO service not found after install'
    }
    Log 'PawnIO installed'
}

function Register-SensorService([string]$dir) {
    $exe = Join-Path $dir 'TaskbarSysMonSvc.exe'
    if (-not (Test-Path -LiteralPath $exe)) {
        throw ('Service exe not found: {0}' -f $exe)
    }
    foreach ($m in @('AMDFamily17.bin', 'IntelMSR.bin', 'LpcIO.bin', 'LpcThinkpadEC.bin', 'LpcACPIEC.bin', 'DellSMM.bin')) {
        $mp = Join-Path $dir ('modules\' + $m)
        if (-not (Test-Path -LiteralPath $mp)) {
            throw ('Module not found: {0}' -f $mp)
        }
    }
    Ensure-PawnIO
    Stop-SensorService
    $exists = Get-Service -Name $svcName -ErrorAction SilentlyContinue
    if ($exists) {
        & sc.exe config $svcName binPath= "`"$exe`"" start= auto DisplayName= $svcDisplay | Out-Null
    } else {
        & sc.exe create $svcName binPath= "`"$exe`"" start= auto DisplayName= $svcDisplay | Out-Null
    }
    if ($LASTEXITCODE -ne 0) {
        throw ('sc.exe create/config failed (exit {0})' -f $LASTEXITCODE)
    }
    & sc.exe description $svcName 'Reads CPU temperature, package power and CPU fan RPM via PawnIO and publishes them for Taskbar SysMon.' | Out-Null
    & sc.exe failure $svcName reset= 86400 actions= restart/5000/restart/5000/restart/5000 | Out-Null
    Start-Service -Name $svcName
    for ($i = 0; $i -lt 100; $i++) {
        $svc = Get-Service -Name $svcName -ErrorAction SilentlyContinue
        if ($svc -and $svc.Status -eq 'Running') {
            Log ('service {0} running ({1})' -f $svcName, $exe)
            return
        }
        Start-Sleep -Milliseconds 100
    }
    throw ('Service {0} did not reach Running state' -f $svcName)
}

function Remove-SensorService {
    Stop-SensorService
    $svc = Get-Service -Name $svcName -ErrorAction SilentlyContinue
    if ($svc) {
        Log ('deleting service {0}' -f $svcName)
        & sc.exe delete $svcName | Out-Null
        for ($i = 0; $i -lt 60; $i++) {
            if (-not (Get-Service -Name $svcName -ErrorAction SilentlyContinue)) { break }
            Start-Sleep -Milliseconds 150
        }
    }
}

function Seed-Settings {
    $key = 'HKCU:\Software\TaskbarSysMon'
    $hadKey = Test-Path $key
    if (-not $hadKey) {
        New-Item -Path $key -Force | Out-Null
    }
    $cur = Get-ItemProperty -Path $key -ErrorAction SilentlyContinue
    $lang = 'en'
    try {
        if ((Get-UICulture).Name -like 'ko*') { $lang = 'ko' }
    } catch {}
    $strDefaults = [ordered]@{
        placement = 'left'
        itemOrder = 'temp,load,clock,power,fan,mem'
        language = $lang
    }
    $intDefaults = [ordered]@{
        lines = 2
        showTemp = 1
        showLoad = 1
        showClock = 1
        showPower = 1
        showFan = 1
        showMem = 1
        fanPercent = 0
        memPercent = 0
        metricIcons = 1
        showGpu = 1
        gpuIndex = 0
        minVisible = 2
        rotateSeconds = 2
        shiftTaskbarLeft = 1
        autoUpdate = 0
    }
    foreach ($name in $strDefaults.Keys) {
        $has = $false
        if ($null -ne $cur) {
            $has = ($null -ne $cur.PSObject.Properties[$name])
        }
        if (-not $has) {
            Set-ItemProperty -Path $key -Name $name -Value ([string]$strDefaults[$name]) -Type String
        }
    }
    foreach ($name in $intDefaults.Keys) {
        $has = $false
        if ($null -ne $cur) {
            $has = ($null -ne $cur.PSObject.Properties[$name])
        }
        if (-not $has) {
            Set-ItemProperty -Path $key -Name $name -Value ([int]$intDefaults[$name]) -Type DWord
        }
    }
    Log 'settings seeded (existing values preserved)'
}

Log ('start installDir="{0}"' -f $InstallDir)
$exitCode = 0
try {
    switch ($Action) {
        'prepare' {
            Stop-Agent
            $hadBootstrap = Stop-Widget
            Stop-SensorService
            if ($hadBootstrap) {
                Log 'bootstrap was loaded in explorer; requesting explorer restart'
                $exitCode = 10
            } else {
                Log 'prepare done'
                $exitCode = 0
            }
        }
        'install' {
            $agent = Join-Path $InstallDir 'TaskbarSysMonV2Agent.exe'
            if (-not (Test-Path -LiteralPath $agent)) {
                throw ('Agent exe not found: {0}' -f $agent)
            }
            Register-SensorService $InstallDir
            Seed-Settings
            Log 'install done'
            $exitCode = 0
        }
        'uninstall' {
            Stop-Agent
            $hadBootstrap = Stop-Widget
            Remove-SensorService
            if ($hadBootstrap) {
                Restart-ShellAfterUnlock
            }
            Log 'uninstall done'
            $exitCode = 0
        }
        'install-service' {
            Register-SensorService $InstallDir
            $exitCode = 0
        }
        'uninstall-service' {
            Remove-SensorService
            $exitCode = 0
        }
    }
} catch {
    Log ('ERROR: ' + $_.Exception.Message)
    $exitCode = 1
}
exit $exitCode
