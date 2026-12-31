Taskbar SysMon Portable 0.1.6b
=============================

Extract this folder anywhere and run TaskbarSysMonV2Agent.exe.

- Tray icon: double-click for Settings, right-click for Settings / About / Restart widget / Exit.
- The capsule appears in the Windows 10/11 taskbar (click-through).
- GPU: temperature, usage, clock, power and fan are read from the installed graphics driver API:
  NVIDIA (NVML), AMD (ADL) or Intel (IGCL). Vendor drivers/DLLs are not bundled. If the vendor API
  provides no reading, Windows GPU Engine counters provide usage as a fallback.
- CPU temperature, package power and CPU fan RPM need the sensor service (administrator;
  native AMD Ryzen SMN/RAPL and Intel Core MSR/RAPL, no Core Temp required):
  run Install-Sensors.cmd (accept UAC). It uses the bundled official PawnIO_setup.exe
  (PawnIO 2.2.0, redist folder) if PawnIO is missing and registers TaskbarSysMonSvc
  pointing to this folder. Keep this folder at the same path while the service is
  registered. Run Uninstall-Sensors.cmd to remove the service.
  PawnIO: https://github.com/namazso/PawnIO.Setup
- The Visual C++ Redistributable is not required (runtime is statically linked).
- Autostart is not enabled on startup. To start with Windows, enable "Run at Windows startup"
  in Settings (it registers the path of this extracted folder in HKCU\...\Run).
- If fan speed cannot be read on this PC, the fan item is automatically hidden.
- CPU is always shown; GPU can be turned on or off in Settings ("Show GPU").
- The CPU row shows system memory usage; the GPU row shows GPU memory usage (GB).
- Settings are stored in HKCU\Software\TaskbarSysMon (shared with the installer version).

--------------------------------------------------------------------------------
한국어 안내
--------------------------------------------------------------------------------
압축을 원하는 폴더에 풀고 TaskbarSysMonV2Agent.exe를 실행하면 됩니다.

- 트레이 아이콘: 왼쪽 더블클릭 = 설정, 우클릭 = 설정 / 소개 / 위젯 다시 시작 / 종료
- 캡슐은 Windows 10/11 작업표시줄에 표시되며 클릭을 통과합니다.
- GPU 온도·사용률·클럭·전력·팬은 설치된 그래픽 드라이버 API에서 읽습니다:
  NVIDIA(NVML), AMD(ADL), Intel(IGCL). 벤더 드라이버/DLL은 포함되지 않습니다.
  벤더 API가 값을 주지 않으면 Windows GPU Engine 카운터로 사용률을 표시합니다.
- CPU 온도·패키지 전력·CPU 팬 RPM은 센서 서비스(관리자)가 필요합니다.
  AMD Ryzen(SMN/RAPL)과 Intel Core(MSR/RAPL)를 네이티브로 지원하며 Core Temp는 필요 없습니다.
  Install-Sensors.cmd를 실행해 UAC를 허용하세요. PawnIO가 없으면 redist 폴더에 포함된
  공식 PawnIO_setup.exe(PawnIO 2.2.0)로 자동 설치하고 이 폴더 경로로 TaskbarSysMonSvc
  서비스를 등록합니다. 등록 중에는 폴더를 옮기지 마세요.
  서비스 제거는 Uninstall-Sensors.cmd를 실행합니다.
  PawnIO: https://github.com/namazso/PawnIO.Setup
- Visual C++ 재배포 패키지는 필요하지 않습니다. (런타임 정적 링크)
- 시작 시 자동 실행은 기본적으로 꺼져 있습니다. 설정에서 "Windows 시작 시 자동 실행"을
  켜면 현재 압축을 푼 경로가 HKCU\...\Run에 등록됩니다.
- 팬 속도를 읽을 수 없는 PC에서는 팬 항목이 표시에서 자동으로 제외됩니다.
- CPU는 항상 표시되며, GPU는 설정의 "GPU 표시"에서 켜거나 끌 수 있습니다.
- CPU 행에는 시스템 메모리 사용량, GPU 행에는 GPU 메모리 사용량(GB)을 표시합니다.
- 설정은 HKCU\Software\TaskbarSysMon에 저장됩니다. (설치 버전과 공유)

License
-------
- native/, service/: MIT
- service/modules/AMDFamily17.bin, IntelMSR.bin, LpcIO.bin, LpcThinkpadEC.bin, LpcACPIEC.bin, DellSMM.bin: PawnIO.Modules (LGPL-2.1-or-later, see modules/COPYING)
- PawnIO driver: GPL-2.0 (official PawnIO_setup.exe 2.2.0 bundled in redist\; source https://github.com/namazso/PawnIO)
- License texts are included in the redist\ folder.

