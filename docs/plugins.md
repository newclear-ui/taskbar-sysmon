# Plugins / 플러그인 사용·작성 설명서

Taskbar SysMon plugins are persistent external processes that publish small status items to the taskbar. Each plugin can be placed independently from the main CPU/GPU capsule (`left`, `right`, `main-left`, `main-right`, or `custom`). The bundled examples are `TaskbarSysMonPluginSample.exe` (disk usage) and `TaskbarSysMonPluginMouseBattery.exe` (real wireless mouse battery over HID).

한국어 설명이 먼저 나오고, English guide follows below.

> **전체 플러그인 목록(스크린샷 포함): [Plugin Gallery / 플러그인 목록](plugin-gallery.md)**

## Examples / 예제

| Example | Files | Summary |
|---|---|---|
| **Mouse battery (real HID example)** | [`native/plugins/mouse_battery_plugin.cpp`](../native/plugins/mouse_battery_plugin.cpp), [`native/plugins/mouse.ini`](../native/plugins/mouse.ini) | Reads real wireless mouse battery over HID: Attack Shark X11 (`X11 Mouse` receiver) and VXE Dragonfly R1 Pro Max / "잠자리 마우스" (ATK HUB receiver). Details: Korean §4-3, English §4-3. |
| **Disk I/O (read/write speed)** | [`native/plugins/disk_io_plugin.cpp`](../native/plugins/disk_io_plugin.cpp), [`native/plugins/disk_io.ini`](../native/plugins/disk_io.ini) | Selected physical disk read/write speed with disk label. 2 rows by default (top write, bottom read); side-by-side via `2 rows` option off. Details: Korean §4-5, English §4-5. |
| **Network I/O (LAN / Wi-Fi speed)** | [`native/plugins/network_io_plugin.cpp`](../native/plugins/network_io_plugin.cpp), [`native/plugins/network_io.ini`](../native/plugins/network_io.ini) | Selected LAN/Wi-Fi adapter upload/download speed with type label. 2 rows by default (top upload, bottom download); side-by-side optional. Details: Korean §4-6, English §4-6. |
| **Disk sample (minimal C++ plugin)** | [`native/plugins/sample_plugin.cpp`](../native/plugins/sample_plugin.cpp), [`native/plugins/disk.ini`](../native/plugins/disk.ini) | Reads system drive usage and emits `disk` items with `good` / `warn` / `critical` tones. Details: Korean §4-2, English §4-2. |
| **PowerShell clock** | inline snippet | Smallest external plugin: writes one `ITEM` line every 5 seconds. Details: Korean §4-1, English §4-1. |

### Community plugins / 사용자 제작 플러그인

Anyone can submit a plugin they made. Two ways:

- **Easy**: [Open a Plugin submission issue](https://github.com/newclear-ui/taskbar-sysmon/issues/new?template=plugin-submission.yml) and attach a `.zip` with the source + `plugin.ini` (or link to a public repo/gist).
- **Pull request**: fork the repo, add `community-plugins/<plugin-id>/` with `plugin.ini`, source and `README.md`, add a row to the Community table in [`docs/plugin-gallery.md`](plugin-gallery.md), and open a PR. Details and checklist: [`community-plugins/README.md`](../community-plugins/README.md).

누구나 만든 플러그인을 제출할 수 있습니다. 위 Issue 양식에 소스와 `plugin.ini`를 압축해 첨부하거나, `community-plugins/<plugin-id>/` 폴더를 추가하는 Pull Request를 보내면 됩니다. 자세한 내용과 체크리스트는 [`community-plugins/README.md`](../community-plugins/README.md)를 참고하세요.

공식·커뮤니티 플러그인 전체 목록과 스크린샷은 **[Plugin Gallery / 플러그인 목록](plugin-gallery.md)**에서 볼 수 있습니다.

---

## 한국어

### 1. 플러그인 폴더와 설정 파일

플러그인 설정은 `.ini` 파일로 다음 폴더에서 읽습니다.

- 사용자 폴더: `%LOCALAPPDATA%\TaskbarSysMon\plugins\*.ini`
- 앱 폴더(번들 예제): `<설치 경로>\plugins\*.ini` (예: `C:\Program Files\TaskbarSysMon\plugins`, `disk.ini`·`mouse.ini` 포함)

설정 파일 예 (`disk.ini`):

```ini
[plugin]
id=disk
name=Disk
enabled=1
command=TaskbarSysMonPluginSample.exe
args=
anchor=main-right
x=0
order=100
```

| 키 | 설명 |
|---|---|
| `id` | 플러그인 고유 ID (최대 31자). 생략 시 파일 이름 사용 |
| `name` | 설정 목록에 표시할 이름 (최대 47자) |
| `devices` | (선택) 설정 목록에 함께 표시할 기기/모델 이름. 여러 개면 쉼표로 구분 (최대 80자) |
| `enabled` | `1` 켜짐, `0` 꺼짐 (기본 1) |
| `command` | 실행 파일 경로. 상대 경로는 `.ini` 파일이 있는 폴더 기준이며 환경 변수(`%...%`) 확장 지원 |
| `args` | 실행 인자 (선택) |
| `anchor` | 배치 위치: `left`, `right`, `main-left`, `main-right`, `custom` (기본 `main-right`) |
| `x` | `anchor=custom`일 때 작업표시줄 왼쪽 끝에서의 오프셋(논리 px, DPI 배율 적용) |
| `order` | 같은 위치에서 정렬 순서 (작은 값이 먼저) |
| `stack` | `1`이면 항목 2개를 위/아래 2줄로 표시(첫 항목 위, 둘째 항목 아래). `0`이면 한 줄 가로 배치 (기본 0) |

배치(`anchor`, `x`)와 작업표시줄 표시 이름·컴팩트·2줄 표시(`stack`)는 설정 → **플러그인** 탭에서도 플러그인별로 바꿀 수 있습니다. 설정에서 저장한 값은 레지스트리 오버라이드로 저장되어 `.ini` 값보다 우선합니다.

### 2. 배치 위치 (`anchor`)

- `left` — 작업표시줄 왼쪽 슬롯(날씨/위젯 오른쪽, 시작 버튼 왼쪽). 메인 위젯이 왼쪽에 있으면 겹치지 않게 그 오른쪽으로 밀립니다. 왼쪽 슬롯에 공간이 부족하면 오른쪽 슬롯으로 대체 배치됩니다.
- `right` — 오른쪽 슬롯(앱 아이콘과 트레이 사이). 슬롯 공간이 부족하면 앱 아이콘을 가리지 않고 왼쪽 슬롯으로 대체 배치되며, 양쪽 모두 공간이 없으면 작업표시줄을 가리지 않도록 숨겨집니다.
- `main-left` / `main-right` — 메인 CPU/GPU 위젯 바로 왼쪽/오른쪽에 붙여 배치합니다.
- `custom` — 작업표시줄 왼쪽 끝에서 `x`(논리 px) 위치에 자유 배치합니다. (예: 왼쪽에 기기 상태 플러그인, 오른쪽에 메인 위젯)

플러그인 창은 작업표시줄과 같은 수직 중앙에 놓이며, 같은 위치에 여러 플러그인이 있으면 서로 겹치지 않게 순서대로 쌓입니다.

### 3. 플러그인 프로토콜 v1

플러그인은 호스트(Taskbar SysMon 에이전트)가 한 번 실행해 계속 유지하는 **상주 프로세스**입니다. `stdout`으로 UTF-8 텍스트 줄을 출력하면 호스트가 읽어 최신 상태를 작업표시줄에 표시합니다.

- 한 번의 갱신은 `ITEM|...` 줄 여러 개와 `END` 줄로 끝냅니다.
- `END`를 받으면 그 블록 전체가 새 상태로 교체됩니다. 빈 블록(`END`만)은 표시를 지웁니다.
- 출력은 버퍼링되지 않도록 매 블록 후 `flush` 하는 것이 좋습니다.
- `stderr` 출력은 무시됩니다.
- 호스트는 플러그인 종료 시 `stdin`에 `QUIT\n`을 보내고, 응답이 없으면 0.8초 뒤 종료합니다. 플러그인은 `stdin`에 데이터가 오면 종료하면 됩니다(선택 사항).
- 플러그인이 비정상 종료되면 2초부터 최대 30초까지 백오프로 자동 재시작합니다.

#### ITEM 형식

```text
ITEM|<icon>|<tone>|<label>|<value>
END
```

예:

```text
ITEM|headset|warn|QCY H3 Pro|40%
ITEM|keyboard|good|AULA F87 PRO|96%
ITEM|mouse|good|DAREU A950 Air|75%
END
```

- `icon`: `headset`, `keyboard`, `mouse`, `disk`, `battery`, `gamepad`, `dot`(또는 `none`). 알 수 없는 값은 점 아이콘으로 표시됩니다.
- `tone`: `good`(민트), `warn`(호박색), `high`(주황), `critical`(빨강), `neutral`(밝은 회색)
- `label`: 표시 이름 (최대 63자)
- `value`: 표시 값 (최대 31자, 예: `40%`, `96%`, `1.2TB`)
- 한 플러그인당 최대 16개 아이템, 전체 플러그인 최대 8개까지 표시합니다. (2줄 표시 모드에서는 2개씩 한 칸으로 묶여 옆으로 나열됩니다.)
- `|` 문자는 필드 구분자이므로 label/value 안에 넣지 마세요.

### 4. 플러그인 작성 예

#### 예 1: PowerShell (간단한 시계)

`%LOCALAPPDATA%\TaskbarSysMon\plugins\clock.ps1`:

```powershell
while ($true) {
    $text = (Get-Date -Format 'HH:mm')
    [Console]::Out.Write("ITEM|dot|neutral|Time|$text`nEND`n")
    [Console]::Out.Flush()
    Start-Sleep -Seconds 5
}
```

`%LOCALAPPDATA%\TaskbarSysMon\plugins\clock.ini`:

```ini
[plugin]
id=clock
name=Clock
enabled=1
command=powershell.exe
args=-NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File "C:\Users\<사용자>\AppData\Local\TaskbarSysMon\plugins\clock.ps1"
anchor=main-right
order=110
```

> PowerShell을 플러그인으로 쓸 때는 `-WindowStyle Hidden`으로 콘솔 창이 뜨지 않게 하세요.

#### 예 2: C++ (기본 제공 예제 `sample_plugin.cpp`)

실제 예제는 [`native/plugins/sample_plugin.cpp`](../native/plugins/sample_plugin.cpp)에 있습니다. `GetDiskFreeSpaceExW`로 시스템 드라이브 사용률을 읽어 `disk` 아이콘과 `good/warn/critical` 톤으로 출력합니다. 빌드하면 `TaskbarSysMonPluginSample.exe`가 생성되고, 함께 배포되는 `disk.ini`가 `main-right`에 배치합니다.

#### 예 3: 무선 마우스 배터리 플러그인 (실제 HID 예제)

실제 동작하는 HID 배터리 예제는 [`native/plugins/mouse_battery_plugin.cpp`](../native/plugins/mouse_battery_plugin.cpp)이며, 빌드하면 `TaskbarSysMonPluginMouseBattery.exe`가 됩니다. 함께 배포되는 `mouse.ini`는 작업표시줄 오른쪽 슬롯(앱 아이콘과 트레이 사이)에 배치합니다.

```ini
[plugin]
id=mouse
name=Mouse battery
devices=Attack Shark X11, VXE R1 Pro Max
enabled=1
command=TaskbarSysMonPluginMouseBattery.exe
args=
anchor=right
x=0
order=90
```

지원 기기:

| 기기 | 관리 프로그램 | HID 식별 | 읽기 방식 |
|---|---|---|---|
| Attack Shark X11 (`X11 Mouse`) | X11 Mouse | `VID_1D57` / `PID_FA60`, 컬렉션 `MI_02 Col03` (Usage Page `0x0A`) | 5바이트 입력 보고서 `03 55 40 <충전> <배터리 %>`를 계속 수신 |
| VXE Dragonfly R1 Pro Max ("잠자리 마우스") | ATK HUB | `VID_3554` / `PID_F58A`, 컬렉션 `MI_01 Col05` (`0xFF02` / usage 2) | Report ID `0x08` COMPX 명령 `0x03`(온라인) → `0x01`(세션) → `0x04`(배터리) 질의 |

출력 예:

```text
ITEM|mouse|good|Attack Shark X11|100%
ITEM|mouse|good|VXE R1 Pro Max|95%
END
```

- 배터리 잔량은 `good`(50% 이상 또는 충전 중) / `warn`(25% 이상) / `high`(10% 이상) / `critical`(10% 미만) 톤으로 표시합니다.
- X11 마우스는 `X11 Mouse` 프로그램을 실행하지 않아도 리시버가 주기적으로 배터리 보고서를 보내므로 읽을 수 있습니다.
- VXE 마우스는 20초마다 읽기 전용 명령만 보내며, ATK HUB가 실행 중이어도 동작합니다. 다만 ATK HUB와 HID 입력 보고서를 공유하므로 응답이 늦어질 수 있어 재시도합니다. 마우스가 절전/오프라인이거나 응답이 없으면 마지막으로 읽은 값을 유지하고 0%로 표시하지 않습니다.
- 기기를 찾지 못하면 해당 항목은 출력하지 않으며, 두 기기가 모두 없으면 빈 블록(`END`)만 출력해 작업표시줄에 아무것도 표시하지 않습니다.
- 소스의 HID 질의는 모두 읽기 전용(온라인 확인·세션 읽기·배터리 조회)이며 설정 변경·펌웨어·페어링 명령은 보내지 않습니다.
- 작업표시줄에 짧게 표시하려면 설정 → 플러그인 탭의 **작업표시줄 표시 설정**에서 `Mouse battery`를 고른 뒤, 예를 들어 작업표시줄 이름을 `X11, VXE R1`로 입력하고 **작게 표시 (컴팩트)** 를 켜면 됩니다.

#### 예 4: 다른 기기 배터리 플러그인으로 확장 (응용)

블루투스/USB 기기의 배터리 잔량을 읽는 프로그램을 만든다면 프로토콜 출력만 다음과 같이 하면 됩니다.

```text
ITEM|headset|warn|QCY H3 Pro|40%
ITEM|keyboard|good|AULA F87 PRO|96%
ITEM|mouse|good|DAREU A950 Air|75%
END
```

`anchor=custom`, `x=120` 정도로 두거나 설정 → 플러그인 탭에서 위치를 `직접 지정 (x)`로 고르면 메인 CPU/GPU 위젯과 떨어진 곳에 기기 상태를 배치할 수 있습니다. `mouse_battery_plugin.cpp`의 HID 열거·오버랩 입출력 코드를 기기 프로토콜에 맞게 바꿔 쓰면 됩니다.

#### 예 5: 디스크 읽기/쓰기 속도 플러그인 (`disk_io_plugin.cpp`)

[`native/plugins/disk_io_plugin.cpp`](../native/plugins/disk_io_plugin.cpp)는 Windows PDH 카운터(`\PhysicalDisk(*)\Disk Read Bytes/sec`, `Disk Write Bytes/sec`)로 물리 디스크들의 읽기·쓰기 속도를 읽습니다. 기본으로 모든 물리 디스크(최대 8개)를 항목으로 출력하며, 설정 → 플러그인 → `항목 선택`에서 표시할 디스크만 체크해 켤 수 있습니다. 함께 배포되는 `disk_io.ini`는 기본으로 꺼져(`enabled=0`) 있으며, 설정 → 플러그인 탭에서 체크하면 켜집니다.

```ini
[plugin]
id=diskio
name=Disk I/O
devices=Disk read/write speed
enabled=0
command=TaskbarSysMonPluginDiskIO.exe
args=
anchor=right
x=0
order=110
stack=1
```

- 기본(`args=`)은 모든 물리 디스크를 출력합니다. 설정 → 플러그인 → `편집할 플러그인`에서 `Disk I/O`를 고르고 `항목 선택`을 눌러 원하는 디스크만 체크하세요.
- `args=-disk C:` / `args=-disk 0` — 특정 디스크만 출력하도록 미리 좁힐 수도 있습니다.
- `stack=1`이면 2줄 표시: **위 = 쓰기(W)**, **아래 = 읽기(R)**. 설정 → 플러그인 탭의 `2줄 표시`를 끄면 양옆(가로) 배치가 됩니다.
- 라벨에 `Disk 4 (C:)`처럼 디스크 번호와 드라이브 문자가 표시됩니다.
- 출력 예 (모든 디스크를 출력하며, 선택한 디스크의 항목만 작업표시줄에 표시됨):

```text
ITEM|disk|good|Disk 4 (C:)|W 19.4 MB/s
ITEM|disk|good|Disk 4 (C:)|R 111.2 KB/s
ITEM|disk|good|Disk 3 (F:)|W 0 B/s
ITEM|disk|good|Disk 3 (F:)|R 0 B/s
END
```

#### 예 6: 네트워크 업/다운 속도 플러그인 (`network_io_plugin.cpp`)

[`native/plugins/network_io_plugin.cpp`](../native/plugins/network_io_plugin.cpp)는 `GetIfTable2`로 활성 LAN/Wi-Fi 어댑터들의 바이트 카운터를 읽어 업로드·다운로드 속도를 표시합니다. 기본으로 모든 활성 LAN/Wi-Fi 어댑터(최대 8개)를 항목으로 출력하며, 설정 → 플러그인 → `항목 선택`에서 표시할 어댑터만 체크해 켤 수 있습니다. `network_io.ini`도 기본 꺼짐입니다.

```ini
[plugin]
id=networkio
name=Network I/O
devices=LAN/WiFi speed
enabled=0
command=TaskbarSysMonPluginNetworkIO.exe
args=
anchor=right
x=0
order=120
stack=1
```

- 기본(`args=`)은 모든 활성 LAN/Wi-Fi 어댑터를 출력합니다. 설정 → 플러그인 → `편집할 플러그인`에서 `Network I/O`를 고르고 `항목 선택`을 눌러 원하는 어댑터(예: `WiFi (Wi-Fi)`, `LAN (이더넷)`)만 체크하세요.
- `args=-adapter "Wi-Fi"` — 어댑터 별칭(예: `Wi-Fi`, `Ethernet`, `이더넷`) 또는 설명의 일부로 미리 좁힙니다. (대소문자 구분 없음)
- `args=-adapter 12` — 인터페이스 인덱스로 미리 좁힙니다.
- 라벨은 `LAN (...)` 또는 `WiFi (...)`로 연결 종류를 구분합니다.
- `stack=1`이면 2줄 표시: **위 = 업로드(↑)**, **아래 = 다운로드(↓)**. `2줄 표시`를 끄면 양옆 배치.
- 출력 예 (모든 어댑터를 출력하며, 선택한 어댑터의 항목만 작업표시줄에 표시됨):

```text
ITEM|dot|good|LAN (Ethernet)|↑ 0.3 MB/s
ITEM|dot|good|LAN (Ethernet)|↓ 1.2 MB/s
ITEM|dot|good|WiFi (Wi-Fi)|↑ 0 B/s
ITEM|dot|good|WiFi (Wi-Fi)|↓ 0 B/s
END
```

- 출력할 어댑터가 없으면 아무것도 표시하지 않습니다.

### 6. 커뮤니티 플러그인 / 제출

사용자가 만든 플러그인을 GitHub에 제출하고 공유할 수 있습니다.

- **커뮤니티 플러그인 안내·제출 규칙**: [`community-plugins/README.md`](../community-plugins/README.md)
- **간단 제출 (GitHub Issue)**: [Plugin submission 이슈 열기](https://github.com/newclear-ui/taskbar-sysmon/issues/new?template=plugin-submission.yml) — 소스와 `plugin.ini`를 `.zip`으로 첨부하거나 공개 저장소·gist 링크를 남깁니다. (GitHub 계정 필요)
- **Pull Request 제출**: 저장소를 fork한 뒤 `community-plugins/<plugin-id>/`에 `plugin.ini`, 소스, `README.md`를 추가하고 PR을 엽니다.
- **커뮤니티 목록**: 이 문서 맨 위의 [Community plugins / 사용자 제작 플러그인](#community-plugins--사용자-제작-플러그인) 표와 [`community-plugins/`](../community-plugins) 폴더에서 확인할 수 있습니다.

### 7. 설정 → 플러그인 탭

- **감지된 플러그인**: 현재 `.ini` 설정을 읽어 이름·ID·배치 위치를 체크박스 목록으로 표시합니다.
  - 체크하면 켜짐, 체크를 끄면 꺼짐이며 약 2초 내에 적용됩니다.
  - 켜기/끄기 설정은 `HKCU\Software\TaskbarSysMon\Plugins`에 플러그인 ID별 값으로 저장되어 `.ini`의 `enabled`보다 우선합니다. (앱 폴더에 설치된 기본 플러그인도 설정에서 끌 수 있습니다.)
- **작업표시줄 표시 설정**: `편집할 플러그인`에서 플러그인을 고른 뒤 아래 값을 바꾸고 `적용` 또는 `확인`을 누릅니다. 변경은 약 2초 내에 작업표시줄에 반영됩니다.
  - **작게 표시 (컴팩트)**: 플러그인 스트립의 높이·아이콘·글자를 작게 표시합니다. (`HKCU\Software\TaskbarSysMon\PluginCompact`)
  - **2줄 표시**: 항목이 2개인 플러그인을 위/아래 2줄로 표시합니다. 끄면 한 줄 양옆(가로) 배치입니다. (`HKCU\Software\TaskbarSysMon\PluginStack`)
  - **위치**: `왼쪽 (날씨 옆)`, `오른쪽 (트레이 옆)`, `메인 왼쪽`, `메인 오른쪽`, `직접 지정 (x)` 중에서 선택합니다. (`HKCU\Software\TaskbarSysMon\PluginAnchor`)
  - **X(px)**: 위치가 `직접 지정 (x)`일 때 작업표시줄 왼쪽 끝에서의 오프셋(논리 px)입니다. 다른 위치에서는 비활성화됩니다. (`HKCU\Software\TaskbarSysMon\PluginX`)
  - **작업표시줄 이름**: 플러그인이 내보내는 `ITEM`의 `label`을 대신합니다. 비우면 플러그인이 보낸 원래 이름을 사용합니다. 항목이 여러 개면 쉼표로 구분해 순서대로 지정합니다. (예: `X11, VXE R1`) (`HKCU\Software\TaskbarSysMon\PluginNames`)
  - **항목 선택**: 플러그인이 현재 출력 중인 항목(디스크, 네트워크 어댑터, 기기 등) 목록을 체크박스로 보여줍니다. 체크한 항목(같은 라벨을 가진 W/R·↑/↓ 쌍 포함)만 작업표시줄에 표시됩니다. 모두 체크하면 제한을 지우고, 일부만 체크하면 그 목록을 `HKCU\Software\TaskbarSysMon\PluginItems`(REG_MULTI_SZ)에 저장합니다. 플러그인을 먼저 켜야 항목 목록이 나타납니다.
- **플러그인 폴더 열기**: `%LOCALAPPDATA%\TaskbarSysMon\plugins` 폴더를 엽니다. 여기에 `.ini`와 실행 파일을 넣으면 2초 내에 자동으로 감지됩니다.
- **새로고침**: 목록을 다시 읽습니다.
- **사용 설명서**: 이 문서를 GitHub에서 엽니다.
- **갤러리**: 공식·커뮤니티 플러그인을 스크린샷과 함께 모아 둔 [`docs/plugin-gallery.md`](plugin-gallery.md)를 GitHub에서 엽니다.
- **커뮤니티**: [`community-plugins/README.md`](../community-plugins/README.md)를 GitHub에서 엽니다. (플러그인 제출 방법·규칙)

### 8. 주의 사항

- 플러그인은 사용자 권한으로 실행됩니다. 관리자 권한이 필요한 작업은 하지 마세요.
- 플러그인은 종료될 때까지 계속 실행되므로 루프 안에서 무거운 작업을 반복하지 말고, `Sleep`으로 갱신 간격을 두세요(권장 2~10초).
- 콘솔 창이 뜨지 않도록 `WIN32`/숨김 실행으로 빌드하거나 `CREATE_NO_WINDOW` 방식으로 동작하게 만드세요.
- 다른 프로그램/파일을 삭제하거나 시스템 설정을 바꾸는 플러그인은 만들지 마세요.

---

## English

### 1. Plugin folder and config file

Plugin definitions are `.ini` files loaded from:

- User folder: `%LOCALAPPDATA%\TaskbarSysMon\plugins\*.ini`
- App folder (bundled examples): `<install dir>\plugins\*.ini` (e.g. `C:\Program Files\TaskbarSysMon\plugins`, includes `disk.ini` and `mouse.ini`)

Example (`disk.ini`):

```ini
[plugin]
id=disk
name=Disk
enabled=1
command=TaskbarSysMonPluginSample.exe
args=
anchor=main-right
x=0
order=100
```

| Key | Description |
|---|---|
| `id` | Unique plugin ID (max 31 chars). Defaults to the file name |
| `name` | Display name in the Settings plugin list (max 47 chars) |
| `devices` | (optional) Device/model names shown next to the plugin in the Settings list; comma-separated (max 80 chars) |
| `enabled` | `1` on, `0` off (default 1) |
| `command` | Executable path. Relative paths resolve from the `.ini` folder; `%ENV%` variables are expanded |
| `args` | Optional command-line arguments |
| `anchor` | Placement: `left`, `right`, `main-left`, `main-right`, `custom` (default `main-right`) |
| `x` | For `anchor=custom`: offset from the taskbar left in logical px (scaled by DPI) |
| `order` | Sort order within the same anchor (smaller first) |

Placement (`anchor`, `x`), the taskbar display name and compact size can also be changed per plugin in Settings → **Plugins**. Those settings are stored as registry overrides and take precedence over the `.ini` values.

### 2. Placement (`anchor`)

- `left` — left taskbar slot (after weather/widgets, before the Start button); moves right of the main capsule if the main widget also uses the left slot. Falls back to the right slot if the left slot has no room.
- `right` — right slot (between app icons and the tray). If the slot has no room, the plugin falls back to the left slot instead of covering app icons; if neither slot has room it is hidden rather than covering the taskbar.
- `main-left` / `main-right` — attached directly to the left/right of the main CPU/GPU widget.
- `custom` — free placement at `x` logical px from the taskbar left edge (e.g. put a device-status plugin on the left and the main widget elsewhere).

All plugin windows are vertically centered on the taskbar and avoid overlapping each other.

### 3. Plugin protocol v1

A plugin is a **persistent process** started once by the host (Taskbar SysMon agent). It writes UTF-8 text lines to `stdout`; the host renders the latest items on the taskbar.

- Wrap each update in one or more `ITEM|...` lines followed by `END`.
- Receiving `END` atomically replaces the displayed block. An empty block (just `END`) clears the plugin.
- Flush stdout after each block.
- `stderr` is ignored.
- On shutdown the host writes `QUIT\n` to `stdin` and terminates the process after 0.8 s if it has not exited. Reading stdin and exiting on input is optional.
- If a plugin exits unexpectedly, the host restarts it with a 2 s → 30 s backoff.

#### ITEM format

```text
ITEM|<icon>|<tone>|<label>|<value>
END
```

Example:

```text
ITEM|headset|warn|QCY H3 Pro|40%
ITEM|keyboard|good|AULA F87 PRO|96%
ITEM|mouse|good|DAREU A950 Air|75%
END
```

- `icon`: `headset`, `keyboard`, `mouse`, `disk`, `battery`, `gamepad`, `dot` (or `none`). Unknown names render as a dot.
- `tone`: `good` (mint), `warn` (amber), `high` (orange), `critical` (red), `neutral` (light gray)
- `label`: display label (max 63 chars)
- `value`: display value (max 31 chars, e.g. `40%`, `96%`, `1.2TB`)
- Max 16 items per plugin, max 8 plugins total. (In 2-row mode, items are grouped in pairs and shown as side-by-side 2-row columns.)
- Do not use `|` inside label/value fields (it is the field separator).

### 4. Plugin authoring examples

#### Example 1: PowerShell (simple clock)

`%LOCALAPPDATA%\TaskbarSysMon\plugins\clock.ps1`:

```powershell
while ($true) {
    $text = (Get-Date -Format 'HH:mm')
    [Console]::Out.Write("ITEM|dot|neutral|Time|$text`nEND`n")
    [Console]::Out.Flush()
    Start-Sleep -Seconds 5
}
```

`%LOCALAPPDATA%\TaskbarSysMon\plugins\clock.ini`:

```ini
[plugin]
id=clock
name=Clock
enabled=1
command=powershell.exe
args=-NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File "C:\Users\<user>\AppData\Local\TaskbarSysMon\plugins\clock.ps1"
anchor=main-right
order=110
```

> Use `-WindowStyle Hidden` with PowerShell so no console window appears.

#### Example 2: C++ (bundled sample `sample_plugin.cpp`)

The real example lives in [`native/plugins/sample_plugin.cpp`](../native/plugins/sample_plugin.cpp). It reads the system drive usage with `GetDiskFreeSpaceExW`, emits the `disk` icon with `good/warn/critical` tones, and is built as `TaskbarSysMonPluginSample.exe`. The bundled `disk.ini` places it at `main-right`.

#### Example 3: Wireless mouse battery plugin (real HID example)

The real HID battery example lives in [`native/plugins/mouse_battery_plugin.cpp`](../native/plugins/mouse_battery_plugin.cpp) and builds as `TaskbarSysMonPluginMouseBattery.exe`. The bundled `mouse.ini` places it in the right taskbar slot (between app icons and the tray):

```ini
[plugin]
id=mouse
name=Mouse battery
devices=Attack Shark X11, VXE R1 Pro Max
enabled=1
command=TaskbarSysMonPluginMouseBattery.exe
args=
anchor=right
x=0
order=90
```

Supported devices:

| Device | Management app | HID identity | How it is read |
|---|---|---|---|
| Attack Shark X11 (`X11 Mouse`) | X11 Mouse | `VID_1D57` / `PID_FA60`, `MI_02 Col03` collection (Usage Page `0x0A`) | Continuously listens to the 5-byte input report `03 55 40 <charging> <battery %>` |
| VXE Dragonfly R1 Pro Max ("dragonfly mouse" / 잠자리 마우스) | ATK HUB | `VID_3554` / `PID_F58A`, `MI_01 Col05` collection (`0xFF02` / usage 2) | Report ID `0x08` COMPX queries: `0x03` online → `0x01` session read → `0x04` battery level |

Output example:

```text
ITEM|mouse|good|Attack Shark X11|100%
ITEM|mouse|good|VXE R1 Pro Max|95%
END
```

- Tones: `good` (>=50% or charging), `warn` (>=25%), `high` (>=10%), `critical` (<10%).
- The X11 mouse receiver sends its battery report periodically even when the X11 Mouse app is not running, so the plugin can read it directly.
- The VXE mouse is polled every 20 seconds with read-only commands. It works while ATK HUB is running, but ATK HUB shares the same HID input reports; the plugin retries when a response is late. If the mouse is asleep/offline or does not answer, the last known reading is kept instead of showing 0%.
- If a device is not found, its item is omitted. If neither device is found, the plugin emits an empty block (`END`) so nothing is shown on the taskbar.
- All HID queries are read-only (online check, session read, battery query). The plugin never sends configuration, firmware, pairing or reset commands.
- To make the taskbar label shorter, open Settings → Plugins → **Taskbar display**, select `Mouse battery`, enter e.g. `X11, VXE R1` as the taskbar name, and enable **Compact size**.

#### Example 4: Extending to other device battery plugins (concept)

A plugin that reads battery levels for Bluetooth/USB devices only needs to output:

```text
ITEM|headset|warn|QCY H3 Pro|40%
ITEM|keyboard|good|AULA F87 PRO|96%
ITEM|mouse|good|DAREU A950 Air|75%
END
```

Use `anchor=custom` and `x=120` (or choose `Custom (x)` in Settings → Plugins) to place it in a separate taskbar area away from the main CPU/GPU widget. The HID enumeration and overlapped I/O helpers in `mouse_battery_plugin.cpp` can be reused for other device protocols.

#### Example 5: Disk read/write speed plugin (`disk_io_plugin.cpp`)

[`native/plugins/disk_io_plugin.cpp`](../native/plugins/disk_io_plugin.cpp) reads Windows PDH counters (`\PhysicalDisk(*)\Disk Read Bytes/sec`, `Disk Write Bytes/sec`) for the physical disks. By default it emits every physical disk (up to 8 disks) as items; choose which disk(s) to show via Settings → Plugins → `Items...`. The bundled `disk_io.ini` is off by default (`enabled=0`); enable it in Settings → Plugins.

```ini
[plugin]
id=diskio
name=Disk I/O
devices=Disk read/write speed
enabled=0
command=TaskbarSysMonPluginDiskIO.exe
args=
anchor=right
x=0
order=110
stack=1
```

- Default (`args=`) emits all physical disks. In Settings → Plugins, select `Disk I/O` in `Plugin` and click `Items...` to check only the disk(s) you want.
- `args=-disk C:` / `args=-disk 0` optionally pre-filter to one disk by drive letter or physical disk number.
- `stack=1` shows 2 rows: **top = write (W)**, **bottom = read (R)**. Turn off `2 rows` in Settings → Plugins for side-by-side layout. Multiple selected disks are shown as side-by-side 2-row columns.
- The label shows the disk number and drive letters, e.g. `Disk 4 (C:)`.
- Example output (all disks are emitted; only the selected disks are rendered on the taskbar):

```text
ITEM|disk|good|Disk 4 (C:)|W 19.4 MB/s
ITEM|disk|good|Disk 4 (C:)|R 111.2 KB/s
ITEM|disk|good|Disk 3 (F:)|W 0 B/s
ITEM|disk|good|Disk 3 (F:)|R 0 B/s
END
```

#### Example 6: Network upload/download speed plugin (`network_io_plugin.cpp`)

[`native/plugins/network_io_plugin.cpp`](../native/plugins/network_io_plugin.cpp) uses `GetIfTable2` to read byte counters for active LAN/Wi-Fi adapters and shows upload/download speed. By default it emits every active LAN/Wi-Fi adapter (up to 8 adapters) as items; choose which adapter(s) to show via Settings → Plugins → `Items...`. `network_io.ini` is also off by default.

```ini
[plugin]
id=networkio
name=Network I/O
devices=LAN/WiFi speed
enabled=0
command=TaskbarSysMonPluginNetworkIO.exe
args=
anchor=right
x=0
order=120
stack=1
```

- Default (`args=`) emits all active LAN/Wi-Fi adapters. In Settings → Plugins, select `Network I/O` in `Plugin` and click `Items...` to check only the adapter(s) you want (e.g. `WiFi (Wi-Fi)`, `LAN (Ethernet)`).
- `args=-adapter "Wi-Fi"` — optionally pre-filter by adapter alias (e.g. `Wi-Fi`, `Ethernet`) or description substring (case-insensitive).
- `args=-adapter 12` — optionally pre-filter by interface index.
- The label starts with `LAN (...)` or `WiFi (...)` so the connection type is clear.
- `stack=1` shows 2 rows: **top = upload (↑)**, **bottom = download (↓)**. Turn off `2 rows` for side-by-side layout. Multiple selected adapters are shown as side-by-side 2-row columns.
- Example output (all adapters are emitted; only the selected adapters are rendered on the taskbar):

```text
ITEM|dot|good|LAN (Ethernet)|↑ 0.3 MB/s
ITEM|dot|good|LAN (Ethernet)|↓ 1.2 MB/s
ITEM|dot|good|WiFi (Wi-Fi)|↑ 0 B/s
ITEM|dot|good|WiFi (Wi-Fi)|↓ 0 B/s
END
```

- If no adapter is available, nothing is shown.

### 6. Community plugins / submissions

You can share plugins you made on GitHub.

- **Community plugin guide and rules**: [`community-plugins/README.md`](../community-plugins/README.md)
- **Easy submission (GitHub Issue)**: [Open a Plugin submission issue](https://github.com/newclear-ui/taskbar-sysmon/issues/new?template=plugin-submission.yml) — attach a `.zip` with source + `plugin.ini`, or link to a public repo/gist. (GitHub account required)
- **Pull request**: fork the repo, add `plugin.ini`, source and `README.md` under `community-plugins/<plugin-id>/`, then open a PR.
- **Community list**: see the [Community plugins table](#community-plugins--사용자-제작-플러그인) at the top of this document and the [`community-plugins/`](../community-plugins) folder.

### 7. Settings → Plugins tab

- **Detected plugins**: checkable list of discovered `.ini` configs with name/ID/placement.
  - Checked = on, unchecked = off; changes apply within ~2 seconds.
  - The on/off choice is stored per plugin ID under `HKCU\Software\TaskbarSysMon\Plugins` and overrides `enabled` in the `.ini` (so bundled plugins in the app folder can be disabled too).
- **Taskbar display**: choose a plugin in `Plugin`, edit the values below, then click `Apply` or `OK`. Changes appear on the taskbar within ~2 seconds.
  - **Compact size**: draws the plugin strip with a smaller height, icon and text. (`HKCU\Software\TaskbarSysMon\PluginCompact`)
  - **2 rows**: stacks the first two items of a plugin vertically (first item top, second item bottom). Turn off for single-row side-by-side layout. (`HKCU\Software\TaskbarSysMon\PluginStack`)
  - **Position**: choose `Left (weather side)`, `Right (tray side)`, `Main left`, `Main right`, or `Custom (x)`. (`HKCU\Software\TaskbarSysMon\PluginAnchor`)
  - **X(px)**: offset from the taskbar left edge in logical px when Position is `Custom (x)`; disabled for the other positions. (`HKCU\Software\TaskbarSysMon\PluginX`)
  - **Taskbar name**: replaces the `label` of items emitted by the plugin. Leave empty to use the plugin's own labels. For multiple items, separate names with commas in item order, e.g. `X11, VXE R1`. (`HKCU\Software\TaskbarSysMon\PluginNames`)
  - **Items...**: shows a checkbox list of items currently emitted by the plugin (disks, network adapters, devices, ...). Only checked items (including both rows of a W/R or ↑/↓ pair sharing the same label) are shown on the taskbar. Checking all clears the filter; checking a subset stores it under `HKCU\Software\TaskbarSysMon\PluginItems` (REG_MULTI_SZ). Enable the plugin first so its items appear in the list.
- **Open plugins folder**: opens `%LOCALAPPDATA%\TaskbarSysMon\plugins`. New `.ini` files are detected within ~2 seconds.
- **Refresh**: reloads the list.
- **Guide**: opens this document on GitHub.
- **Gallery**: opens [`docs/plugin-gallery.md`](plugin-gallery.md) on GitHub (official + community plugins with screenshots).
- **Community**: opens [`community-plugins/README.md`](../community-plugins/README.md) on GitHub (plugin submission rules and checklist).

### 8. Notes

- Plugins run with normal user privileges. Do not perform admin-only actions.
- Plugins stay alive; keep loops light and sleep 2–10 seconds between updates.
- Avoid visible console windows (build as `WIN32`/hidden process or equivalent).
- Do not write plugins that delete files or change system settings.
