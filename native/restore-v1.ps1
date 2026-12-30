#Requires -RunAsAdministrator
# Switch back from Taskbar SysMon v2 (native) to v1 (Windhawk mod).
# Stops the v2 agent/widget, removes v2 autostart, re-enables the v1 Windhawk mod.
# v2 files stay installed; run install-v2.ps1 again to switch back to v2.
$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Threading;
public static class TsmV2RestoreEvents {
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

Write-Host 'Stopping v2 agent ...'
[void][TsmV2RestoreEvents]::Signal('Local\TaskbarSysMonV2AgentStop')

$shellPid = [TsmV2RestoreEvents]::ShellPid()
if ($shellPid -ne 0 -and [TsmV2RestoreEvents]::EventExists("Local\TaskbarSysMonV2Boot_$shellPid")) {
    Write-Host 'Unloading v2 widget from explorer ...'
    [void][TsmV2RestoreEvents]::Signal("Local\TaskbarSysMonV2Stop_$shellPid")
    [void][TsmV2RestoreEvents]::WaitEvent("Local\TaskbarSysMonV2Loaded_$shellPid", $false, 8000)
}
Start-Sleep -Milliseconds 1200

$runKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
if (Get-ItemProperty -Path $runKey -Name 'TaskbarSysMonV2Agent' -ErrorAction SilentlyContinue) {
    Remove-ItemProperty -Path $runKey -Name 'TaskbarSysMonV2Agent'
    Write-Host 'Removed v2 agent autostart.'
}

# Restore the taskbar alignment if the v2 widget left it left-aligned for right placement.
$tsmKey = 'HKCU:\Software\TaskbarSysMon'
$origAl = Get-ItemProperty -Path $tsmKey -Name 'TaskbarAlOriginal' -ErrorAction SilentlyContinue
if ($null -ne $origAl) {
    Set-ItemProperty -Path 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced' `
        -Name 'TaskbarAl' -Value ([int]$origAl.TaskbarAlOriginal) -Type DWord
    Remove-ItemProperty -Path $tsmKey -Name 'TaskbarAlOriginal'
    Write-Host 'Restored taskbar alignment.'
}

$v1Key = 'HKLM:\SOFTWARE\Windhawk\Engine\Mods\taskbar-sysmon'
if (-not (Test-Path $v1Key)) {
    Write-Warning 'Windhawk mod registry key not found; v1 was not re-enabled.'
    exit 0
}
Set-ItemProperty -Path $v1Key -Name Disabled -Value 0 -Type DWord
$wh = Get-Service -Name Windhawk -ErrorAction SilentlyContinue
if ($wh) {
    Write-Host 'Re-enabling v1 Windhawk mod (restarting Windhawk service) ...'
    Stop-Service -Name Windhawk -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 800
    Start-Service -Name Windhawk -ErrorAction SilentlyContinue
    Start-Sleep -Seconds 2
}
Write-Host 'Switched to v1 (Windhawk mod). Run native\install-v2.ps1 to switch back to v2.'
