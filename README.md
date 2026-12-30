# Taskbar SysMon (taskbar-sysmon)

Windows 11 작업표시줄 안에 CPU·GPU 모니터 캡슐을 표시하는 경량 시스템 모니터입니다.
현재 주 구현은 **Windhawk 모드**이며, 실제 작업표시줄과 같은 DWM 밴드(`ZBID_IMMERSIVE_NOTIFICATION`)에
격리된 도우미 프로세스로 표시되어 Start 버튼·작업표시줄 z-order 문제를 피합니다.

## 현재 상태 — Windhawk 모드 v0.1.0 (동작 확인)

- Windhawk 모드 소스: [`windhawk/taskbar-sysmon.wh.cpp`](windhawk/taskbar-sysmon.wh.cpp)
- PawnIO 센서 서비스: [`service/`](service/README.md) (`service/install-service.ps1`)
- 설치 방법: [`windhawk/README.md`](windhawk/README.md) · [`service/README.md`](service/README.md)
- 요구 사항: Windows 11 x64 + [Windhawk](https://windhawk.net/) 1.7.x + [PawnIO](https://pawnio.eu/) (서비스 설치 스크립트가 자동 설치)

실제 실행 화면 (Windhawk 모드, 2560×1440 125%):

왼쪽 배치 — 날씨·위젯 영역과 시작 버튼 사이:

![windhawk left](docs/screenshots/windhawk-left.png)

오른쪽 배치 설정이지만 작업표시줄에 아이콘이 많아 오른쪽 슬롯이 좁은 경우 — 겹치지 않도록 왼쪽 슬롯으로 자동 폴백:

![windhawk right](docs/screenshots/windhawk-right.png)

### 구현된 기능

- **작업표시줄 몰입 밴드 표시** — Windhawk "mods as tools" 패턴(격리된 `explorer.exe -tool-mod` 도우미 프로세스) +
  `CreateWindowInBand(ZBID_IMMERSIVE_NOTIFICATION)`. Start 버튼을 눌러도 사라지지 않음 (실기 확인)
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
- **클릭 통과** — 작업표시줄 클릭을 방해하지 않음. 설정은 Windhawk 모드 설정/레지스트리에서 변경
- **센서**
  - **CPU 온도·패키지 전력·팬 RPM** — `TaskbarSysMonSvc`(관리자 서비스) + **PawnIO**:
    `AMDFamily17`(SMN 온도, RAPL 전력), `LpcIO`(Nuvoton NCT6797D 팬 tach) → 공유 메모리로 모드에 전달.
    **Core Temp 없이도 동작** (Core Temp는 보조 폴백으로만 사용)
  - CPU 사용률(`GetSystemTimes`), CPU 클럭(Core Temp 있으면 실측 주파수, 없으면 PDH)
  - GPU(NVIDIA NVML) 온도·사용률·클럭·전력·팬%
- **저부하** — 1초 주기, 값 변경 시에만 다시 그림, 외부 프로세스 호출 없음

### 현재 제한 / 다음 단계

- 아직 작업표시줄 **XAML 레이아웃 항목**이 아니라 같은 DWM 밴드의 창 — 아이콘이 극단적으로 많아지면 캡슐이 작아짐(겹치지는 않음)
- CPU 온도·전력·팬은 AMD Ryzen + Nuvoton NCT679x Super I/O 기준 구현 (Intel CPU·노트북 EC는 미지원 → Core Temp/`—` 폴백)
- AMD/Intel GPU 센서 `—` (ADL/IGCL 백엔드 미구현)
- 캡슐 우클릭 메뉴 없음(클릭 통과). 설정은 Windhawk 모드 설정에서 변경
- Windhawk / Windows 업데이트에 따라 `CreateWindowInBand` 동작이 바뀔 수 있음

## 이전 구현 (레거시)

초기 단독 실행 Win32 앱(오버레이 창)은 `src/`에 보관되어 있습니다.
Start 버튼 클릭 시 z-order 문제와 작업표시줄 아이콘과의 겹침 한계 때문에 **Windhawk 모드로 전환**했습니다.
(레거시 앱은 현재 실행하지 않음)

## 디자인 문서

- 목업 v0.6: [`docs/mockup/taskbar-sysmon-draft-v0.6.png`](docs/mockup/taskbar-sysmon-draft-v0.6.png) ([HTML](docs/mockup/taskbar-sysmon-draft-v0.6.html))
- 설계 메모: [`docs/design-notes.md`](docs/design-notes.md)
- Windhawk 구현 메모: [`windhawk/README.md`](windhawk/README.md)

## License

- Windhawk 모드(`windhawk/`), PawnIO 센서 서비스(`service/`): MIT
- `service/modules/AMDFamily17.bin`, `LpcIO.bin`: PawnIO.Modules (LGPL-2.1-or-later, `service/modules/COPYING` 포함)
- PawnIO 드라이버: GPL-2.0 (공식 설치본을 스크립트가 내려받아 설치, 저장소에 미포함)
- 레거시 `src/`: 미정
