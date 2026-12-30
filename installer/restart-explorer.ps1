# Restart the shell explorer.exe as the original (non-elevated) user to release the
# bootstrap DLL. Executed by Setup via ExecAsOriginalUser.
$ErrorActionPreference = 'SilentlyContinue'
if (-not ('TsmRestartNative' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class TsmRestartNative {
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
}
'@
}

$shellPid = [TsmRestartNative]::ShellPid()
if ($shellPid -ne 0) {
    try { Stop-Process -Id $shellPid -Force -ErrorAction Stop } catch {}
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt 2500) {
        if ([TsmRestartNative]::ShellPid() -eq 0) { break }
        Start-Sleep -Milliseconds 100
    }
}
if ([TsmRestartNative]::ShellPid() -eq 0) {
    Start-Process -FilePath (Join-Path $env:WINDIR 'explorer.exe')
}
$sw2 = [System.Diagnostics.Stopwatch]::StartNew()
while ($sw2.ElapsedMilliseconds -lt 15000) {
    if ([TsmRestartNative]::ShellPid() -ne 0) { exit 0 }
    Start-Sleep -Milliseconds 200
}
exit 1
