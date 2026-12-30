# Taskbar SysMon (taskbar-sysmon)

Windows 11 작업표시줄 안에 CPU·GPU 모니터 캡슐을 표시하는 경량 시스템 모니터입니다.
같은 기능을 구현한 두 가지 버전이 있습니다.

| 버전 | 방식 | 위치 | 현재 상태 |
|---|---|---|---|
| **v1** | **Windhawk 모드** — Windhawk "mods as tools" 패턴(격리된 `explorer.exe -tool-mod` 도우미 프로세스) | [`windhawk/`](windhawk/README.md) | 보존 (파일·설정 유지, 현재 비활성화) |
| **v2** | **네이티브** — Windhawk 없이 자체 에이전트가 explorer.exe에 bootstrap DLL을 주입, 위젯 DLL이 explorer 프로세스 안에서 표시 | [`native/`](native/README.md) | **현재 설치·실행 중** |

두 버전 모두 같은 DWM 밴드(`ZBID_IMMERSIVE_NOTIFICATION`)에 레이어드 창을 만들어
Start 버튼·작업표시줄 아이콘·트레이와 겹치지 않으면서 작업표시줄 일체형으로 표시하고,
센서는 공통으로 [PawnIO 센서 서비스](service/README.md)를 사용합니다.

## 현재 상태 — v2 네이티브 (동작 확인)

- 네이티브 소스: [`native/`](native/README.md) (`native/install-v2.ps1`, `native/restore-v1.ps1`, `native/set-settings.ps1`)
- PawnIO 센서 서비스: [`service/`](service/README.md) (`service/install-service.ps1`)
- 요구 사항: Windows 11 x64 + [PawnIO](https://pawnio.eu/) (서비스 설치 스크립트가 자동 설치) — **Windhawk 불필요**
- 설치 위치: `C:\Program Files\TaskbarSysMon\v2\` + 로그온 시 `HKCU\...\Run`으로 에이전트 자동 시작
- 설정: `HKCU\Software\TaskbarSysMon` (`native\set-settings.ps1` 또는 레지스트리, 1초 내 즉시 반영)

실제 실행 화면 (v2 네이티브, 2560×1440 125%):

왼쪽 배치 — 날씨·위젯 영역과 시작 버튼 사이 (5열 전체):

![native v2 left](docs/screenshots/native-v2-left.png)

오른쪽 배치 — 앱 아이콘 그룹과 시스템 트레이 사이 (좁은 슬롯에 맞춰 접기·회전):

![native v2 right](docs/screenshots/native-v2-right.png)

### v2 구조 (Windhawk 없음)

- `TaskbarSysMonV2Agent.exe` (사용자 세션 감시자): `Shell_TrayWnd`를 소유한 `explorer.exe`를 찾아
  `TaskbarSysMonV2Bootstrap.dll`을 주입(`CreateRemoteThread` + `LoadLibraryW`). explorer 재시작 시 자동 재주입.
- `TaskbarSysMonV2Bootstrap.dll` (explorer 내 로더): 같은 폴더의 `TaskbarSysMonV2Widget.dll`을 로드하고
  업데이트(`.new` + reload) 시 explorer 재시작 없이 위젯만 재시작.
- `TaskbarSysMonV2Widget.dll` (explorer 내 위젯): v1 Windhawk 모드의 렌더러·센서·앵커 로직을 그대로 포팅.
  `CreateWindowInBand(ZBID_IMMERSIVE_NOTIFICATION)`로 작업표시줄 밴드에 레이어드 창 생성.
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
- **다이내믹 색상** — 온도(TjMax·GPU 한계 대비), 사용률, 전력(한계 대비) 민트→앰버→오렌지→레드. 클럭·팬 중립
- **다중 GPU** — DXGI + NVML 목록, `gpuIndex` 설정으로 표시할 GPU 1개 선택 (선택 GPU만 폴링, 2개 이상이면 `GPU1`/`GPU2`)
- **클릭 통과** — 작업표시줄 클릭을 방해하지 않음
- **센서**
  - **CPU 온도·패키지 전력·팬 RPM** — `TaskbarSysMonSvc`(관리자 서비스) + **PawnIO**:
    `AMDFamily17`(SMN 온도, RAPL 전력), `LpcIO`(Nuvoton NCT6797D 팬 tach) → 공유 메모리로 위젯에 전달.
    **Core Temp 없이도 동작** (Core Temp는 보조 폴백으로만 사용)
  - CPU 사용률(`GetSystemTimes`), CPU 클럭(Core Temp 있으면 실측 주파수, 없으면 PDH)
  - GPU(NVIDIA NVML) 온도·사용률·클럭·전력·팬%
- **저부하** — 1초 주기, 값 변경 시에만 다시 그림, 외부 프로세스 호출 없음

## 제한 / 다음 단계

- 아직 작업표시줄 **XAML 레이아웃 항목**이 아니라 같은 DWM 밴드의 창 — 아이콘이 극단적으로 많아지면 캡슐이 작아짐(겹치지는 않음)
- CPU 온도·전력·팬은 AMD Ryzen + Nuvoton NCT679x Super I/O 기준 구현 (Intel CPU·노트북 EC는 미지원 → Core Temp/`—` 폴백)
- AMD/Intel GPU 센서 `—` (ADL/IGCL 백엔드 미구현)
- 캡슐 우클릭 메뉴 없음(클릭 통과). 설정은 각 버전의 설정 경로(스크립트/레지스트리)에서 변경
- Windhawk / Windows 업데이트에 따라 `CreateWindowInBand` 동작이 바뀔 수 있음
- v2는 같은 사용자 세션의 explorer.exe에 DLL을 주입하므로 일부 보안 정책 환경에서는 차단될 수 있음 (외부 통신 없음)

## 이전 구현 (레거시)

초기 단독 실행 Win32 앱(오버레이 창)은 `src/`에 보관되어 있습니다.
Start 버튼 클릭 시 z-order 문제와 작업표시줄 아이콘과의 겹침 한계 때문에 v1(Windhawk 모드)로 전환했고,
이후 Windhawk 의존성을 없앤 v2(네이티브)를 추가했습니다.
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
