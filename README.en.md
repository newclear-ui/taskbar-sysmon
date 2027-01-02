[한국어](README.md#한국어) | English

# Taskbar SysMon

A lightweight system monitor that shows CPU/GPU status inside the Windows 11/10 taskbar.
It is drawn directly on the taskbar surface, with a tray icon for Settings, About, and Exit.

## Download

Available from [GitHub Releases](https://github.com/newclear-ui/taskbar-sysmon/releases/latest).

| File | Description |
|---|---|
| `TaskbarSysMon-Setup-0.1.7.exe` | Installer. Lets you change the installation path and registers Start Menu / Uninstall entries. Bundles the official `PawnIO_setup.exe` 2.2.0 and its license, and installs PawnIO automatically when needed. |
| `TaskbarSysMon-Portable-0.1.7.zip` | Portable build. Extract and run `TaskbarSysMonV2Agent.exe`. For CPU sensors, run `Install-Sensors.cmd` (administrator). PawnIO is included. |

- The Visual C++ Redistributable is not required (runtime is statically linked).
- GPU sensors use the installed graphics driver's API:
  - NVIDIA: <https://www.nvidia.com/drivers/>
  - AMD: <https://www.amd.com/en/support>
  - Intel: <https://www.intel.com/content/www/us/en/download-center/home.html>
- CPU sensors (temperature, power, fan) require PawnIO, which is included in the installer/portable package: <https://github.com/namazso/PawnIO.Setup>

## Features

- **Taskbar-integrated display** — drawn directly on the taskbar surface without background or border; click-through
- **Left / right placement** — left sits between the weather/widgets area and the Start button; right sits between the app icon group and the system tray
  - If there is not enough room on the right, only Start/Search/running app icons shift left by the needed amount (tray and weather stay in place)
- **1 / 2 lines**, **item on/off** (temp, usage, clock, power, fan, memory), **item order**
- **Memory usage** — CPU row shows system RAM usage, GPU row shows GPU memory usage in GB
- **Fan / memory as %** — enable `Show fan as %` and `Show memory as %` under Display options in Settings
  - `fanPercent` / `memPercent` (default 0). CPU fan RPM sources are converted with 3000 RPM = 100% as a reference; GPU fan percent from the driver is used directly
  - A square fan icon and a small RAM-module icon are drawn before fan/memory values so multiple `%` metrics stay distinguishable
  - `Show fan/memory icons` (`metricIcons`, default 1) toggles the icons; icons line up in a fixed column across CPU/GPU rows and sit next to the value
- **Auto-collapse + rotation in narrow slots** — lower-priority items merge into one rotating cell with a configurable minimum number of fixed columns
- **Dynamic colors** — colors change with temperature, usage, and power levels
- **CPU / GPU visibility** — CPU is always shown; GPU can be turned on or off in Settings (`showGpu`)
- **Multi-GPU** — select which GPU to display (`gpuIndex`)
- **Tray icon** — Settings window, About window, restart widget, exit
- **Language** — Korean / English (Settings window, About window, tray menu)
- **Sensors**
  - CPU temperature, package power, fan RPM: elevated sensor service + PawnIO — native AMD Ryzen (SMN/RAPL) and Intel Core (MSR/RAPL) support (no Core Temp required)
  - CPU usage and clock: Windows performance counters
  - CPU system memory usage: Windows physical memory usage (`GlobalMemoryStatusEx`)
  - GPU temperature, usage, clock, power, fan: NVIDIA NVML / AMD ADL / Intel IGCL
  - GPU memory usage: NVIDIA via NVML; AMD/Intel via Windows GPU Adapter Memory counters (PDH, Dedicated+Shared)
  - For AMD/Intel GPUs where the vendor API provides no reading, usage falls back to Windows GPU Engine counters (PDH)
  - The GPU row is hidden automatically when no supported GPU/metric is available
  - If fan speed cannot be read on this PC (e.g. laptop EC), the fan item is hidden automatically
- **Low overhead** — updates every second, redraws only when values change
- **Auto-hide in fullscreen** — hides the overlay and plugins when a game or video player (e.g. PotPlayer) covers the taskbar's monitor in fullscreen, and restores them when leaving fullscreen.
- **View log** — opens the log folder from Settings and selects the latest log. 256 KB per file, no user paths recorded, portable keeps logs in `logs\` next to the app
- **Feedback** — tray right-click → `Send log...`: enter an optional description; the app creates a local log report, then opens either an email to newclear@gmail.com (`Send via email`) or a GitHub issue page prefilled with your description and environment (`Send via GitHub`). No email address entry is required (GitHub uses your account), and the log file stays local until you attach it.
- **Automatic updates** — off by default. When enabled, periodically checks the latest GitHub release, downloads the installer, verifies SHA-256 and runs it (UAC approval required); portable builds only check and show a manual install hint. Toggle and `Check now` live in Settings → `Update` (`autoUpdate`, default 0)
- **Plugins** — external persistent-process plugins can be placed anywhere on the taskbar (`left`, `right`, `main-left`, `main-right`, `custom`). Includes `Disk`, wireless mouse battery, Disk I/O and Network I/O example plugins. Per-plugin taskbar name, compact size, 2-row layout, position (`anchor`/`x`) and visible items (select disks / network adapters) can be edited in Settings → `Plugins`. Guide, authoring reference and community plugin submissions: [`docs/plugins.md`](docs/plugins.md)
- **Settings sections** — Settings is split into `Display` / `Plugins` / `Update` tabs

## Plugins

External plugins can add any status to the taskbar; name, compact size and position are configurable in Settings. Browse all official and community plugins with screenshots in the **[Plugin Gallery](docs/plugin-gallery.md)**.

| Link | Description |
|---|---|
| [Plugin guide & authoring reference](docs/plugins.md) | Install, protocol, icons/tones, settings/placement, examples |
| [Mouse battery example source](native/plugins/mouse_battery_plugin.cpp) · [config](native/plugins/mouse.ini) | Real HID battery reader for Attack Shark X11 / VXE R1 Pro Max |
| [Disk I/O example source](native/plugins/disk_io_plugin.cpp) · [config](native/plugins/disk_io.ini) | Selected disk read/write speed (2 rows by default: write top, read bottom) |
| [Network I/O example source](native/plugins/network_io_plugin.cpp) · [config](native/plugins/network_io.ini) | LAN/Wi-Fi adapter selection, upload/download speed (2 rows by default: upload top, download bottom) |
| [Disk example source](native/plugins/sample_plugin.cpp) · [config](native/plugins/disk.ini) | Minimal C++ plugin example (drive usage) |
| [Community plugin guide](community-plugins/README.md) | Submission rules, checklist, folder layout |
| [Submit a plugin](https://github.com/newclear-ui/taskbar-sysmon/issues/new?template=plugin-submission.yml) | Attach source + config via GitHub Issue |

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

Windows 10 (VM, 1920×1080):

![Windows 10 taskbar](docs/screenshots/win10-test-1920.png)

## Build and install from source

Requirements: Windows 10/11 x64, administrator privileges.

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

Release packages (installer and portable zip) are built with Inno Setup 6:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\installer\package.ps1
```

## Usage

- **Right-click tray icon**: `Settings...`, `Check for updates...`, `Send log...`, `About...`, `Restart widget`, `Exit`
- **Double-click tray icon**: Settings window
- **Settings tabs**: `Display` (placement, lines, visible items, priority, GPU, display options), `Plugins` (detected list, taskbar name/compact/2 rows/position, item selection, open folder, refresh, guide, gallery, community), `Update` (current version, automatic updates, check now)
- **Settings**: placement, lines, visible items, priority order, min fixed columns, rotation interval,
  GPU visibility on/off, GPU selection, fan as %, memory as %, language (Korean / English), run at Windows startup,
  automatic updates, shift Start/apps left on right placement
- Settings are stored in `HKCU\Software\TaskbarSysMon` and applied within about one second.
  Use `native\set-settings.ps1` to change them from the command line.

## Notes

- Windows 10/11 x64 only.
  - On Windows 10 the capsule is placed in the free gap between the classic taskbar app buttons and
    the News and interests button / system tray; the Windows 11 XAML margin adjustment is not used.
- **GPU**: supports NVIDIA NVML, AMD ADL, and Intel IGCL. The corresponding vendor graphics driver must
  be installed; vendor DLLs are not bundled. GPU memory usage comes from NVML on NVIDIA and from
  Windows GPU Adapter Memory counters (PDH) on other GPUs. When the vendor API is unavailable, usage falls
  back to Windows GPU Engine counters (PDH), and the GPU row is hidden if no metrics are available at all.
- **CPU**: CPU temperature and package power are read natively on both AMD Ryzen (SMN/RAPL) and
  Intel Core (MSR/RAPL). CPU fan RPM is read from Nuvoton NCT679x / ITE IT87xx / Fintek F718xx Super I/O boards and ThinkPad EC; if no fan
  sensor is available, the fan item is automatically removed from the display
  - Laptop fan providers implemented: ThinkPad EC, Lenovo Legion WMI, ASUS ATKACPI WMI, Dell SMM, and HP Omen/Victus EC.
  - MSI EC, Acer WMI, Razer HID, and Clevo/TongFang EC are currently unsupported pending model-specific EC maps/protocol verification; they are not implemented by guessing. See [`docs/hardware-support.md`](docs/hardware-support.md) and [`service/README.md`](service/README.md) for details.
  (see [`service/README.md`](service/README.md)). Core Temp is neither installed nor required.
- If PawnIO is not installed, the installer and portable package automatically run the bundled official
  `PawnIO_setup.exe` 2.2.0.
- Right-placement room making uses the official Microsoft `Taskbar.pdb` symbol file.
  See **About Taskbar.pdb** below for the download source, cache location, privacy details, and fallback behavior.
- The capsule itself is click-through; Settings, About, and Exit are provided through the tray icon.

## About Taskbar.pdb (Microsoft symbol file)

- `Taskbar.pdb` is the **official Microsoft debug symbol (Program Database)** file for the Windows taskbar DLL (`C:\Windows\System32\taskbar.dll`). It is not executable code or a driver.
- It is used only for right-placement room making: locating internal taskbar XAML elements (`TaskbarFrameRepeater`, `TaskbarHost`, etc.) so the Start/search/app list can be shifted left by the required amount.
- On first run, or after a Windows Update changes `taskbar.dll`, the matching `Taskbar.pdb` is downloaded from the Microsoft public symbol server (`https://msdl.microsoft.com/download/symbols/...`) and cached at `%LOCALAPPDATA%\TaskbarSysMon\symbols\<GUID>\Taskbar.pdb` (about 7–8 MB).
- The download request contains only the symbol name/GUID/age read from the local `taskbar.dll`. No user name, account path, PC name, usage history, or other telemetry is sent.
- The symbol file is never executed as code; it is only read to resolve internal XAML element locations for the room-making margin adjustment.
- If the download is blocked or the symbols cannot be resolved, **only the room-making feature is skipped.** The capsule still works: it appears on the right when there is enough free space, otherwise on the left. Deleting the cached file simply triggers a re-download when needed.

## License

- `native/`, `service/`: MIT
- `service/modules/AMDFamily17.bin`, `IntelMSR.bin`, `LpcIO.bin`, `LpcThinkpadEC.bin`, `LpcACPIEC.bin`, `DellSMM.bin`: PawnIO.Modules (LGPL-2.1-or-later, `service/modules/COPYING` included)
- PawnIO driver: GPL-2.0 (official `PawnIO_setup.exe` 2.2.0 bundled in the installer and portable package; source: <https://github.com/namazso/PawnIO>, <https://github.com/namazso/PawnIO.Setup>)
- Intel IGCL header declarations: Intel Software License Agreement (`native/widget/third_party/igcl/License.txt`)
