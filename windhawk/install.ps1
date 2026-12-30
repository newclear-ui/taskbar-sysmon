#Requires -RunAsAdministrator
# Build and install the Taskbar SysMon Windhawk mod (manual install, for development / local testing).
$ErrorActionPreference = 'Stop'

$modId = 'taskbar-sysmon'
$sourcePath = Join-Path $PSScriptRoot 'taskbar-sysmon.wh.cpp'
if (-not (Test-Path $sourcePath)) { throw "Source not found: $sourcePath" }
$sourceText = [IO.File]::ReadAllText($sourcePath, [Text.Encoding]::UTF8)

if ($sourceText -notmatch '(?m)^//\s*@version\s+(\S+)') { throw 'Cannot parse @version from mod source' }
$version = $Matches[1]

$whDir = 'C:\Program Files\Windhawk'
if (-not (Test-Path $whDir)) { throw 'Windhawk is not installed (C:\Program Files\Windhawk not found).' }
$iniPath = Join-Path $whDir 'windhawk.ini'
$ini = Get-Content $iniPath -Raw

function Get-IniValue([string]$key) {
    if ($ini -match ('(?m)^' + [regex]::Escape($key) + '=(.*)$')) { return $Matches[1].Trim() }
    throw "$key not found in windhawk.ini"
}
function Resolve-WhPath([string]$raw) {
    $p = $raw -replace '%ProgramData%', $env:ProgramData -replace '%ProgramFiles%', $env:ProgramFiles -replace '%LOCALAPPDATA%', $env:LOCALAPPDATA
    if ([IO.Path]::IsPathRooted($p)) { return $p }
    return (Join-Path $whDir $p)
}

$compilerDir = Resolve-WhPath (Get-IniValue 'CompilerPath')
$engineDir = Resolve-WhPath (Get-IniValue 'EnginePath')
$appDataDir = Resolve-WhPath (Get-IniValue 'AppDataPath')
$registryKey = Get-IniValue 'RegistryKey'

$clang = Join-Path $compilerDir 'bin\clang++.exe'
$incDir = Join-Path $compilerDir 'include'
$windhawkLib = Join-Path $engineDir '64\windhawk.lib'
foreach ($p in @($clang, $incDir, $windhawkLib)) {
    if (-not (Test-Path $p)) { throw "Windhawk component not found: $p" }
}

$modsSourceDir = Join-Path $appDataDir 'ModsSource'
$modsDir = Join-Path $appDataDir 'Engine\Mods\64'
New-Item -ItemType Directory -Force -Path $modsSourceDir, $modsDir | Out-Null

$rand = -join ((48..57) + (97..102) | Get-Random -Count 6 | ForEach-Object { [char]$_ })
$dllName = "${modId}_${version}_${rand}.dll"
$tempDll = Join-Path $env:TEMP $dllName

$clangArgs = @(
    '-std=c++23', '-O2', '-ffp-exception-behavior=maytrap', '-mguard=cf-nochecks', '-shared', '-s',
    '-DUNICODE', '-D_UNICODE',
    '-Wno-unneeded-internal-declaration', '-Wno-deprecated-declarations',
    '-DWINVER=0x0A00', '-D_WIN32_WINNT=0x0A00', '-D_WIN32_IE=0x0A00', '-DNTDDI_VERSION=0x0A000008',
    '-D__USE_MINGW_ANSI_STDIO=0', '-DWH_MOD',
    "-DWH_MOD_ID=L`"$modId`"", "-DWH_MOD_VERSION=L`"$version`"", '-DWH_WINDHAWK_VERSION=0x01070300',
    "-I$incDir", $windhawkLib,
    '-x', 'c++', '-', '-include', 'windhawk_api.h',
    '-target', 'x86_64-w64-mingw32', '-Wl,--export-all-symbols',
    '-lgdiplus', '-lpdh', '-lole32', '-loleaut32', '-luiautomationcore', '-ldxgi',
    '-luser32', '-lgdi32', '-lshell32', '-ladvapi32',
    '-o', $tempDll
)

Write-Host "Compiling $modId $version ..."
$sourceText | & $clang @clangArgs
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $tempDll)) { throw "Compile failed (exit $LASTEXITCODE)" }

Copy-Item $sourcePath (Join-Path $modsSourceDir "$modId.wh.cpp") -Force
Copy-Item $tempDll (Join-Path $modsDir $dllName) -Force

$regPath = "HKLM:\$registryKey\Engine\Mods\$modId"
New-Item -Path $regPath -Force | Out-Null
Set-ItemProperty $regPath -Name LibraryFileName -Value $dllName -Type String
Set-ItemProperty $regPath -Name Disabled -Value 0 -Type DWord
Set-ItemProperty $regPath -Name Include -Value 'explorer.exe' -Type String
Set-ItemProperty $regPath -Name Exclude -Value '' -Type String
Set-ItemProperty $regPath -Name Architecture -Value 'x86-64' -Type String
Set-ItemProperty $regPath -Name Version -Value $version -Type String
Set-ItemProperty $regPath -Name LoggingEnabled -Value 0 -Type DWord

$settingsPath = Join-Path $regPath 'Settings'
New-Item -Path $settingsPath -Force | Out-Null
function Set-DefaultSetting([string]$name, $value, [string]$type) {
    $existing = Get-ItemProperty -Path $settingsPath -Name $name -ErrorAction SilentlyContinue
    if ($null -eq $existing) {
        Set-ItemProperty $settingsPath -Name $name -Value $value -Type $type
    }
}
Set-DefaultSetting 'placement' 'left' 'String'
Set-DefaultSetting 'lines' 2 'DWord'
Set-DefaultSetting 'showTemp' 1 'DWord'
Set-DefaultSetting 'showLoad' 1 'DWord'
Set-DefaultSetting 'showClock' 1 'DWord'
Set-DefaultSetting 'showPower' 1 'DWord'
Set-DefaultSetting 'showFan' 1 'DWord'
Set-DefaultSetting 'gpuIndex' 0 'DWord'

Write-Host 'Restarting Windhawk service ...'
Stop-Service -Name Windhawk -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 800
Start-Service -Name Windhawk
Start-Sleep -Seconds 2
$status = (Get-Service -Name Windhawk).Status
if ($status -ne 'Running') { throw "Windhawk service is $status" }

Write-Host "Installed $modId $version ($dllName) and restarted Windhawk ($status)."
