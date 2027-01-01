# Taskbar SysMon v2 — 네이티브 구현

v2는 v1(Windhawk 모드, [`../windhawk/`](../windhawk/README.md))의 기능을 직접 Windows 셸
(`explorer.exe`)에 구현한 버전입니다. v1 소스·설정은 그대로 보존되어 있으며
아래 전환 스크립트로 언제든 오갈 수 있습니다.

## 구성

| 파일 | 역할 |
|---|---|
| `agent/TaskbarSysMonV2Agent.cpp` → `TaskbarSysMonV2Agent.exe` | 사용자 세션 상주 감시자 + **트레이 아이콘 / 설정 창 / About 창**. 테스트 작업표시줄 창(`Shell_TrayWnd`)을 소유한 `explorer.exe` PID를 찾아 `TaskbarSysMonV2Bootstrap.dll`을 주입(`CreateRemoteThread` + `LoadLibraryW`)하고, explorer가 재시작되면 자동으로 다시 주입합니다. 트레이 아이콘에서 설정·About·위젯 다시 시작·종료를 제공합니다. |
| `bootstrap/TaskbarSysMonV2Bootstrap.cpp` → `TaskbarSysMonV2Bootstrap.dll` | explorer 프로세스 안에 상주하는 작은 로더. 같은 폴더의 `TaskbarSysMonV2Widget.dll`을 로드해 위젯 스레드를 실행하고, 업데이트(`.new` 파일/Reload 이벤트) 시 explorer 재시작 없이 위젯만 다시 로드합니다. |
| `widget/TaskbarSysMonWidget.cpp` → `TaskbarSysMonV2Widget.dll` | v1 Windhawk 모드(`windhawk/taskbar-sysmon.wh.cpp`)의 렌더러·센서·앵커 로직을 그대로 포팅한 위젯. explorer 프로세스 안에서 `CreateWindowInBand(..., ZBID_IMMERSIVE_NOTIFICATION)`로 작업표시줄 밴드에 레이어드 창을 만들고 그립니다. |
| `install-v2.ps1` | v2 설치/전환(관리자). 파일 복사, 설정 시드, 자동 시작 등록, v1 Windhawk 모드 비활성화, 에이전트 시작. |
| `restore-v1.ps1` | v2 중지·자동 시작 제거 후 v1 Windhawk 모드 재활성화(관리자). |
| `set-settings.ps1` | v2 설정 변경(즉시 반영). |

공통 센서 서비스 [`../service/`](../service/README.md)(`TaskbarSysMonSvc` + PawnIO)를 v1과
동일하게 사용합니다. v2 위젯은 `Global\TaskbarSysMonSensors_v1` 공유 메모리에서 CPU 온도·전력·팬 RPM을
읽고, GPU는 NVIDIA NVML / AMD ADL / Intel IGCL(`widget/GpuVendorBackends.*`, 없으면 Windows GPU Engine 카운터로 사용률 폴백),
CPU 사용률은 `GetSystemTimes`, 클럭은 Core Temp/PDH를 사용합니다.

```
explorer.exe (셸, 같은 사용자 권한)
 ├─ TaskbarSysMonV2Bootstrap.dll   ← TaskbarSysMonV2Agent.exe 가 주입/재주입
 │   └─ TaskbarSysMonV2Widget.dll  ← CreateWindowInBand(ZBID_IMMERSIVE_NOTIFICATION)
 │        ├─ HKCU\Software\TaskbarSysMon 설정 1초마다 재읽기
 │        ├─ UIA/작업표시줄 앵커 → 좌/우 슬롯 배치
 │        └─ Global\TaskbarSysMonSensors_v1 ← TaskbarSysMonSvc (PawnIO)
 └─ (v1 비활성화 상태: Windhawk 모드 Disabled=1)
```

## 빌드

요구: Windows 11 x64, Visual Studio(Build Tools) C++ + Windows SDK, CMake ≥ 3.20.

```powershell
cmake -S native -B native\build -A x64
cmake --build native\build --config Release
```

산출물 (`native\build\Release\`): `TaskbarSysMonV2Agent.exe`, `TaskbarSysMonV2Bootstrap.dll`,
`TaskbarSysMonV2Widget.dll`.

## 설치 / 전환

관리자 PowerShell에서:

```powershell
# v2 설치 (v1 Windhawk 모드는 자동 비활성화, 파일·설정은 보존)
powershell -NoProfile -ExecutionPolicy Bypass -File .\native\install-v2.ps1

# v1(Windhawk)로 되돌리기
powershell -NoProfile -ExecutionPolicy Bypass -File .\native\restore-v1.ps1
```

`install-v2.ps1` 동작:
1. 실행 중인 v2 에이전트/위젯 중지
2. `C:\Program Files\TaskbarSysMon\v2\`로 3개 바이너리 복사
3. `HKCU\Software\TaskbarSysMon` 설정이 없으면 v1 Windhawk 설정에서 시드 (또는 기본값)
4. `HKCU\...\Run`에 `"C:\Program Files\TaskbarSysMon\v2\TaskbarSysMonV2Agent.exe" run` 등록
5. v1 Windhawk 모드 `Disabled=1` + Windhawk 서비스 재시작 (`-KeepV1`로 유지 가능)
6. 에이전트 시작 → explorer 주입 → 위젯 로드 확인

> `TaskbarSysMonV2Bootstrap.dll`은 explorer가 로드 중이면 파일 교체가 불가능합니다.
> 업데이트 시 "Could not replace TaskbarSysMonV2Bootstrap.dll" 경고가 나오면 explorer를 한 번
> 재시작(또는 재부팅)하면 새 부트스트랩이 주입됩니다. `TaskbarSysMonV2Widget.dll`은 위젯이
> 내려간 상태(설치 스크립트가 Stop 이벤트로 중지)에서 교체됩니다. `.new` 파일 자동 교체는
> 설치 폴더가 현재 사용자에게 쓰기 가능한 경우(개발 빌드 폴더 등)에만 동작하며,
> `C:\Program Files\...` 설치본은 `install-v2.ps1`(관리자)로 업데이트합니다.

## 트레이 아이콘 · 설정 · About

`TaskbarSysMonV2Agent.exe`가 알림 영역(트레이)에 아이콘을 표시합니다.

- **우클릭 메뉴**: `설정...`, `About...`, `위젯 다시 시작`, `종료`
- **왼쪽 더블클릭**: 설정 창 열기
- **설정 창** (`HKCU\Software\TaskbarSysMon`에 즉시 저장, 위젯이 1초 내 반영)
  - 배치: 왼쪽(날씨·위젯 옆) / 오른쪽(앱 아이콘·트레이 사이)
  - 줄 수: 2줄 / 1줄
  - 표시 항목: 온도·사용률·클럭·전력·팬·메모리 (최소 1개)
  - 메모리: CPU 행은 시스템 RAM 사용량, GPU 행은 GPU 메모리 사용량을 GB 단위로 표시
  - 표시 옵션: `팬 속도 %로 표시`(`fanPercent`), `메모리 사용량 %로 표시`(`memPercent`) — 기본 0
    - 팬 %는 GPU 드라이버 제공 %를 우선 사용하고, RPM 소스(CPU 팬 등)는 3000 RPM을 100%로 환산한 참고값
    - 팬·메모리 값 앞에 팬(사각 팬) 아이콘과 작은 RAM 모듈 아이콘을 표시해 `%` 항목을 구분
    - `팬·메모리 아이콘 표시`(`metricIcons`, 기본 1)로 아이콘 on/off (CPU/GPU 행 같은 열 정렬, 값 바로 옆 배치)
  - 우선순위: 목록 + ▲ 위로 / ▼ 아래로 (왼쪽→오른쪽 순서)
  - 좁은 슬롯: 최소 고정 열(1~5), 회전 간격(1~10초)
  - GPU 표시 on/off — CPU는 항상 표시, GPU 행은 설정에서 끌 수 있음 (`showGpu`)
  - GPU 선택(시스템 GPU 이름 표시, 저장값은 0부터의 인덱스)
  - 팬 속도를 읽을 수 없는 PC에서는 팬 항목이 표시에서 자동으로 제외됨
  - **오른쪽 배치 시 시작 버튼·실행 앱 목록을 왼쪽으로 이동 (공간 확보)** — 기본 켜짐, 설정 UI에서는 숨김(`shiftTaskbarLeft`, 기본 1).
    켜면 오른쪽 배치 중 작업표시줄 XAML의 앱 목록(`TaskbarFrameRepeater`) 오른쪽 여백을 필요한 만큼 늘려,
    가운데 정렬된 시작·검색·실행 앱 목록이 **필요한 만큼만 왼쪽으로 이동**합니다. 트레이(26300 빌드에서는
    트레이 프레임의 반대 여백으로 보정)와 날씨 위젯은 제자리에 남고, 앱 목록과 트레이 사이에 캡슐이
    들어갈 공간이 생깁니다. 왼쪽 배치로 바꾸거나 옵션을 끄거나 위젯을 종료하면 여백을 원래대로 되돌립니다.
    꺼 둔 상태에서 오른쪽 공간이 부족하면 겹침 방지를 위해 왼쪽 슬롯으로 폴백합니다.
    - 작업표시줄 XAML 접근에는 `taskbar.dll` 기호가 필요해 첫 실행(또는 Windows 업데이트 후) 시
      Microsoft 기호 서버에서 `Taskbar.pdb`를 내려받아 `%LOCALAPPDATA%\TaskbarSysMon\symbols`에 캐시합니다.
      기호를 준비하지 못하면 여백 조정 없이 기존 방식(공간 충분 시 오른쪽, 부족 시 왼쪽 폴백)으로 동작합니다.
  - Windows 시작 시 자동 실행 (`HKCU\...\Run` 값 `TaskbarSysMonV2Agent`)
  - 자동 업데이트 (`autoUpdate`, 기본 0/꺼짐): GitHub 최신 릴리스 확인 → 설치본 다운로드 → SHA-256 검증 → 실행 (UAC 승인 필요; 포터블은 확인만)
  - 플러그인 탭: 감지된 플러그인 목록, 폴더 열기, 새로고침, 사용 설명서·갤러리·커뮤니티 링크, 플러그인별 표시/항목 설정
  - 설정 창은 `표시` / `플러그인` / `업데이트` 탭으로 구성
- **플러그인**: `%LOCALAPPDATA%\TaskbarSysMon\plugins\*.ini` 또는 `<앱>\plugins\*.ini`의 외부 상주 프로세스 플러그인.
  `anchor`(`left`/`right`/`main-left`/`main-right`/`custom`)과 `x`로 작업표시줄의 다른 위치에 배치합니다.
  프로토콜·작성법: [`docs/plugins.md`](../docs/plugins.md). 기본 예제 `Disk`·무선 마우스 배터리 포함 (`plugins\disk.ini`, `plugins\mouse.ini`).
  설정 → `플러그인` 탭에서 플러그인별 작업표시줄 이름·컴팩트 표시·위치(`anchor`/`x`)를 바꿀 수 있습니다.
- **About 창**: 버전·구성 요소·라이선스·GitHub 링크(별도 창, "GitHub 열기" 버튼)
- **종료**: 트레이 종료 시 위젯을 내리고 감시자를 종료합니다. 자동 실행을 꺼 두지 않으면 다음 로그온에 다시 시작합니다.

![settings](../docs/screenshots/native-v2-settings.png)

![about](../docs/screenshots/native-v2-about.png)

## 설정 (명령줄)

```powershell
.\native\set-settings.ps1 -Placement left      # left | right
.\native\set-settings.ps1 -Lines 1             # 1 | 2
.\native\set-settings.ps1 -ShowFan 0           # 항목 on/off (0/1)
.\native\set-settings.ps1 -ShowGpu 0           # GPU 행 표시 on/off (CPU는 항상 표시)
.\native\set-settings.ps1 -ShowMem 0           # 메모리 항목 표시 on/off
.\native\set-settings.ps1 -FanPercent 1        # 팬 속도 %로 표시 (0/1)
.\native\set-settings.ps1 -MemPercent 1        # 메모리 사용량 %로 표시 (0/1)
.\native\set-settings.ps1 -MetricIcons 0        # 팬·메모리 미니 아이콘 표시 on/off (0/1)
.\native\set-settings.ps1 -AutoUpdate 0        # 자동 업데이트 on/off (0/1)
.\native\set-settings.ps1 -ItemOrder 'fan,clock,power,temp,load'
.\native\set-settings.ps1 -MinVisible 2 -RotateSeconds 2
.\native\set-settings.ps1 -GpuIndex 0
.\native\set-settings.ps1 -Placement right -ShiftTaskbarLeft 1   # 오른쪽 배치 시 시작·앱 목록을 필요한 만큼 왼쪽으로
```

기본값: `placement=left`, `lines=2`, 모든 항목 표시, `itemOrder=temp,load,clock,power,fan,mem`,
`showMem=1`, `fanPercent=0`, `memPercent=0`, `metricIcons=1`, `showGpu=1`, `minVisible=2`, `rotateSeconds=2`, `gpuIndex=0`,
`shiftTaskbarLeft=1`, `autoUpdate=0`.

## 로그

- 설치 버전: `%LOCALAPPDATA%\TaskbarSysMon\`
- 포터블(실행 폴더에 `logs` 폴더를 만들 수 있는 경우): `<실행 폴더>\logs\`
- 파일당 256KB를 넘으면 `.old` 1개로 회전하며, 로그에 사용자 경로·계정 정보는 기록하지 않음
- `v2-agent.log` — 주입/재주입/감시자 이벤트
- `v2-bootstrap.log` — 위젯 로드/재로드
- `v2-widget.log` — 창 생성, 슬롯 배치(`CreateWindowInBand succeeded` 등)

## 에이전트 명령 (개발용)

`TaskbarSysMonV2Agent.exe <명령>`: `run`(감시자 + 트레이, 자동 시작), `inject`, `reload`, `unload`, `wake`,
`stop`, `status`, `settings`(설정 창 열기), `about`(About 창 열기). 설치 폴더가 쓰기 가능하면
`TaskbarSysMonV2Widget.dll.new`을 두고 `reload`(또는 Reload 이벤트)를 보내 explorer 재시작 없이
위젯을 교체할 수 있습니다.

## 검증한 기능 (v2, 실제 실행 확인)

### R-5800X3D (MSI X570 + Ryzen 7 5800X3D + RTX 3080 Ti)
- explorer.exe 주입 + `CreateWindowInBand(ZBID_IMMERSIVE_NOTIFICATION)` 표시 (자체 에이전트 + bootstrap)
- 왼쪽 배치(5열 전체), 오른쪽 배치(좁은 슬롯에서 자동 접기 + 회전), `-Placement` 변경 라이브 반영
- 2줄 / 1줄, 항목 표시 on/off, `itemOrder` 순서 변경
- 좁은 슬롯 접기 + 회전 (`rotateSeconds=2`, 2초마다 클럭→전력→팬 순환 확인)
- PawnIO 서비스 연동: CPU 온도·패키지 전력·팬 RPM (Core Temp 없이)
- 동적 색상(온도 70°C 시 앰버), 클릭 통과, 1초 폴링
- **우클릭 메뉴 등으로 작업표시줄 UI가 바뀌어도 위젯이 왼쪽 끝으로 튀지 않음**: UIA가
  `WidgetsButton`/앱 아이콘을 일시적으로 못 찾으면 마지막 정상 좌표를 캐시해 사용하고, 캐시가
  없을 때도 날씨·위젯 영역(논리 176px)을 비워 둠 — MS 날씨 위젯 침범 방지 (작업표시줄 우클릭
  메뉴를 연 상태에서 위젯이 날씨 오른쪽에 그대로 유지되는 것 확인)
- **센서 정확성 점검(2026-12-31)**:
  - CPU 클럭이 Core Temp 종료 후에도 4.38GHz 고정으로 표시되던 문제 수정 — Core Temp 프로세스가 실행 중일 때만
    공유 메모리를 사용하고(종료 시 매핑 해제), 클럭은 PDH `% Processor Performance`를 우선 사용.
    검증: 부하에 따라 4.11 → 4.24GHz 변동, PDH 환산값과 일치
  - CPU 온도·전력·팬은 `TaskbarSysMonSvc`(PawnIO RAPL/SMN/Super I/O) 값으로 표시(예: 54~73W, 부하 따라 변동)
  - GPU 소비전력은 `nvidia-smi`(NVML)와 동일 API — RTX 3080 Ti에서 86~90W(P3, 메모리 5001MHz, util 20~30%)로
    표시되며 nvidia-smi 실측값과 일치. (3080 Ti GDDR6X 메모리 클럭 유지 + 백그라운드 GPU 사용 때문)
- **트레이 아이콘 + 설정 창 + About 창**: 우클릭 메뉴(설정/About/위젯 다시 시작/종료),
  설정 저장 즉시 반영, About 텍스트 전체 표시 확인
- explorer.exe 재시작 시 에이전트가 새 PID에 자동 재주입 (5초 이내 복구)
- v2 → v1 → v2 전환 (`restore-v1.ps1` / `install-v2.ps1`) 동작, 전환 후 위젯 재개

### R-5600G (ASRock B550M Phantom Gaming 4 + Ryzen 5 5600G, iGPU 전용) — 2026-12-31
- PawnIO 자동 설치 + `TaskbarSysMonSvc` 등록(LocalSystem, 자동 시작) — CPU 온도/전력/팬 정상
  (Nuvoton NCT6796DR, 슬롯 0(0x2E), 0xD4/rev0x2A, 팬 인덱스 1, TjMax 95°C)
- v2를 `C:\Program Files\TaskbarSysMon\v2\`에 설치, HKCU 설정/자동 시작 등록, 세션 4(newcl)에서 에이전트 실행
- 작업표시줄 왼쪽 슬롯에 CPU 행 표시: `61~65°C · 15~17% · 4.44GHz · 25~30W · 1847~1926 RPM`
- **GPU 행 자동 숨김**: NVIDIA가 없는 시스템(AMD Radeon iGPU)에서는 GPU 지표가 전혀 없으므로
  `—` 대시 행을 표시하지 않고 CPU 행만 작업표시줄 중앙에 정렬해 표시
- 1줄 모드 정상(CPU만 컴팩트 표시), explorer.exe 강제 재시작 후 새 PID에 자동 재주입·복구 확인
- 새 위젯(날씨 침범 방지) + 새 에이전트(트레이/설정/About)로 갱신 후 정상 동작 확인
- **오른쪽 배치 공간 자동 확보(`shiftTaskbarLeft=1`)** 검증:
  - R-5800X3D(앱 16개로 오른쪽 공간 부족): 시작 644→411, 앱 목록 끝 1915→1683으로 **233px만 왼쪽 이동**,
    트레이(2072~2560)·날씨(8~198)는 그대로. 캡슐이 앱 목록과 트레이 사이(1693~2062)에 겹침 없이 배치됨
  - R-5600G(앱 6개, 오른쪽 공간 충분): 이동 없이 가운데 정렬 유지, 캡슐이 앱 목록과 트레이 사이
    (1732~2101)에 배치됨 — 아래 스크린샷
- 스크린샷: `../docs/screenshots/native-v2-5600g.png`, `../docs/screenshots/native-v2-right-5600g.png`,
  `../docs/screenshots/native-v2-right-shifted.png`

![5600g right](../docs/screenshots/native-v2-right-5600g.png)

![5800x3d right shifted](../docs/screenshots/native-v2-right-shifted.png)

## 제한

- Windows 10/11 x64를 지원합니다. Windows 10에서는 클래식 작업표시줄(앱 버튼·뉴스/관심사·트레이) 앵커를 사용하며 Windows 11 XAML 여백 조정은 사용하지 않습니다.
- v1과 동일: Windows 11 작업표시줄 XAML 항목이 아니라 같은 DWM 밴드의 창.
  - CPU 센서(온도·전력)는 AMD Ryzen(SMN/RAPL)과 Intel Core(MSR/RAPL)를 네이티브로 지원합니다.
    팬 RPM은 Nuvoton NCT679x / ITE IT87xx / Fintek F718xx Super I/O와 ThinkPad EC에서 읽으며, 읽을 수 없는 PC(노트북 EC 등)에서는 팬 항목을
    자동으로 숨깁니다. Core Temp는 설치하거나 사용하지 않습니다.
  - GPU는 NVIDIA NVML / AMD ADL / Intel IGCL을 지원합니다. 각 제조사 그래픽 드라이버가 설치되어 있어야
    하며, 벤더 API가 값을 주지 않으면 Windows GPU Engine 카운터(PDH)로 사용률을 표시합니다.
    표시할 지표가 전혀 없거나 설정에서 GPU 표시를 끈 경우 GPU 행을 숨깁니다.
- v2는 같은 사용자 세션의 explorer.exe에 DLL을 주입하는 방식이라 일부 보안 소프트웨어/정책 환경에서는
  차단될 수 있습니다. (파일은 `C:\Program Files\TaskbarSysMon\v2\`; 처음 한 번 Microsoft 기호 서버에서
  `Taskbar.pdb`만 내려받으며 사용자 데이터는 전송하지 않음)
- 작업표시줄 XAML 여백 조정은 현재 Windows 11 빌드 26300(`taskbar.dll`)에서 검증했습니다. Windows 업데이트로
  `taskbar.dll`이 바뀌면 새 PDB를 자동으로 내려받아 다시 맞추며, 기호를 못 구하면 여백 조정 없이 동작합니다.
- 에이전트는 로그온 시 `HKCU\...\Run`으로 시작합니다. v2를 완전히 제거하려면 `restore-v1.ps1` 실행 후
  `C:\Program Files\TaskbarSysMon\v2\`를 정리하면 됩니다(파일 삭제는 수동).

## 라이선스

- `native/` 코드: MIT
- 위젯 코드는 `windhawk/taskbar-sysmon.wh.cpp`(v1, MIT)와 MIT 라이선스 Windhawk 모드
  "Taskbar Network Speed Indicator"(Narayan)의 `CreateWindowInBand` 패턴을 기반으로 합니다.
