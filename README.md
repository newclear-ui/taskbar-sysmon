# Taskbar SysMon (taskbar-sysmon)

작업표시줄에 상주하는 경량 시스템 모니터 트레이 위젯입니다.
CPU·GPU의 온도, 사용률, 클럭, 전력, 팬 속도를 하나의 캡슐로 통합 표시합니다.

A lightweight native Win32 taskbar widget that unifies CPU/GPU temperature, load, clock, power and fan speed into a single capsule.

- 디자인 목업 v0.6: [`docs/mockup/taskbar-sysmon-draft-v0.6.png`](docs/mockup/taskbar-sysmon-draft-v0.6.png) ([HTML](docs/mockup/taskbar-sysmon-draft-v0.6.html))
- 설계 메모: [`docs/design-notes.md`](docs/design-notes.md)

![mockup v0.6](docs/mockup/taskbar-sysmon-draft-v0.6.png)

## 실제 실행 화면 (v0.1.0 초기 빌드)

2줄 · 오른쪽 배치 (트레이 왼쪽):

![live 2line right](docs/screenshots/taskbar-2line-right.png)

2줄 · 왼쪽 배치 (날씨·위젯 영역 오른쪽 ~ 시작 버튼 왼쪽, 겹침 방지):

![live 2line left](docs/screenshots/taskbar-2line-left.png)

1줄 · 오른쪽 배치:

![live 1line right](docs/screenshots/taskbar-1line-right.png)

## 구현된 기능 (v0.1.0)

- **작업표시줄 캡슐** — 레이어드 창(GDI+)으로 작업표시줄 위에 표시. 값이 바뀔 때만 다시 그림
- **캡슐 크기** — 2줄: 논리 388×48px (숫자 17 / 15 / 13.5 / 14.5 / 13.5px, 단위 9px, 라벨 9.5px).
  작업표시줄 높이를 거의 가득 채우며, 쓸 수 있는 슬롯이 좁으면 겹치지 않게 자동 축소
- **좌 / 우 선택 배치** — 왼쪽 = **날씨·위젯 영역 오른쪽 ~ 시작 버튼 왼쪽**, 오른쪽 = 앱 아이콘 그룹과 트레이 사이.
  - 왼쪽 배치: UI Automation으로 Windows `WidgetsButton`(날씨/위젯) 영역을 감지해 그 오른쪽에 배치
  - 오른쪽 배치: `ReBarWindow32`(앱 아이콘 그룹) 오른쪽 ~ `TrayNotifyWnd` 왼쪽 사이 슬롯에 배치 (실행 중 아이콘과 겹치지 않음)
  - 슬롯이 캡슐보다 좁으면 균등 축소해 맞춤 (왼쪽 최소 50%, 오른쪽은 슬롯에 맞춰 축소). 들어갈 자리가 없으면 반대쪽 슬롯으로 폴백
  - 우클릭 메뉴로 전환 (설정 저장). **캡슐은 고정 — 드래그 이동 없음, 좌클릭으로 메뉴가 뜨지 않음**
  - 작업표시줄이 다시 위로 올라오면 200ms 주기로 z-order를 재확인해 캡슐을 다시 위에 올림 (시작 메뉴 등)
- **1줄 / 2줄** — 우클릭 메뉴에서 즉시 전환
- **표시 항목 선택** — 온도 · 사용률 · 클럭 · 전력 · 팬 개별 on/off.
  끈 항목은 열이 사라지고 캡슐 폭이 자동으로 줄어듦 (최소 1개 유지)
- **다이내믹 색상** — 온도(TjMax·GPU 한계 대비), 사용률, 전력(한계 대비)을
  민트 → 앰버 → 오렌지 → 레드로 표시. 클럭·팬은 중립, 고온+팬 0은 레드
- **다중 GPU** — DXGI + NVML로 GPU 목록을 만들고 우클릭 → GPU 선택에서 표시할 GPU 1개 선택.
  선택한 GPU만 1초 폴링, GPU가 2개 이상이면 라벨 `GPU1`/`GPU2`, 1개면 `GPU`
- **센서 (초기 빌드)**
  - CPU 사용률: `GetSystemTimes`
  - CPU 온도·전력·TjMax: Core Temp 공유메모리(`CoreTempMappingObjectEx`)가 있을 때 읽음
  - CPU 클럭: Core Temp 주파수 우선, 없으면 PDH `% Processor Performance` × 기준 클럭
  - GPU(NVIDIA): `nvml.dll` — 온도·사용률·클럭·전력·전력한계·팬 %·온도 한계
  - GPU(그 외): DXGI 목록에 표시 (센서 백엔드는 후속)
- **트레이 아이콘** — 좌/우클릭 메뉴, 툴팁에 CPU/GPU 요약, `시작 프로그램에 등록` 토글, `정보…`, `종료`
- **저부하** — 1초 주기, 외부 프로세스/WMI/PowerShell 호출 없음.
  실측(이 PC, Ryzen 7 5800X3D + RTX 3080 Ti, 125% 배율): 유휴 시 CPU 증가 0.00s/10s,
  작업 세트 약 47MB(사설 약 29MB) — 메모리 최적화는 진행 중

## 아직 없는 것 / 제한

- **CPU 팬 속도**: 메인보드 Super I/O 접근용 커널 드라이버가 필요해 현재 `—` 표시
- **Core Temp 삭제 후 (제한 모드)** — 현재 CPU 온도·전력·CPU 팬은 Core Temp 공유메모리가 있을 때만 읽힘.
  Core Temp가 없으면 CPU는 **사용률·클럭(PDH)만 정상**, 온도·전력·팬은 `—`, GPU는 전체 정상.
  독립 CPU 온도/전력을 위한 서명 센서 드라이버(예: PawnIO 동봉)는 아직 미구현
  - 테스트용: 환경 변수 `SYSMON_DISABLE_CORETEMP=1` 로 Core Temp 없는 상태를 시뮬레이션할 수 있음
- **AMD / Intel GPU 센서**: 목록에는 나오지만 값은 `—` (ADL/ADLX·IGCL·PDH 백엔드 후속)
- **설치 프로그램**: 아직 없음 (CMake 빌드 산출물 `TaskbarSysMon.exe` 단일 파일로 실행)
- **임계값 수동 설정 UI**, 클릭 상세 보기, 전체 화면 앱 절전(5초 완화)은 후속

## Build

요구 사항: Windows 10/11 x64, Visual Studio (C++ 데스크톱 개발), CMake 3.20+

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
```

산출물: `build/Release/TaskbarSysMon.exe`

실행하면 트레이에 상주하며 작업표시줄에 캡슐이 나타납니다.
설정 파일: `%APPDATA%\TaskbarSysMon\settings.ini`

## License

미정 (추후 결정)
