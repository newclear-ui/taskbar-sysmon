# Taskbar SysMon (taskbar-sysmon)

Windows 11 작업표시줄 안에 CPU·GPU 모니터 캡슐을 표시하는 경량 시스템 모니터입니다.
같은 기능을 구현한 두 가지 버전이 있습니다.

| 버전 | 방식 | 위치 | 현재 상태 |
|---|---|---|---|
| **v1** | **Windhawk 모드** — Windhawk "mods as tools" 패턴(격리된 `explorer.exe -tool-mod` 도우미 프로세스) | [`windhawk/`](windhawk/README.md) | 보존 (파일·설정 유지, 현재 비활성화) |
| **v2** | **네이티브** — 자체 에이전트가 explorer.exe에 bootstrap DLL을 주입, 위젯 DLL이 explorer 프로세스 안에서 표시 + 트레이 아이콘·설정·About | [`native/`](native/README.md) | **현재 설치·실행 중** |

두 버전 모두 같은 DWM 밴드(`ZBID_IMMERSIVE_NOTIFICATION`)에 레이어드 창을 만들어
Start 버튼·작업표시줄 아이콘·트레이와 겹치지 않으면서 작업표시줄 일체형으로 표시하고,
센서는 공통으로 [PawnIO 센서 서비스](service/README.md)를 사용합니다.

## 현재 상태 — v2 네이티브 (동작 확인)

- 네이티브 소스: [`native/`](native/README.md) (`native/install-v2.ps1`, `native/restore-v1.ps1`, `native/set-settings.ps1`)
- PawnIO 센서 서비스: [`service/`](service/README.md) (`service/install-service.ps1`)
- 요구 사항: Windows 11 x64 + [PawnIO](https://pawnio.eu/) (서비스 설치 스크립트가 자동 설치)
- 설치 위치: `C:\Program Files\TaskbarSysMon\v2\` + 로그온 시 `HKCU\...\Run`으로 에이전트 자동 시작
- 설정: 트레이 아이콘 우클릭 → `설정...` / `About...` 또는 `HKCU\Software\TaskbarSysMon` (`native\set-settings.ps1`, 1초 내 즉시 반영)

실제 실행 화면 (v2 네이티브, 2560×1440 125%):

왼쪽 배치 — 날씨·위젯 영역과 시작 버튼 사이 (5열 전체):

![native v2 left](docs/screenshots/native-v2-left.png)

오른쪽 배치 — 앱 아이콘 그룹과 시스템 트레이 사이 (좁은 슬롯에 맞춰 접기·회전):

![native v2 right](docs/screenshots/native-v2-right.png)

오른쪽 배치 — 앱 아이콘 그룹과 시스템 트레이 사이 (R-5600G, 공간이 충분해 가운데 정렬 유지):

![native v2 right 5600g](docs/screenshots/native-v2-right-5600g.png)

오른쪽 배치 — 앱이 많아 공간이 부족하면 시작·실행 앱 목록만 필요한 만큼 왼쪽으로 이동하고 트레이·날씨는 유지 (R-5800X3D):

![native v2 right shifted](docs/screenshots/native-v2-right-shifted.png)

R-5600G (ASRock B550M Phantom Gaming 4 + Ryzen 5 5600G, iGPU 전용) 설치·검증 화면 — NVIDIA GPU가 없어
GPU 행을 자동 숨기고 CPU 행만 표시:

![native v2 5600g](docs/screenshots/native-v2-5600g.png)

트레이 아이콘(right-click: 설정 / About / 위젯 다시 시작 / 종료, 왼쪽 더블클릭: 설정) — 설정 창과 About 창:

![native v2 settings](docs/screenshots/native-v2-settings.png)

![native v2 about](docs/screenshots/native-v2-about.png)

### v2 구조

- `TaskbarSysMonV2Agent.exe` (사용자 세션 감시자 + 트레이 UI): `Shell_TrayWnd`를 소유한 `explorer.exe`를 찾아
  `TaskbarSysMonV2Bootstrap.dll`을 주입(`CreateRemoteThread` + `LoadLibraryW`). explorer 재시작 시 자동 재주입.
  트레이 아이콘에서 설정 창·About 창·위젯 다시 시작·종료 제공.
- `TaskbarSysMonV2Bootstrap.dll` (explorer 내 로더): 같은 폴더의 `TaskbarSysMonV2Widget.dll`을 로드하고
  업데이트(`.new` + reload) 시 explorer 재시작 없이 위젯만 재시작.
- `TaskbarSysMonV2Widget.dll` (explorer 내 위젯): v1 Windhawk 모드의 렌더러·센서·앵커 로직을 그대로 포팅.
  `CreateWindowInBand(ZBID_IMMERSIVE_NOTIFICATION)`로 작업표시줄 밴드에 레이어드 창 생성.
  작업표시줄 우클릭 메뉴 등으로 UIA 탐색이 일시적으로 실패해도 마지막 정상 좌표를 캐시해
  MS 날씨·위젯 영역을 침범하지 않음.
- 상세·빌드·전환 방법: [`native/README.md`](native/README.md)

v1으로 되돌리기 / v2로 다시 전환 (관리자 PowerShell):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\native\restore-v1.ps1   # v2 중지 + v1 Windhawk 모드 재활성화
powershell -NoProfile -ExecutionPolicy Bypass -File .\native\install-v2.ps1   # v1 비활성화 + v2 시작
```

## v1 — Windhawk 모드 (보존)

- Windhawk 모드 소스: [`windhawk/taskbar-sysmon.wh.cpp`](windhawk/taskbar-sysmon.wh.cpp)
- 설치 방법: [`windhawk/README.md`](windhawk/README.md) (관리자 권한, Windhawk 1.7.x)
- 설정: Windhawk 모드 설정(레지스트리 `HKLM\SOFTWARE\Windhawk\Engine\Mods\taskbar-sysmon\Settings`)
- 현재는 v2와 중복 표시를 막기 위해 Windhawk 모드 `Disabled=1` 상태이며, 소스·설정·설치본은 그대로 보존됩니다.

실제 실행 화면 (v1 Windhawk 모드, 2560×1440 125%):

왼쪽 배치:

![windhawk left](docs/screenshots/windhawk-left.png)

오른쪽 배치 설정이지만 작업표시줄에 아이콘이 많아 오른쪽 슬롯이 좁은 경우 — 겹치지 않도록 왼쪽 슬롯으로 자동 폴백:

![windhawk right](docs/screenshots/windhawk-right.png)

## 구현된 기능 (v1·v2 공통)

- **작업표시줄 몰입 밴드 표시** — `CreateWindowInBand(ZBID_IMMERSIVE_NOTIFICATION)`. Start 버튼을 눌러도 사라지지 않음 (실기 확인)
- **좌 / 우 선택 배치** — 왼쪽 = 날씨·위젯 영역 오른쪽 ~ 시작 버튼 왼쪽 / 오른쪽 = 앱 아이콘 그룹 ~ 트레이
- **자동 축소·겹침 방지** — 슬롯이 좁으면 최대 50%까지 균등 축소, 날씨·시작 버튼·앱 아이콘·트레이와 겹치지 않음
- **1줄 / 2줄**, **표시 항목 on/off** (온도·사용률·클럭·전력·팬, 최소 1개)
- **항목 순서 설정** — `itemOrder` (기본 `temp,load,clock,power,fan`), 우선순위 왼쪽→오른쪽
- **좁아지면 접기 + 회전** — 슬롯이 좁으면 후순위 항목들을 하나의 회전 셀로 합쳐 `rotateSeconds`마다 순환.
  `minVisible`(기본 2)개 열은 항상 고정 표시
- **공간 절약 + 작업표시줄 일체형 스타일** — 배경·테두리 없이 작업표시줄 표면에 직접 표시(다크/라이트 테마 자동),
  실제 글자 폭 기준 열 폭(온도 38·사용률 30·클럭 52·전력 40·팬 36/58), 2줄 5열 논리 273×44px
- **오른쪽 배치 실제 아이콘 경계 감지** — UIA로 마지막 앱 아이콘을 측정하고, 공간이 없으면 왼쪽 슬롯으로 폴백(겹침 방지)
- **날씨·위젯 영역 보호** — UIA 탐색이 우클릭 메뉴 등으로 일시적으로 실패해도 마지막 정상 좌표를 캐시하고,
  탐색 전에도 날씨 영역을 비워 두어 캡슐이 왼쪽 끝으로 튀어 MS 날씨 위젯을 침범하지 않음 (v2)
- **트레이 아이콘 + 설정 창 + About 창** — 설정(배치·줄 수·항목 on/off·우선순위·최소 고정 열·회전 간격·GPU 인덱스·자동 실행·
  오른쪽 배치 시 시작/앱 목록 왼쪽 이동), About(버전·구성 요소·라이선스·GitHub), 위젯 다시 시작, 종료 (v2)
- **오른쪽 배치 공간 확보** — 오른쪽 배치 시 작업표시줄 XAML의 앱 목록 오른쪽 여백을 필요한 만큼 늘려
  가운데 정렬된 시작·검색·실행 앱 목록만 왼쪽으로 이동(트레이·날씨는 유지)하고, 앱 목록과 트레이 사이
  오른쪽 공간에 캡슐을 겹침 없이 배치. 왼쪽 배치로 바꾸면 여백 복원 (v2, 설정에서 on/off)
- **다이내믹 색상** — 온도(TjMax·GPU 한계 대비), 사용률, 전력(한계 대비) 민트→앰버→오렌지→레드. 클럭·팬 중립
- **다중 GPU** — DXGI + NVML 목록, `gpuIndex` 설정으로 표시할 GPU 1개 선택 (선택 GPU만 폴링, 2개 이상이면 `GPU1`/`GPU2`)
- **클릭 통과** — 작업표시줄 클릭을 방해하지 않음
- **센서**
  - **CPU 온도·패키지 전력·팬 RPM** — `TaskbarSysMonSvc`(관리자 서비스) + **PawnIO**:
    `AMDFamily17`(SMN 온도, RAPL 전력), `LpcIO`(Nuvoton NCT679x 팬 tach, 슬롯 0/1 자동 탐색) → 공유 메모리로 위젯에 전달.
    **Core Temp 없이도 동작** (Core Temp는 보조 폴백으로만 사용).
    검증: 5800X3D(MSI X570, 슬롯 1 NCT6797D, TjMax 90°C) / 5600G(ASRock B550M, 슬롯 0 NCT6796DR, TjMax 95°C)
  - CPU 사용률(`GetSystemTimes`), CPU 클럭(Windows 성능 카운터 `% Processor Performance` 우선 → 실제 부스트/클럭 변화 반영.
    Core Temp는 프로세스가 실행 중일 때만 폴백으로 사용하며, 종료 시 남는 공유 메모리 고정값은 무시)
  - GPU(NVIDIA NVML) 온도·사용률·클럭·전력·팬%. NVIDIA 등 지표가 없는 GPU(AMD/Intel iGPU)뿐이면 GPU 행 자동 숨김
- **저부하** — 1초 주기, 값 변경 시에만 다시 그림, 외부 프로세스 호출 없음

## 제한 / 다음 단계

- 아직 작업표시줄 **XAML 레이아웃 항목**이 아니라 같은 DWM 밴드의 창 — 아이콘이 극단적으로 많아지면 캡슐이 작아짐(겹치지는 않음)
- CPU 온도·전력·팬은 AMD Ryzen + Nuvoton NCT679x Super I/O 기준 구현 (Intel CPU·노트북 EC는 미지원 → Core Temp/`—` 폴백)
- AMD/Intel GPU 센서 `—` (ADL/IGCL 백엔드 미구현). NVIDIA GPU가 없는 시스템(iGPU 전용)에서는 GPU 행을 자동 숨김
- 캡슐 자체 우클릭 메뉴 없음(클릭 통과). 설정·About·종료는 v2 트레이 아이콘에서, v1은 Windhawk 모드 설정/레지스트리에서 변경
- Windhawk / Windows 업데이트에 따라 `CreateWindowInBand` 동작이 바뀔 수 있음
- 작업표시줄 XAML 여백 조정은 빌드 26300에서 검증 — 첫 실행/Windows 업데이트 후 Microsoft 기호 서버에서 `Taskbar.pdb`를 받아 `%LOCALAPPDATA%\TaskbarSysMon\symbols`에 캐시(사용자 데이터 전송 없음). 기호를 못 구하면 공간 충분 시 오른쪽/부족 시 왼쪽 폴백으로 동작
- v2는 같은 사용자 세션의 explorer.exe에 DLL을 주입하므로 일부 보안 정책 환경에서는 차단될 수 있음

## 이전 구현 (레거시)

초기 단독 실행 Win32 앱(오버레이 창)은 `src/`에 보관되어 있습니다.
Start 버튼 클릭 시 z-order 문제와 작업표시줄 아이콘과의 겹침 한계 때문에 v1(Windhawk 모드)로 전환했고,
이후 자체 주입 방식의 v2(네이티브)를 추가했습니다.
(레거시 앱은 현재 실행하지 않음)

## 디자인 문서

- 목업 v0.6: [`docs/mockup/taskbar-sysmon-draft-v0.6.png`](docs/mockup/taskbar-sysmon-draft-v0.6.png) ([HTML](docs/mockup/taskbar-sysmon-draft-v0.6.html))
- 설계 메모: [`docs/design-notes.md`](docs/design-notes.md)
- v1 Windhawk 구현 메모: [`windhawk/README.md`](windhawk/README.md)
- v2 네이티브 구현 메모: [`native/README.md`](native/README.md)

## License

- Windhawk 모드(`windhawk/`), v2 네이티브(`native/`), PawnIO 센서 서비스(`service/`): MIT
- `service/modules/AMDFamily17.bin`, `LpcIO.bin`: PawnIO.Modules (LGPL-2.1-or-later, `service/modules/COPYING` 포함)
- PawnIO 드라이버: GPL-2.0 (공식 설치본을 스크립트가 내려받아 설치, 저장소에 미포함)
- 레거시 `src/`: 미정
