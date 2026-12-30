[한국어](README.md) | English

# Taskbar SysMon

A lightweight system monitor that shows CPU/GPU status inside the Windows 11 taskbar.
It is rendered in the same DWM band as the taskbar, with a tray icon for Settings, About, and Exit.

## Features

- **Taskbar-integrated display** — drawn directly on the taskbar surface without background or border; click-through
- **Left / right placement** — left sits between the weather/widgets area and the Start button; right sits between the app icon group and the system tray
  - If there is not enough room on the right, only Start/Search/running app icons shift left by the needed amount (tray and weather stay in place)
- **1 / 2 lines**, **item on/off** (temp, usage, clock, power, fan), **item order**
- **Auto-collapse + rotation in narrow slots** — lower-priority items merge into one rotating cell with a configurable minimum number of fixed columns
- **Dynamic colors** — colors change with temperature, usage, and power levels
- **Multi-GPU** — select which GPU to display (`gpuIndex`)
- **Tray icon** — Settings window, About window, restart widget, exit
- **Language** — Korean / English (Settings window, About window, tray menu)
- **Sensors**
  - CPU temperature, package power, fan RPM: elevated sensor service + PawnIO (no Core Temp required)
  - CPU usage and clock: Windows performance counters
  - GPU temperature, usage, clock, power, fan: NVIDIA NVML
  - The GPU row is hidden automatically when no NVIDIA GPU is present
- **Low overhead** — updates every second, redraws only when values change

## Screenshots

Left placement:

![Left placement](docs/screenshots/native-v2-left.png)

Right placement (when space is available):

![Right placement](docs/screenshots/native-v2-right-space.png)

Right placement (Start/apps shifted left to make room):

![Right placement - make room](docs/screenshots/native-v2-right-shifted.png)

Settings and About windows:

![Settings window](docs/screenshots/native-v2-settings-en.png)

![About window](docs/screenshots/native-v2-about-en.png)

## Install

Requirements: Windows 11 x64, administrator privileges.

```powershell
# 1) Build (normal privileges)
cmake -S native -B native\build -A x64
cmake --build native\build --config Release

# 2) Install PawnIO sensor service (elevated PowerShell)
powershell -NoProfile -ExecutionPolicy Bypass -File .\service\install-service.ps1

# 3) Install v2 (elevated PowerShell)
powershell -NoProfile -ExecutionPolicy Bypass -File .\native\install-v2.ps1
```

`native\install-v2.ps1` copies files to `C:\Program Files\TaskbarSysMon\v2\`,
registers logon autostart in `HKCU\...\Run`, and starts the agent.

## Usage

- **Right-click tray icon**: `Settings...`, `About...`, `Restart widget`, `Exit`
- **Double-click tray icon**: Settings window
- **Settings**: placement, lines, visible items, priority order, min fixed columns, rotation interval,
  GPU index, language (Korean / English), run at Windows startup, shift Start/apps left on right placement
- Settings are stored in `HKCU\Software\TaskbarSysMon` and applied within about one second.
  Use `native\set-settings.ps1` to change them from the command line.

## Notes

- Windows 11 x64 only.
- CPU temperature, power, and fan are read through the PawnIO sensor service. See [`service/README.md`](service/README.md) for supported environments.
- If an NVIDIA GPU is present the GPU row is shown; otherwise it is hidden automatically.
- Right-placement room making downloads `Taskbar.pdb` from the Microsoft symbol server on first run
  (or after Windows Update) and caches it in `%LOCALAPPDATA%\TaskbarSysMon\symbols`.
  (No user data is uploaded; if symbols cannot be resolved, the capsule is shown on the right only when space is available and otherwise falls back to the left.)
- The capsule itself is click-through; Settings, About, and Exit are provided through the tray icon.

## License

- `native/`, `service/`: MIT
- `service/modules/AMDFamily17.bin`, `LpcIO.bin`: PawnIO.Modules (LGPL-2.1-or-later, `service/modules/COPYING` included)
- PawnIO driver: GPL-2.0 (installed by scripts using the official installer; not included in this repository)
