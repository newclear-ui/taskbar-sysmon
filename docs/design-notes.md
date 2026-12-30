# Taskbar SysMon — 설계 메모

최종 갱신: 2026-12-30 (mockup v0.4 기준)

## 1. 요구사항 요약

- 작업표시줄에 상주하는 시스템 모니터, 1줄 또는 2줄 캡슐 (참고: 다크 캡슐 + 컬러 숫자 스타일)
- Core Temp / GPU Temp의 개별 숫자 창을 하나로 통합, 단위(°C, %, GHz, W, RPM) 포함 — 단위는 작게, 숫자는 크게
- 온도·사용률·전력 등 값에 따른 다이내믹 색상
- CPU: Intel Sandy Bridge(2011) ~ 현재, GPU: 같은 시대 ~ 현재
- **시스템 자원을 적게 사용** (최우선)
- 작업표시줄 **왼쪽 / 오른쪽 선택 배치**
- Core Temp·GPU Temp 설치 없이 **단독 실행(Standalone)**, 설치 파일로 공유
- CPU / GPU **팬 속도**
- **다중 GPU** 감지 및 선택 표시
- **표시 항목 선택**: 선택한 정보만 표시

## 2. 확정된 기본값 (구현 시작용, 변경 가능)

| 항목 | 기본값 | 비고 |
|---|---|---|
| 캡슐 형태 | 2줄 (B안) | 1줄 전환 가능 · 2줄 논리 388×48px, 글자 17px 최대 |
| 배치 | 오른쪽 | 왼쪽 = 날씨·위젯 영역 오른쪽 ~ 시작 버튼 왼쪽 · 슬롯이 좁으면 자동 축소 |
| 조작 | 캡슐 고정 | 드래그 없음 · 캡슐 좌클릭 무반응 · 우클릭 = 메뉴 |
| 표시 항목 | 온도·사용률·클럭·전력·팬 모두 ON | 개별 on/off, 최소 1개 |
| 팬 열 | ON | 끄면 폭 자동 축소 |
| 다중 GPU | 수동 선택 (첫 GPU = GPU1) | GPU 1개면 라벨 `GPU` |
| 갱신 주기 | 1초 | 유휴 2초·전체 화면 5초 완화 (예정) |

## 3. 색상 규칙

- 온도: TjMax/GPU 한계 대비 `<75%` 민트 · `75–84%` 앰버 · `85–92%` 오렌지 · `>92%` 레드
- 사용률: `<70%` 민트 · `70–89%` 앰버 · `≥90%` 레드
- 전력: 한계 대비 `<70%` 민트 · `70–89%` 앰버 · `≥90%` 레드 (한계 미상 = 중립)
- 클럭·팬: 중립(아이스). 단, 고온인데 팬이 0이면 팬 숫자 레드
- 미지원 센서 값은 `—`

## 4. 센서 소스 (구현 현실 반영)

- CPU 사용률: `GetSystemTimes` (Win32, 드라이버 불필요)
- CPU 클럭: Core Temp 공유메모리(실측 주파수) 우선, 없으면 PDH `% Processor Performance` × 기준 클럭
- CPU 온도·전력: Core Temp 공유메모리 `CoreTempMappingObjectEx` (현재 PC 검증 오프셋 사용)
  - `+0` DWORD 부하[256], `+1024` DWORD TjMax[128], `+1536` DWORD 코어수, `+1544` float 코어 온도[128]
  - `+2568` float 전압, `+2572` float 주파수(MHz), `+3204` float 패키지 전력(W)
  - Core Temp 미실행 시 `—` (추후 서명 드라이버로 독립 읽기 예정)
- CPU 팬: 현재 `—` (메인보드 Super I/O 접근용 커널 드라이버 필요 → 후속 단계)
- GPU: NVIDIA NVML (`nvml.dll`) — 온도·사용률·클럭·전력·한계·팬%. 그 외 GPU는 DXGI 열거로 목록에 포함(후속 단계에서 ADL/IGCL·PDH 확장)

## 5. 배치 계산 (Windows 11)

- `Shell_TrayWnd` 사각형 안에서 세로 중앙 정렬
- **왼쪽**: `WidgetsButton`(날씨·위젯) 오른쪽 + gap 에서 `Start` 버튼 왼쪽 - gap 사이의 슬롯.
  - `WidgetsButton`은 UI Automation(`AutomationId="WidgetsButton"`)으로 조회하며 2초 캐시
  - 슬롯이 캡슐보다 좁으면 `fit = slotWidth / capsuleWidth` 로 균등 축소 (최소 50%).
    이 PC 2560×1440 125%에서 앱이 적을 때 365×45px, 앱이 많아 왼쪽 슬롯이 310px이면 310×38px
  - 슬롯이 없거나 50%로도 안 들어가면 오른쪽 슬롯으로 폴백 — 날씨/시작 버튼과 절대 겹치지 않음
  - 왼쪽 정렬 작업표시줄 등 Start 왼쪽에 공간 자체가 없을 때도 오른쪽 슬롯 폴백
- **오른쪽**: `ReBarWindow32`(앱 아이콘 그룹) 오른쪽 + gap ~ `TrayNotifyWnd`(트레이+시계) 왼쪽 - gap 사이 슬롯.
  - 슬롯보다 넓으면 슬롯 폭에 맞춰 균등 축소 (이 PC 앱이 많을 때 383×47px) — 실행 중 아이콘·트레이와 겹치지 않음
- 작업표시줄 자동 숨김/전체 화면 앱에서는 숨김
- **z-order 감시**: 200ms 타이머로 캡슐이 `Shell_TrayWnd`보다 위에 있는지 확인하고, 아래로 밀렸으면
  `SetWindowPos(HWND_TOPMOST, SWP_NOACTIVATE)` 로 다시 올림 (시작 메뉴·작업표시줄 재활성화 대응)
- **마우스**: 캡슐은 고정(드래그 없음). 좌클릭은 무반응, 우클릭만 메뉴. 메뉴가 열린 동안은 z-order 재조정을 멈춤

## 6. 구현 현황 (2026-12-30)

### 현재: Windhawk 모드 v0.1.0 (`windhawk/taskbar-sysmon.wh.cpp`)

- 공식 Win32 API로는 Windows 11 작업표시줄 내부에 인라인 위젯을 넣을 수 없음이 확인되어
  (DeskBand는 Win11에서 미지원, 작업표시줄은 Explorer XAML 전용 영역) **Windhawk 모드**로 전환.
- 구조: Windhawk `mods as tools` 패턴으로 격리된 `explorer.exe -tool-mod "taskbar-sysmon"` 도우미 프로세스를 띄우고,
  `CreateWindowInBand(..., ZBID_IMMERSIVE_NOTIFICATION)`로 작업표시줄과 같은 DWM 밴드에 레이어드 캡슐 창을 배치.
  실제 Explorer 셸 프로세스는 건드리지 않으며, Start 버튼 클릭·작업표시줄 재활성화에도 사라지지 않음(실기 확인).
- 작업표시줄 슬롯(날씨 위젯~Start / 앱 그룹~트레이) 자동 배치·자동 축소, 1/2줄, 표시 항목 on/off,
  항목 순서(`itemOrder`), 좁을 때 후순위 항목을 한 셀에 순환 표시(`minVisible` 기본 2, `rotateSeconds`),
  다이내믹 색상, 다중 GPU(gpuIndex) 지원. 클릭 통과(설정은 Windhawk 모드 설정/레지스트리).
- 스타일: 배경·테두리 없는 작업표시줄 일체형(테마 다크/라이트 자동), 2줄 논리 높이 44px.
- 오른쪽 배치: UIA로 실제 마지막 앱 아이콘 경계를 측정, 공간이 좁으면 왼쪽 슬롯으로 폴백(겹침 방지).
- 구현: `windhawk/taskbar-sysmon.wh.cpp`, 설치 스크립트 `windhawk/install.ps1`, 설명 `windhawk/README.md`.
- 제약: 아직 XAML 레이아웃 항목이 아닌 같은 밴드의 창(아이콘이 극단적으로 많으면 캡슐 축소),
  CPU 온도·전력은 Core Temp 공유메모리 의존, CPU 팬/AMD·Intel GPU 센서 미구현.

### 레거시: 단독 Win32 오버레이 (`src/`)

- 초기 구현. Start 버튼 클릭 시 z-order 경쟁·작업표시줄 아이콘과 겹침 한계로 Windhawk 모드로 대체.
- 미구현 / 후속:
  - 서명 커널 드라이버(독립 CPU 온도·전력·CPU 팬, Core Temp 없이 동작 — PawnIO 등 검토)
  - AMD ADL/ADLX · Intel IGCL 백엔드
  - Windhawk 모드의 작업표시줄 XAML 레이아웃 삽입(진짜 흐름 배치) 및 설치 프로그램/공유
