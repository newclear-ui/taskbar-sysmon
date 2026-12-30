# Taskbar SysMon — Windhawk mod (v0.1.0)

Windows 11 작업표시줄 안에 CPU/GPU 캡슐을 표시하는 Windhawk 모드입니다.
기존 단독 오버레이(`../src/`)의 Start 버튼 클릭 시 사라짐/z-order 문제를 피하기 위해
**Windhawk "mods as tools" 패턴 + `CreateWindowInBand`(ZBID_IMMERSIVE_NOTIFICATION)** 방식으로 전환했습니다.

- 소스: [`taskbar-sysmon.wh.cpp`](taskbar-sysmon.wh.cpp)
- 설치 스크립트: [`install.ps1`](install.ps1) (관리자 권한)

## 동작 방식

1. Windhawk가 실제 `explorer.exe`에 모드를 주입하면, 모드는 자기 자신을
   `explorer.exe -tool-mod "taskbar-sysmon"`로 한 번 더 실행합니다 (mods-as-tools).
2. 그 격리된 도우미 `explorer.exe` 프로세스가 `CreateWindowInBand(..., ZBID_IMMERSIVE_NOTIFICATION)`로
   작업표시줄과 같은 DWM 밴드에 레이어드 캡슐 창을 만듭니다.
3. 캡슐은 클릭 통과(`WS_EX_TRANSPARENT`)이며, 작업표시줄 슬롯(날씨 위젯~시작 버튼 / 앱 그룹~트레이)에
   맞춰 자동 배치·자동 축소됩니다.
4. 실제 셸 프로세스는 건드리지 않으므로(별도 도우미 프로세스) 모드가 죽어도 탐색기에는 영향이 없습니다.

> 참고: "mods as tools" 런처 패턴과 `CreateWindowInBand` 사용은 MIT 라이선스인
> Windhawk 모드 [Taskbar Network Speed Indicator](https://github.com/ramensoftware/windhawk-mods/blob/main/mods/net-speed-taskbar.wh.cpp)
> (Narayan)를 기반으로 했습니다.

## 요구 사항

- Windows 11 x64
- [Windhawk](https://windhawk.net/) 1.7.x 설치 (서비스 실행 중)
- 설치/재설치 시 관리자 권한 (ProgramData + HKLM 레지스트리 + Windhawk 서비스 재시작)
- **CPU 온도·전력·팬 RPM**을 보려면 `../service/install-service.ps1`로 TaskbarSysMonSvc + PawnIO 설치
  (미설치 시 Core Temp 공유메모리 폴백, 팬은 `—`)

## 설치 (관리자 PowerShell)

```powershell
# 관리자 권한 PowerShell에서
powershell -NoProfile -ExecutionPolicy Bypass -File .\windhawk\install.ps1
```

스크립트가 하는 일:
1. Windhawk에 포함된 `clang++.exe`로 `taskbar-sysmon.wh.cpp`를 컴파일
2. `C:\ProgramData\Windhawk\ModsSource\taskbar-sysmon.wh.cpp` 복사
3. `C:\ProgramData\Windhawk\Engine\Mods\64\taskbar-sysmon_<version>_<rand>.dll` 배치
4. `HKLM\SOFTWARE\Windhawk\Engine\Mods\taskbar-sysmon` 설정 작성 (기존 사용자 설정은 유지)
5. Windhawk 서비스 재시작

설치 후 Windhawk 트레이/창에서 모드가 활성화되며, 작업표시줄에 캡슐이 나타납니다.
작업 관리자에 `Windows Explorer` 항목이 하나 더 보일 수 있습니다(격리된 도우미 프로세스, 정상).

## 설정 (Windhawk 모드 설정 또는 레지스트리)

레지스트리: `HKLM\SOFTWARE\Windhawk\Engine\Mods\taskbar-sysmon\Settings`

| 값 | 기본값 | 설명 |
|---|---|---|
| `placement` (SZ) | `right` | `left` = 날씨·위젯 영역 오른쪽 ~ 시작 버튼 왼쪽 / `right` = 앱 아이콘 그룹 ~ 트레이 |
| `lines` (DWORD) | `2` | `2` = 2줄(CPU/GPU), `1` = 1줄 |
| `showTemp` | `1` | 온도(°C) 표시 |
| `showLoad` | `1` | 사용률(%) 표시 |
| `showClock` | `1` | 클럭(GHz) 표시 |
| `showPower` | `1` | 전력(W) 표시 |
| `showFan` | `1` | 팬(CPU RPM / GPU %) 표시 |
| `gpuIndex` | `0` | 표시할 GPU 인덱스 (0부터, 선택한 GPU만 폴링) |
| `itemOrder` (SZ) | `temp,load,clock,power,fan` | 표시 항목 우선순위(왼쪽→오른쪽). 쉼표로 구분, 켜진 항목 중 빠진 것은 기본 순서로 뒤에 추가 |
| `minVisible` | `2` | 슬롯이 좁아질 때 회전 셀에 접지 않고 **항상 유지할 우선순위 열 수** (1~5, 기본 2) |
| `rotateSeconds` | `2` | 좁아졌을 때 후순위 항목들이 하나의 회전 셀에서 바뀌는 주기(초, 1~10) |

설정 변경 후에는 Windhawk 서비스 재시작 또는 Windhawk 설정 화면에서 저장하면 반영됩니다.

## 공간이 좁을 때 동작 (접기 + 회전)

1. 1순위부터 `itemOrder` 순서로 열을 배치합니다. 전체가 슬롯에 들어가면 그대로 표시합니다.
2. 전체가 안 들어가면 후순위 항목들을 **하나의 회전 셀**로 합칩니다.
   - 앞쪽 `k`개(≥ `minVisible`)는 고정 열, 나머지(2개 이상)는 한 셀에서 `rotateSeconds`마다 순환
   - 예: `temp,load,clock,power,fan`, `minVisible=2` → 좁으면 `온도 | 사용률 | 클럭 | (전력↔팬)` 4열
   - 더 좁아지면 `온도 | 사용률 | (클럭↔전력↔팬)` 3열 (고정 2열 + 회전 1열)
   - 회전 셀 폭은 남은 항목 중 가장 넓은 열 폭으로 고정해 순환 중에도 레이아웃이 흔들리지 않음
3. 최소 구성도 안 들어가면 균등 축소합니다 (왼쪽 배치 최소 50%, 오른쪽은 슬롯에 맞춤).

## 작업표시줄과 하나로 보이는 스타일

- **배경·테두리 없음** — 별도 캡슐/판을 그리지 않고 작업표시줄 표면 위에 글자와 아이콘만 직접 그림
- **작업표시줄 테마 연동** — `HKCU\...\Themes\Personalize\SystemUsesLightTheme`을 읽어
  어두운 작업표시줄에서는 흰색/밝은 색, 밝은 작업표시줄에서는 어두운 색 계열로 자동 전환
- **높이 정렬** — 논리 높이 44px(2줄, 125%에서 55px), 작업표시줄 항목들과 같은 여백으로 세로 중앙 정렬
- **오른쪽 배치 보정** — `ReBarWindow32` 사각형은 아이콘이 많은 Windows 11에서 실제 XAML 아이콘 그룹보다
  작게 잡히므로, UI Automation으로 **실제 가장 오른쪽 앱 버튼의 오른쪽 경계**를 측정.
  앱 아이콘과 트레이 사이 실제 간격이 너무 좁으면(아이콘 과밀) 겹치지 않도록 **왼쪽 슬롯으로 자동 폴백**

## 공간 절약

- 열 폭을 실제 글자 폭에 맞춘 동적 폭으로 축소:
  온도 38 · 사용률 30 · 클럭 52 · 전력 40 · 팬 **36(% 또는 없음) / 58(RPM)**
  (CPU 팬 RPM이 없을 때 팬 열이 60→36으로 줄어 전력·팬 사이 공백이 크게 감소)
- 라벨 44, 열 간격 5, 좌우 여백 4/4 px — 숫자 크기는 유지
- 2줄 5열 논리 폭 **273px** (125%에서 341px) — 왼쪽 슬롯(365px)에도 5열이 그대로 들어감
- 슬롯이 더 좁아지면 후순위 항목이 회전 셀로 접힘 (회전 셀 폭도 남은 항목의 실제 폭 기준)

## 현재 상태 / 제한

- ✅ 작업표시줄 몰입 밴드에 표시 — Start 버튼 클릭·작업표시줄 재활성화에도 사라지지 않음 (실기 확인)
- ✅ 좌/우 배치, 자동 축소로 날씨·앱 아이콘·트레이와 겹침 방지, 1줄/2줄, 표시 항목 on/off, 다중 GPU 선택
- ⚠️ 아직 작업표시줄 XAML 레이아웃 항목이 아니라 같은 밴드의 창 — 작업표시줄 아이콘이 극단적으로 많아지면
  슬롯이 좁아져 캡슐이 작아짐 (겹치지는 않음). 추후 XAML 주입 방식으로 개선 여지.
- ⚠️ 클릭 통과 — 캡슐 우클릭 메뉴 없음. 설정은 Windhawk 모드 설정/레지스트리로 변경
- ⚠️ CPU 온도·패키지 전력·팬 RPM은 `TaskbarSysMonSvc`(PawnIO)에서 수신 — AMD Ryzen + Nuvoton NCT679x 기준.
  서비스가 없으면 Core Temp 공유메모리로 폴백하고 CPU 팬은 `—`
- ⚠️ NVIDIA NVML만 구현, AMD/Intel GPU는 목록만 표시(값 `—`)
- ⚠️ Windhawk / Windows 업데이트에 따라 `CreateWindowInBand` 밴드 동작이 바뀔 수 있음
