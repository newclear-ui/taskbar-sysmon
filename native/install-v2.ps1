#Requires -RunAsAdministrator
# Install / update Taskbar SysMon v2 (native, no Windhawk dependency).
#   - copies the bootstrap/widget DLLs and agent exe to C:\Program Files\TaskbarSysMon\v2
#   - seeds HKCU\Software\TaskbarSysMon settings (from v1 Windhawk settings if present)
#   - registers the per-user agent in HKCU Run (logon autostart)
#   - disables the v1 Windhawk mod (unless -KeepV1) so the capsule is not drawn twice
#   - starts the agent, which injects the bootstrap into explorer.exe
#
# Existing v2 widget in explorer.exe is stopped before copying. The bootstrap DLL
# itself cannot be replaced while explorer has it loaded; if that happens, restart
# explorer.exe (or reboot) once so the new bootstrap is injected.
param(
    [string]$BuildDir = (Join-Path $PSScriptRoot 'build\Release'),
    [switch]$KeepV1,
    [switch]$FromV1
)
$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Threading;
public static class TsmV2Events {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern IntPtr OpenEventW(uint access, bool inherit, string name);
    [DllImport("kernel32.dll")] static extern bool SetEvent(IntPtr h);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr FindWindowW(string cls, string title);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    public static uint ShellPid() {
        IntPtr h = FindWindowW("Shell_TrayWnd", null);
        if (h == IntPtr.Zero) return 0;
        uint pid; GetWindowThreadProcessId(h, out pid); return pid;
    }
    public static bool EventExists(string name) {
        IntPtr h = OpenEventW(0x00100000, false, name);
        if (h == IntPtr.Zero) return false;
        CloseHandle(h); return true;
    }
    public static bool Signal(string name) {
        IntPtr h = OpenEventW(0x0002, false, name);
        if (h == IntPtr.Zero) return false;
        SetEvent(h); CloseHandle(h); return true;
    }
    public static bool WaitEvent(string name, bool exists, int timeoutMs) {
        int waited = 0;
        while (waited <= timeoutMs) {
            if (EventExists(name) == exists) return true;
            Thread.Sleep(100); waited += 100;
        }
        return false;
    }
}
'@

$installDir = 'C:\Program Files\TaskbarSysMon\v2'
$srcBootstrap = Join-Path $BuildDir 'TaskbarSysMonV2Bootstrap.dll'
$srcWidget = Join-Path $BuildDir 'TaskbarSysMonV2Widget.dll'
$srcAgent = Join-Path $BuildDir 'TaskbarSysMonV2Agent.exe'
foreach ($f in @($srcBootstrap, $srcWidget, $srcAgent)) {
    if (-not (Test-Path $f)) { throw "Build output not found: $f (build native/ first)" }
}

$logDir = Join-Path $env:LOCALAPPDATA 'TaskbarSysMon'
New-Item -ItemType Directory -Force -Path $logDir | Out-Null

Write-Host 'Stopping existing v2 agent/widget ...'
[void][TsmV2Events]::Signal('Local\TaskbarSysMonV2AgentStop')
$shellPid = [TsmV2Events]::ShellPid()
if ($shellPid -ne 0 -and [TsmV2Events]::EventExists("Local\TaskbarSysMonV2Boot_$shellPid")) {
    [void][TsmV2Events]::Signal("Local\TaskbarSysMonV2Stop_$shellPid")
    [void][TsmV2Events]::WaitEvent("Local\TaskbarSysMonV2Loaded_$shellPid", $false, 8000)
}
Start-Sleep -Milliseconds 1200

Write-Host "Copying v2 files to $installDir ..."
New-Item -ItemType Directory -Force -Path $installDir | Out-Null
try {
    Copy-Item $srcWidget (Join-Path $installDir 'TaskbarSysMonV2Widget.dll') -Force
    Copy-Item $srcAgent (Join-Path $installDir 'TaskbarSysMonV2Agent.exe') -Force
    $bootTarget = Join-Path $installDir 'TaskbarSysMonV2Bootstrap.dll'
    try {
        Copy-Item $srcBootstrap $bootTarget -Force
    } catch {
        Write-Warning "Could not replace TaskbarSysMonV2Bootstrap.dll (currently loaded in explorer.exe). Restart explorer.exe or reboot to apply the new bootstrap."
    }
} catch {
    throw "Copy failed: $($_.Exception.Message)"
}

# ---- Settings: seed HKCU\Software\TaskbarSysMon from v1 (or defaults)
$v2Key = 'HKCU:\Software\TaskbarSysMon'
$v1Settings = 'HKLM:\SOFTWARE\Windhawk\Engine\Mods\taskbar-sysmon\Settings'
if ($FromV1 -or -not (Test-Path $v2Key)) {
    $s = @{
        placement = 'left'; lines = 2
        showTemp = 1; showLoad = 1; showClock = 1; showPower = 1; showFan = 1; showMem = 1; showGpu = 1
        gpuIndex = 0; itemOrder = 'temp,load,clock,power,fan,mem'
        minVisible = 2; rotateSeconds = 2; shiftTaskbarLeft = 1; language = 'ko'
    }
    if (Test-Path $v1Settings) {
        $v1 = Get-ItemProperty $v1Settings
        foreach ($name in @('placement', 'lines', 'showTemp', 'showLoad', 'showClock', 'showPower',
                            'showFan', 'showMem', 'gpuIndex', 'itemOrder', 'minVisible', 'rotateSeconds', 'shiftTaskbarLeft')) {
            $p = $v1.PSObject.Properties[$name]
            if ($null -ne $p -and $null -ne $p.Value) { $s[$name] = $p.Value }
        }
    }
    New-Item -Path $v2Key -Force | Out-Null
    foreach ($name in @('placement', 'itemOrder', 'language')) {
        Set-ItemProperty -Path $v2Key -Name $name -Value ([string]$s[$name]) -Type String
    }
    foreach ($name in @('lines', 'showTemp', 'showLoad', 'showClock', 'showPower', 'showFan', 'showMem', 'showGpu',
                        'gpuIndex', 'minVisible', 'rotateSeconds', 'shiftTaskbarLeft')) {
        Set-ItemProperty -Path $v2Key -Name $name -Value ([int]$s[$name]) -Type DWord
    }
    Write-Host "Seeded settings in HKCU\Software\TaskbarSysMon."
}

# ---- Disable v1 Windhawk mod (keep its files/settings intact)
$v1Key = 'HKLM:\SOFTWARE\Windhawk\Engine\Mods\taskbar-sysmon'
if (-not $KeepV1 -and (Test-Path $v1Key)) {
    Set-ItemProperty -Path $v1Key -Name Disabled -Value 1 -Type DWord
    $wh = Get-Service -Name Windhawk -ErrorAction SilentlyContinue
    if ($wh) {
        Write-Host 'Disabling v1 Windhawk mod (restarting Windhawk service) ...'
        Stop-Service -Name Windhawk -Force -ErrorAction SilentlyContinue
        Start-Sleep -Milliseconds 800
        Start-Service -Name Windhawk -ErrorAction SilentlyContinue
        Start-Sleep -Seconds 1
    }
}

# ---- Autostart (HKCU Run)
$agentPath = Join-Path $installDir 'TaskbarSysMonV2Agent.exe'
$runKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
Set-ItemProperty -Path $runKey -Name 'TaskbarSysMonV2Agent' -Value "`"$agentPath`" run" -Type String

# ---- Start supervisor now
Write-Host 'Starting TaskbarSysMonV2Agent ...'
Start-Process -FilePath $agentPath -ArgumentList 'run' -WindowStyle Hidden
$shellPid = [TsmV2Events]::ShellPid()
$bootName = "Local\TaskbarSysMonV2Boot_$shellPid"
$loadedName = "Local\TaskbarSysMonV2Loaded_$shellPid"
$ok = $false
if ($shellPid -ne 0) {
    $ok = [TsmV2Events]::WaitEvent($loadedName, $true, 8000)
}
if ($ok) {
    Write-Host "Taskbar SysMon v2 is running (explorer pid=$shellPid). Logs: $logDir\v2-*.log"
} else {
    Write-Warning "v2 did not report a loaded widget within 8s (boot event=$([TsmV2Events]::EventExists($bootName))). See $logDir\v2-*.log. If an old bootstrap DLL is still loaded in explorer, restart explorer.exe or reboot."
}
