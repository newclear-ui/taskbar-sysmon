한국어 | [English](README.en.md)

# Taskbar SysMon

Windows 11 작업표시줄 안에 CPU·GPU 상태를 표시하는 경량 시스템 모니터입니다.
작업표시줄과 같은 DWM 밴드에 표시되며, 트레이 아이콘에서 설정·About·종료를 관리합니다.

## 다운로드

[GitHub Releases](https://github.com/newclear-ui/taskbar-sysmon/releases/latest)에서 내려받을 수 있습니다.

| 파일 | 설명 |
|---|---|
| `TaskbarSysMon-Setup-0.1.0.exe` | 설치 프로그램. 설치 경로를 변경할 수 있고 시작 메뉴·제거 항목을 등록합니다. 공식 `PawnIO_setup.exe` 2.2.0과 라이선스가 포함되어 필요 시 자동 설치됩니다. |
| `TaskbarSysMon-Portable-0.1.0.zip` | 포터블. 압축을 풀고 `TaskbarSysMonV2Agent.exe`를 실행합니다. CPU 센서는 `Install-Sensors.cmd`(관리자)로 사용합니다. PawnIO 포함. |

- Visual C++ 재배포 패키지는 필요하지 않습니다. (런타임 정적 링크)
- NVIDIA GPU 상태 표시에는 NVIDIA 그래픽 드라이버가 필요합니다: <https://www.nvidia.com/drivers/>
- PawnIO 드라이버: <https://github.com/namazso/PawnIO.Setup>

## 주요 기능

- **작업표시줄 일체형 표시** — 배경·테두리 없이 작업표시줄 표면에 직접 표시, 클릭 통과
- **왼쪽 / 오른쪽 배치** — 왼쪽은 날씨·위젯 영역과 시작 버튼 사이, 오른쪽은 앱 아이콘 그룹과 시스템 트레이 사이
  - 오른쪽 공간이 부족하면 시작·검색·실행 앱 목록만 필요한 만큼 왼쪽으로 이동해 공간을 확보 (트레이·날씨는 제자리)
- **1줄 / 2줄**, **표시 항목 on/off** (온도·사용률·클럭·전력·팬), **항목 순서 설정**
- **좁은 슬롯 자동 접기 + 회전** — 후순위 항목을 하나의 회전 셀로 합쳐 일정 간격마다 순환, 최소 고정 열 유지
- **다이내믹 색상** — 온도·사용률·전력 수준에 따라 색상 변화
- **다중 GPU** — 표시할 GPU 선택 (`gpuIndex`)
- **트레이 아이콘** — 설정 창, 소개 창, 위젯 다시 시작, 종료
- **언어** — 한국어 / English (설정 창, 소개 창, 트레이 메뉴)
- **센서**
  - CPU 온도·패키지 전력·팬 RPM: 관리자 센서 서비스 + PawnIO (Core Temp 불필요)
  - CPU 사용률·클럭: Windows 성능 카운터
  - GPU 온도·사용률·클럭·전력·팬: NVIDIA NVML
  - NVIDIA GPU가 없으면 GPU 행을 자동으로 숨김
- **저부하** — 1초 주기 갱신, 값 변경 시에만 다시 그림

## 스크린샷

왼쪽 배치:

![왼쪽 배치](docs/screenshots/native-v2-left.png)

오른쪽 배치 (공간이 충분한 경우):

![오른쪽 배치](docs/screenshots/native-v2-right-space.png)

오른쪽 배치 (공간 확보를 위해 시작·앱 목록을 왼쪽으로 이동):

![오른쪽 배치 - 공간 확보](docs/screenshots/native-v2-right-shifted.png)

설정 창과 소개 창:

![설정 창](docs/screenshots/native-v2-settings.png)

![소개 창](docs/screenshots/native-v2-about.png)

## 소스에서 빌드·설치

요구 사항: Windows 11 x64, 관리자 권한.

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

## 사용

- **트레이 아이콘 우클릭**: `설정...`, `소개...`, `위젯 다시 시작`, `종료`
- **트레이 아이콘 왼쪽 더블클릭**: 설정 창
- **설정 항목**: 배치, 줄 수, 표시 항목, 우선순위, 최소 고정 열, 회전 간격, GPU 인덱스,
  언어 (한국어 / English), Windows 시작 시 자동 실행, 오른쪽 배치 시 시작·앱 목록 왼쪽 이동
- 설정은 `HKCU\Software\TaskbarSysMon`에 저장되며 1초 내 반영됩니다.
  명령줄로 변경하려면 `native\set-settings.ps1`을 사용합니다.

## 참고

- Windows 11 x64 기준입니다.
- CPU 온도·전력·팬은 PawnIO 센서 서비스로 읽습니다. 지원 환경은 [`service/README.md`](service/README.md)를 참고하세요.
- PawnIO가 설치되어 있지 않으면 설치 프로그램/포터블에 포함된 공식 `PawnIO_setup.exe` 2.2.0을 자동 실행합니다. 주소: <https://github.com/namazso/PawnIO.Setup>
- NVIDIA GPU가 있으면 GPU 행을 표시하고, NVIDIA GPU가 없으면 GPU 행을 자동으로 숨깁니다. GPU 상태 표시에는 NVIDIA 그래픽 드라이버가 필요합니다: <https://www.nvidia.com/drivers/>
- 오른쪽 배치의 공간 확보 기능은 작업표시줄 XAML 제어를 위해 첫 실행(또는 Windows 업데이트 후)
  Microsoft 기호 서버에서 `Taskbar.pdb`를 내려받아 `%LOCALAPPDATA%\TaskbarSysMon\symbols`에 캐시합니다.
  (사용자 데이터는 전송하지 않으며, 기호를 구하지 못하면 공간이 충분할 때만 오른쪽에 표시하고 부족하면 왼쪽으로 폴백합니다.)
- 캡슐 자체는 클릭 통과이며, 설정·About·종료는 트레이 아이콘에서 제공합니다.

## License

- `native/`, `service/`: MIT
- `service/modules/AMDFamily17.bin`, `LpcIO.bin`: PawnIO.Modules (LGPL-2.1-or-later, `service/modules/COPYING` 포함)
- PawnIO 드라이버: GPL-2.0 (공식 `PawnIO_setup.exe` 2.2.0을 설치 프로그램·포터블에 포함, 소스: <https://github.com/namazso/PawnIO>, <https://github.com/namazso/PawnIO.Setup>)

