param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('install', 'uninstall')]
    [string]$Action
)
$ErrorActionPreference = 'Stop'
$runtime = Join-Path $PSScriptRoot 'runtime.ps1'
if ($Action -eq 'install') {
    $act = 'install-service'
} else {
    $act = 'uninstall-service'
}
$arg = '-NoProfile -ExecutionPolicy Bypass -File "' + $runtime + '" -Action ' + $act
try {
    $p = Start-Process -FilePath 'powershell.exe' -ArgumentList $arg -Verb RunAs -PassThru -Wait
    if ($p.ExitCode -ne 0) {
        Write-Host ('Sensor service setup failed (exit {0}). See C:\ProgramData\TaskbarSysMon\install.log' -f $p.ExitCode)
        exit 1
    }
    if ($act -eq 'install-service') {
        Write-Host 'Sensor service installed and started.'
    } else {
        Write-Host 'Sensor service removed.'
    }
} catch {
    Write-Host ('Error: ' + $_.Exception.Message)
    exit 1
}
exit 0
