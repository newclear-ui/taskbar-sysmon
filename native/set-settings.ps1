# Change Taskbar SysMon v2 settings (applied live within ~1 second).
# Only the parameters you pass are modified; everything else is left unchanged.
# Settings live in HKCU\Software\TaskbarSysMon and are read by
# TaskbarSysMonV2Widget.dll inside explorer.exe.
param(
    [ValidateSet('left', 'right')][string]$Placement,
    [ValidateSet(1, 2)][int]$Lines = 0,
    [ValidateSet(0, 1)][int]$ShowTemp = -1,
    [ValidateSet(0, 1)][int]$ShowLoad = -1,
    [ValidateSet(0, 1)][int]$ShowClock = -1,
    [ValidateSet(0, 1)][int]$ShowPower = -1,
    [ValidateSet(0, 1)][int]$ShowFan = -1,
    [ValidateSet(0, 1)][int]$ShowMem = -1,
    [ValidateSet(0, 1)][int]$FanPercent = -1,
    [ValidateSet(0, 1)][int]$MemPercent = -1,
    [ValidateSet(0, 1)][int]$MetricIcons = -1,
    [ValidateSet(0, 1)][int]$ShowGpu = -1,
    [ValidateRange(0, 15)][int]$GpuIndex = -1,
    [string]$ItemOrder,
    [ValidateRange(1, 6)][int]$MinVisible = 0,
    [ValidateRange(1, 10)][int]$RotateSeconds = 0,
    [ValidateSet(0, 1)][int]$ShiftTaskbarLeft = -1,
    [ValidateSet(0, 1)][int]$AutoUpdate = -1,
    [ValidateSet('ko', 'en')][string]$Language
)

$key = 'HKCU:\Software\TaskbarSysMon'
if (-not (Test-Path $key)) { New-Item -Path $key -Force | Out-Null }

function Set-Str([string]$name, [string]$value) {
    Set-ItemProperty -Path $key -Name $name -Value $value -Type String
}
function Set-Int([string]$name, [int]$value) {
    Set-ItemProperty -Path $key -Name $name -Value $value -Type DWord
}

if ($PSBoundParameters.ContainsKey('Placement')) { Set-Str 'placement' $Placement }
if ($Lines -gt 0) { Set-Int 'lines' $Lines }
if ($ShowTemp -ge 0) { Set-Int 'showTemp' $ShowTemp }
if ($ShowLoad -ge 0) { Set-Int 'showLoad' $ShowLoad }
if ($ShowClock -ge 0) { Set-Int 'showClock' $ShowClock }
if ($ShowPower -ge 0) { Set-Int 'showPower' $ShowPower }
if ($ShowFan -ge 0) { Set-Int 'showFan' $ShowFan }
if ($ShowMem -ge 0) { Set-Int 'showMem' $ShowMem }
if ($FanPercent -ge 0) { Set-Int 'fanPercent' $FanPercent }
if ($MemPercent -ge 0) { Set-Int 'memPercent' $MemPercent }
if ($MetricIcons -ge 0) { Set-Int 'metricIcons' $MetricIcons }
if ($ShowGpu -ge 0) { Set-Int 'showGpu' $ShowGpu }
if ($GpuIndex -ge 0) { Set-Int 'gpuIndex' $GpuIndex }
if ($PSBoundParameters.ContainsKey('ItemOrder')) { Set-Str 'itemOrder' $ItemOrder }
if ($MinVisible -gt 0) { Set-Int 'minVisible' $MinVisible }
if ($RotateSeconds -gt 0) { Set-Int 'rotateSeconds' $RotateSeconds }
if ($ShiftTaskbarLeft -ge 0) { Set-Int 'shiftTaskbarLeft' $ShiftTaskbarLeft }
if ($AutoUpdate -ge 0) { Set-Int 'autoUpdate' $AutoUpdate }
if ($PSBoundParameters.ContainsKey('Language')) { Set-Str 'language' $Language }

Get-ItemProperty -Path $key |
    Select-Object placement, lines, showTemp, showLoad, showClock, showPower, showFan, showMem,
                  fanPercent, memPercent, metricIcons, showGpu,
                  gpuIndex, itemOrder, minVisible, rotateSeconds, shiftTaskbarLeft, autoUpdate, language |
    Format-List | Out-String
