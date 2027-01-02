[한국어](#한국어) | [English](#english)

# 한국어

## Taskbar SysMon

Windows 11/10 작업표시줄 안에 CPU·GPU 상태를 표시하는 경량 시스템 모니터입니다.
작업표시줄 표면에 직접 표시되며, 트레이 아이콘에서 설정·소개·종료를 관리합니다.

### 다운로드

[GitHub Releases](https://github.com/newclear-ui/taskbar-sysmon/releases/latest)에서 내려받을 수 있습니다.

| 파일 | 설명 |
|---|---|
| `TaskbarSysMon-Setup-0.1.7.exe` | 설치 프로그램. 설치 경로를 변경할 수 있고 시작 메뉴·제거 항목을 등록합니다. 공식 `PawnIO_setup.exe` 2.2.0과 라이선스가 포함되어 필요 시 자동 설치됩니다. |
| `TaskbarSysMon-Portable-0.1.7.zip` | 포터블. 압축을 풀고 `TaskbarSysMonV2Agent.exe`를 실행합니다. CPU 센서는 `Install-Sensors.cmd`(관리자)로 사용합니다. PawnIO 포함. |

- Visual C++ 재배포 패키지는 필요하지 않습니다. (런타임 정적 링크)
- GPU 센서는 설치된 제조사 그래픽 드라이버의 API를 사용합니다.
  - NVIDIA: <https://www.nvidia.com/drivers/>
  - AMD: <https://www.amd.com/en/support>
  - Intel: <https://www.intel.com/content/www/us/en/download-center/home.html>
- CPU 센서(온도·전력·팬)에는 PawnIO가 필요하며 설치 프로그램/포터블에 포함되어 있습니다: <https://github.com/namazso/PawnIO.Setup>

### 주요 기능

- **작업표시줄 일체형 표시** — 배경·테두리 없이 작업표시줄 표면에 직접 표시, 클릭 통과
- **왼쪽 / 오른쪽 배치** — 왼쪽은 날씨·위젯 영역과 시작 버튼 사이, 오른쪽은 앱 아이콘 그룹과 시스템 트레이 사이
  - 오른쪽 공간이 부족하면 시작·검색·실행 앱 목록만 필요한 만큼 왼쪽으로 이동해 공간을 확보 (트레이·날씨는 제자리)
- **1줄 / 2줄**, **표시 항목 on/off** (온도·사용률·클럭·전력·팬·메모리), **항목 순서 설정**
- **메모리 사용량** — CPU 행은 시스템 RAM 사용량, GPU 행은 GPU 메모리 사용량을 GB 단위로 표시
- **팬 속도 % 표시 / 메모리 사용량 % 표시** — 설정의 `표시 옵션`에서 켜면 팬은 `%`, 메모리는 사용률 `%`로 표시
  - `fanPercent` / `memPercent` (기본 0). CPU 팬 RPM 소스는 3000 RPM을 100%로 환산한 참고값이며, GPU 팬은 드라이버가 제공하는 %를 그대로 사용
  - 팬·메모리 값 앞에는 각각 팬(사각 팬) 아이콘과 작은 RAM 모듈 아이콘을 표시해 `%` 항목이 여러 개여도 구분됩니다
  - `팬·메모리 아이콘 표시`(`metricIcons`, 기본 1)로 아이콘 표시를 켜고 끌 수 있으며, 아이콘은 CPU/GPU 행에서 같은 열에 맞춰지고 값 바로 옆에 붙습니다
- **좁은 슬롯 자동 접기 + 회전** — 후순위 항목을 하나의 회전 셀로 합쳐 일정 간격마다 순환, 최소 고정 열 유지
- **다이내믹 색상** — 온도·사용률·전력 수준에 따라 색상 변화
- **CPU / GPU 표시 선택** — CPU는 항상 표시, GPU는 설정에서 표시를 켜거나 끌 수 있음 (`showGpu`)
- **다중 GPU** — 표시할 GPU 선택 (`gpuIndex`)
- **트레이 아이콘** — 설정 창, 소개 창, 위젯 다시 시작, 종료
- **언어** — 한국어 / English (설정 창, 소개 창, 트레이 메뉴)
- **센서**
  - CPU 온도·패키지 전력·팬 RPM: 관리자 센서 서비스 + PawnIO — AMD Ryzen(SMN/RAPL) / Intel Core(MSR/RAPL) 네이티브 지원 (Core Temp 불필요)
  - CPU 사용률·클럭: Windows 성능 카운터
  - CPU 시스템 메모리 사용량: Windows 물리 메모리 사용량 (`GlobalMemoryStatusEx`)
  - GPU 온도·사용률·클럭·전력·팬: NVIDIA NVML / AMD ADL / Intel IGCL
  - GPU 메모리 사용량: NVIDIA는 NVML, AMD/Intel 등은 Windows GPU Adapter Memory 카운터(PDH, Dedicated+Shared)
  - 벤더 API가 값을 주지 않는 AMD/Intel GPU는 Windows GPU Engine 사용률(PDH)로 사용률 표시
  - 지원 GPU가 없거나 값이 없으면 GPU 행을 자동으로 숨김
  - 팬 속도를 읽을 수 없는 PC(노트북 EC 등)에서는 팬 항목을 표시에서 자동으로 숨김
- **저부하** — 1초 주기 갱신, 값 변경 시에만 다시 그림
- **전체 화면 앱 자동 숨김** — 게임·영상 플레이어(팟플레이어 등)가 작업표시줄 모니터를 전체 화면으로 덮으면 오버레이와 플러그인을 자동으로 숨기고, 일반 화면으로 돌아오면 다시 표시합니다.
- **로그 보기** — 설정 창에서 로그 폴더를 열고 최근 로그 파일 선택. 파일당 256KB 제한, 사용자 경로 미기록, 포터블은 실행 폴더의 `logs`에 저장
- **피드백** — 트레이 우클릭 → `로그 보내기...`: 설명을 입력하면 로그 파일을 만들고, `이메일로 보내기`(newclear@gmail.com) 또는 설명·환경이 미리 채워진 `GitHub로 보내기` 이슈 페이지를 엽니다. 사용자 이메일 입력은 필요 없으며(GitHub 계정 사용), 로그 파일은 로컬에만 생성되어 보내기 전에 직접 첨부합니다.
- **자동 업데이트** — 기본 꺼짐. 켜면 GitHub 최신 릴리스를 주기적으로 확인하고 설치본을 내려받아 SHA-256 검증 후 실행 (UAC 승인 필요). 포터블은 확인만 하고 수동 설치 안내. 설정 → `업데이트` 탭에서 on/off 및 `지금 확인` (`autoUpdate`, 기본 0)
- **플러그인** — 외부 상주 프로세스 플러그인을 작업표시줄의 다른 위치(`left`, `right`, `main-left`, `main-right`, `custom`)에 배치. 기본 예제 `Disk`·무선 마우스 배터리·Disk I/O·Network I/O 플러그인 포함. 설정 → `플러그인` 탭에서 플러그인별 표시 이름·컴팩트·2줄 표시·위치(`anchor`/`x`)와 표시할 항목(디스크/네트워크 어댑터 선택) 변경 가능. 사용·작성법·사용자 제작 플러그인 제출: [`docs/plugins.md`](docs/plugins.md)
- **설정 섹션** — 설정 창을 `표시` / `플러그인` / `업데이트` 탭으로 분리

### 플러그인

작업표시줄에 외부 플러그인을 추가하고 이름·크기·위치를 설정할 수 있습니다. 전체 플러그인을 스크린샷과 함께 한눈에 보려면 **[플러그인 갤러리](docs/plugin-gallery.md)**를 확인하세요.

| 링크 | 설명 |
|---|---|
| [플러그인 사용·작성 설명서](docs/plugins.md) | 설치, 프로토콜, 아이콘·톤, 설정·배치, 예제 |
| [마우스 배터리 예제 소스](native/plugins/mouse_battery_plugin.cpp) · [설정](native/plugins/mouse.ini) | Attack Shark X11 / VXE R1 Pro Max 실제 HID 배터리 읽기 예제 |
| [Disk I/O 예제 소스](native/plugins/disk_io_plugin.cpp) · [설정](native/plugins/disk_io.ini) | 선택한 디스크의 읽기/쓰기 속도 (기본 2줄: 위 쓰기, 아래 읽기) |
| [Network I/O 예제 소스](native/plugins/network_io_plugin.cpp) · [설정](native/plugins/network_io.ini) | LAN/Wi-Fi 어댑터 선택, 업로드/다운로드 속도 (기본 2줄: 위 업로드, 아래 다운로드) |
| [Disk 예제 소스](native/plugins/sample_plugin.cpp) · [설정](native/plugins/disk.ini) | 최소 C++ 플러그인 예제 (드라이브 사용률) |
| [사용자 제작 플러그인 안내](community-plugins/README.md) | 제출 방법, 체크리스트, 폴더 규칙 |
| [플러그인 제출하기](https://github.com/newclear-ui/taskbar-sysmon/issues/new?template=plugin-submission.yml) | GitHub Issue로 소스·설정을 첨부해 제출 |

### 스크린샷

왼쪽 배치:

![왼쪽 배치](docs/screenshots/native-v2-left.png)

오른쪽 배치 (공간이 충분한 경우):

![오른쪽 배치](docs/screenshots/native-v2-right-space.png)

오른쪽 배치 (공간 확보를 위해 시작·앱 목록을 왼쪽으로 이동):

![오른쪽 배치 - 공간 확보](docs/screenshots/native-v2-right-shifted.png)

설정 창과 소개 창:

![설정 창](docs/screenshots/native-v2-settings.png)

![소개 창](docs/screenshots/native-v2-about.png)

Windows 10 (VM, 1920×1080):

![Windows 10 작업표시줄](docs/screenshots/win10-test-1920.png)

### 소스에서 빌드·설치

요구 사항: Windows 10/11 x64, 관리자 권한.

```powershell
# 1) 빌드 (일반 권한)
cmake -S native -B native\build -A x64
cmake --build native\build --config Release

# 2) PawnIO 센서 서비스 설치 (관리자 PowerShell)
powershell -NoProfile -ExecutionPolicy Bypass -File .\service\install-service.ps1

# 3) v2 설치 (관리자 PowerShell)
powershell -NoProfile -ExecutionPolicy Bypass -File .\native\install-v2.ps1
```

`native\install-v2.ps1`은 `C:\Program Files\TaskbarSysMon\v2\`에 파일을 복사하고,
`HKCU\...\Run` 자동 시작 등록과 에이전트 실행까지 처리합니다.

릴리스 패키지(설치 프로그램·포터블)는 Inno Setup 6로 빌드합니다:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\installer\package.ps1
```

### 사용

- **트레이 아이콘 우클릭**: `설정...`, `업데이트 확인...`, `로그 보내기...`, `소개...`, `위젯 다시 시작`, `종료`
- **트레이 아이콘 왼쪽 더블클릭**: 설정 창
- **설정 탭**: `표시`(배치, 줄 수, 표시 항목, 우선순위, GPU, 표시 옵션), `플러그인`(감지 목록, 폴더 열기, 새로고침, 사용 설명서, 커뮤니티), `업데이트`(현재 버전, 자동 업데이트, 지금 확인)
- **설정 항목**: 배치, 줄 수, 표시 항목(메모리 포함), 우선순위, 최소 고정 열, 회전 간격, GPU 표시 on/off, GPU 선택(시스템 GPU 이름),
  팬 속도 % 표시, 메모리 사용량 % 표시,
  언어 (한국어 / English), Windows 시작 시 자동 실행, 자동 업데이트, 오른쪽 배치 시 시작·앱 목록 왼쪽 이동
- 설정은 `HKCU\Software\TaskbarSysMon`에 저장되며 1초 내 반영됩니다.
  명령줄로 변경하려면 `native\set-settings.ps1`을 사용합니다.

### 참고

- Windows 10/11 x64 기준입니다.
  - Windows 10에서는 클래식 작업표시줄의 앱 버튼과 뉴스/관심사·트레이 사이 빈 공간에 표시되며,
    Windows 11 전용 XAML 여백 조정은 사용하지 않습니다.
- **GPU**: NVIDIA NVML, AMD ADL, Intel IGCL을 지원합니다. 해당 제조사 그래픽 드라이버가 설치되어
  있어야 하며, 드라이버 DLL은 배포본에 포함되지 않습니다. GPU 메모리 사용량은 NVIDIA NVML의
  메모리 정보, 그 외에는 Windows GPU Adapter Memory 카운터(PDH)를 사용합니다.
  벤더 API가 없는 경우 Windows GPU Engine 카운터로 사용률만 표시하며, 값이 전혀 없으면 GPU 행을 숨깁니다.
- **CPU**: CPU 온도·전력을 AMD Ryzen(SMN/RAPL)과 Intel Core(MSR/RAPL)에서 네이티브로 읽습니다.
  팬 RPM은 Nuvoton NCT679x / ITE IT87xx / Fintek F718xx 계열 Super I/O와 ThinkPad EC에서 읽으며, 읽을 수 없는 PC에서는 팬 항목이 표시에서 자동으로
  제외됩니다. Core Temp는 설치하거나 사용하지 않습니다.
  - 노트북 팬은 ThinkPad EC, Lenovo Legion WMI, ASUS ATKACPI WMI, Dell SMM, HP Omen/Victus EC까지 지원합니다.
  - MSI EC, Acer WMI, Razer HID, Clevo/TongFang EC는 모델별 EC 맵·프로토콜 검증이 필요해 현재 지원 보류 중이며, 추측 구현하지 않습니다. 자세한 내용은 [`docs/hardware-support.md`](docs/hardware-support.md)와 [`service/README.md`](service/README.md)를 참고하세요.
  지원 환경은 [`service/README.md`](service/README.md)를 참고하세요.
- PawnIO가 설치되어 있지 않으면 설치 프로그램/포터블에 포함된 공식 `PawnIO_setup.exe` 2.2.0을
  자동 실행합니다.
- 오른쪽 배치의 공간 확보에는 Microsoft 공식 `Taskbar.pdb` 기호 파일이 사용됩니다.
  다운로드·저장 위치·개인정보 처리와 실패 시 동작은 아래 **Taskbar.pdb 안내**를 참고하세요.
- 캡슐 자체는 클릭 통과이며, 설정·소개·종료는 트레이 아이콘에서 제공합니다.

### Taskbar.pdb 안내 (Microsoft 기호 파일)

- `Taskbar.pdb`는 Windows 작업표시줄 DLL(`C:\Windows\System32\taskbar.dll`)의 **Microsoft 공식 디버그 심볼(Program Database)** 파일이며, 실행 코드나 드라이버가 아닙니다.
- 오른쪽 배치에서 시작·검색·앱 목록을 필요한 만큼 왼쪽으로 이동해 공간을 확보할 때, 작업표시줄 내부 XAML 요소(`TaskbarFrameRepeater`, `TaskbarHost` 등)의 클래스·함수 위치를 정확히 찾기 위해 사용합니다.
- 첫 실행 또는 Windows 업데이트로 `taskbar.dll` 버전이 바뀌면 Microsoft 공개 기호 서버(`https://msdl.microsoft.com/download/symbols/...`)에서 해당 버전의 `Taskbar.pdb`만 내려받아 `%LOCALAPPDATA%\TaskbarSysMon\symbols\<GUID>\Taskbar.pdb`에 캐시합니다(파일 크기 약 7~8MB).
- 다운로드 요청에는 로컬 `taskbar.dll`에서 읽은 심볼 이름/GUID/age만 포함됩니다. 사용자 이름, 계정 경로, PC 이름, 사용 기록 등은 전송하지 않으며 별도 텔레메트리도 없습니다.
- 심볼 파일은 코드로 실행되지 않습니다. 이 파일로 하는 일은 Windows 작업표시줄 내부 XAML의 여백을 조정하는 공간 확보 기능뿐입니다.
- 다운로드가 차단되거나 심볼을 찾지 못하면 **공간 확보 기능만 건너뜁니다.** 캡슐은 정상 동작하며, 오른쪽 공간이 충분하면 오른쪽, 부족하면 왼쪽에 표시됩니다. 캐시 파일을 삭제해도 다음에 필요할 때 다시 받습니다.

### License

- `native/`, `service/`: MIT
- `service/modules/AMDFamily17.bin`, `IntelMSR.bin`, `LpcIO.bin`, `LpcThinkpadEC.bin`, `LpcACPIEC.bin`, `DellSMM.bin`: PawnIO.Modules (LGPL-2.1-or-later, `service/modules/COPYING` 포함)
- PawnIO 드라이버: GPL-2.0 (공식 `PawnIO_setup.exe` 2.2.0을 설치 프로그램·포터블에 포함, 소스: <https://github.com/namazso/PawnIO>, <https://github.com/namazso/PawnIO.Setup>)
- Intel IGCL 헤더 선언: Intel Software License Agreement (`native/widget/third_party/igcl/License.txt`)

---

# English

## Taskbar SysMon

A lightweight system monitor that shows CPU/GPU status inside the Windows 11/10 taskbar.
It is drawn directly on the taskbar surface, with a tray icon for Settings, About, and Exit.

### Download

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

### Features

- **Taskbar-integrated display** — drawn directly on the taskbar surface without background or border; click-through
- **Left / right placement** — left sits between the weather/widgets area and the Start button; right sits between the app icon group and the system tray
  - If there is not enough room on the right, only Start/Search/running app icons shift left by the needed amount (tray and weather stay in place)
- **1 / 2 lines**, **item on/off** (temp, usage, clock, power, fan, memory), **item order**
- **Memory usage** — CPU row shows system RAM usage, GPU row shows GPU memory usage in GB
- **Auto-collapse + rotation in narrow slots** — lower-priority items merge into one rotating cell with a configurable minimum number of fixed columns
- **Dynamic colors** — colors change with temperature, usage, and power levels
- **CPU / GPU visibility** — CPU is always shown; GPU can be turned on or off in Settings (`showGpu`)
- **Multi-GPU** — select which GPU to display (`gpuIndex`)
- **Tray icon** — Settings window, About window, restart widget, exit
- **Language** — Korean / English (Settings window, About window, tray menu)
- **Sensors**
  - CPU temperature, package power, fan RPM: elevated sensor service + PawnIO (no Core Temp required)
  - CPU usage and clock: Windows performance counters
  - CPU system memory usage: Windows physical memory usage (`GlobalMemoryStatusEx`)
  - GPU temperature, usage, clock, power, fan: NVIDIA NVML / AMD ADL / Intel IGCL
  - GPU memory usage: NVIDIA via NVML; AMD/Intel via Windows GPU Adapter Memory counters (PDH, Dedicated+Shared)
  - For AMD/Intel GPUs where the vendor API provides no reading, usage falls back to Windows GPU Engine counters (PDH)
  - The GPU row is hidden automatically when no supported GPU/metric is available
  - If fan speed cannot be read on this PC (e.g. laptop EC), the fan item is hidden automatically
- **Low overhead** — updates every second, redraws only when values change
- **Auto-hide in fullscreen** — hides the overlay and plugins when a game or video player (e.g. PotPlayer) covers the taskbar's monitor in fullscreen, and restores them when leaving fullscreen.
- **Feedback** — tray right-click → `Send log...`: enter an optional description; the app creates a local log report, then opens either an email to newclear@gmail.com (`Send via email`) or a GitHub issue page prefilled with your description and environment (`Send via GitHub`). No email address entry is required (GitHub uses your account), and the log file stays local until you attach it.
- **Automatic updates** — off by default. When enabled, periodically checks the latest GitHub release, downloads the installer, verifies SHA-256 and runs it (UAC approval required); portable builds only check and show a manual install hint. Toggle and `Check now` live in Settings → `Update` (`autoUpdate`, default 0)
- **Plugins** — external persistent-process plugins can be placed anywhere on the taskbar (`left`, `right`, `main-left`, `main-right`, `custom`). Includes `Disk`, wireless mouse battery, Disk I/O and Network I/O example plugins. Per-plugin taskbar name, compact size, 2-row layout, position (`anchor`/`x`) and visible items (select disks / network adapters) can be edited in Settings → `Plugins`. Guide, authoring reference and community plugin submissions: [`docs/plugins.md`](docs/plugins.md)
- **Settings sections** — Settings is split into `Display` / `Plugins` / `Update` tabs

### Plugins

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

### Screenshots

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

### Build and install from source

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

### Usage

- **Right-click tray icon**: `Settings...`, `Check for updates...`, `Send log...`, `About...`, `Restart widget`, `Exit`
- **Double-click tray icon**: Settings window
- **Settings tabs**: `Display` (placement, lines, visible items, priority, GPU, display options), `Plugins` (detected list, taskbar name/compact/2 rows/position, item selection, open folder, refresh, guide, gallery, community), `Update` (current version, automatic updates, check now)
- **Settings**: placement, lines, visible items, priority order, min fixed columns, rotation interval,
  GPU visibility on/off, GPU selection, language (Korean / English), run at Windows startup, automatic updates, shift Start/apps left on right placement
- Settings are stored in `HKCU\Software\TaskbarSysMon` and applied within about one second.
  Use `native\set-settings.ps1` to change them from the command line.

### Notes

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

### About Taskbar.pdb (Microsoft symbol file)

- `Taskbar.pdb` is the **official Microsoft debug symbol (Program Database)** file for the Windows taskbar DLL (`C:\Windows\System32\taskbar.dll`). It is not executable code or a driver.
- It is used only for right-placement room making: locating internal taskbar XAML elements (`TaskbarFrameRepeater`, `TaskbarHost`, etc.) so the Start/search/app list can be shifted left by the required amount.
- On first run, or after a Windows Update changes `taskbar.dll`, the matching `Taskbar.pdb` is downloaded from the Microsoft public symbol server (`https://msdl.microsoft.com/download/symbols/...`) and cached at `%LOCALAPPDATA%\TaskbarSysMon\symbols\<GUID>\Taskbar.pdb` (about 7–8 MB).
- The download request contains only the symbol name/GUID/age read from the local `taskbar.dll`. No user name, account path, PC name, usage history, or other telemetry is sent.
- The symbol file is never executed as code; it is only read to resolve internal XAML element locations for the room-making margin adjustment.
- If the download is blocked or the symbols cannot be resolved, **only the room-making feature is skipped.** The capsule still works: it appears on the right when there is enough free space, otherwise on the left. Deleting the cached file simply triggers a re-download when needed.

### License

- `native/`, `service/`: MIT
- `service/modules/AMDFamily17.bin`, `IntelMSR.bin`, `LpcIO.bin`, `LpcThinkpadEC.bin`, `LpcACPIEC.bin`, `DellSMM.bin`: PawnIO.Modules (LGPL-2.1-or-later, `service/modules/COPYING` included)
- PawnIO driver: GPL-2.0 (official `PawnIO_setup.exe` 2.2.0 bundled in the installer and portable package; source: <https://github.com/namazso/PawnIO>, <https://github.com/namazso/PawnIO.Setup>)
- Intel IGCL header declarations: Intel Software License Agreement (`native/widget/third_party/igcl/License.txt`)
