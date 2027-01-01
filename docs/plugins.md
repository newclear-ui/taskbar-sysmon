# Plugins / 플러그인 사용·작성 설명서

Taskbar SysMon plugins are persistent external processes that publish small status items to the taskbar. Each plugin can be placed independently from the main CPU/GPU capsule (`left`, `right`, `main-left`, `main-right`, or `custom`). The bundled `TaskbarSysMonPluginSample.exe` (disk usage) is a minimal working example.

한국어 설명이 먼저 나오고, English guide follows below.

---

## 한국어

### 1. 플러그인 폴더와 설정 파일

플러그인 설정은 `.ini` 파일로 다음 폴더에서 읽습니다.

- 사용자 폴더: `%LOCALAPPDATA%\TaskbarSysMon\plugins\*.ini`
- 앱 폴더(기본 예제): `<설치 경로>\plugins\*.ini` (예: `C:\Program Files\TaskbarSysMon\plugins`)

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
| `enabled` | `1` 켜짐, `0` 꺼짐 (기본 1) |
| `command` | 실행 파일 경로. 상대 경로는 `.ini` 파일이 있는 폴더 기준이며 환경 변수(`%...%`) 확장 지원 |
| `args` | 실행 인자 (선택) |
| `anchor` | 배치 위치: `left`, `right`, `main-left`, `main-right`, `custom` (기본 `main-right`) |
| `x` | `anchor=custom`일 때 작업표시줄 왼쪽 끝에서의 오프셋(논리 px, DPI 배율 적용) |
| `order` | 같은 위치에서 정렬 순서 (작은 값이 먼저) |

### 2. 배치 위치 (`anchor`)

- `left` — 작업표시줄 왼쪽 슬롯(날씨/위젯 오른쪽). 메인 위젯이 왼쪽에 있으면 겹치지 않게 그 오른쪽으로 밀립니다.
- `right` — 오른쪽 슬롯(앱 아이콘과 트레이 사이). 공간이 부족하면 왼쪽으로 밀거나 겹치지 않게 재배치됩니다.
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
- 한 플러그인당 최대 8개 아이템, 전체 플러그인 최대 8개까지 표시합니다.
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

#### 예 3: 기기 배터리 플러그인 (응용)

블루투스/USB 기기의 배터리 잔량을 읽는 프로그램을 만든다면 프로토콜 출력만 다음과 같이 하면 됩니다.

```text
ITEM|headset|warn|QCY H3 Pro|40%
ITEM|keyboard|good|AULA F87 PRO|96%
ITEM|mouse|good|DAREU A950 Air|75%
END
```

그리고 `anchor=custom`, `x=120` 정도로 두면 메인 CPU/GPU 위젯과 떨어진 왼쪽 영역에 기기 상태를 배치할 수 있습니다.

### 5. 설정 → 플러그인 탭

- **감지된 플러그인**: 현재 `.ini` 설정을 읽어 이름·ID·배치 위치를 체크박스 목록으로 표시합니다.
  - 체크하면 켜짐, 체크를 끄면 꺼짐이며 약 2초 내에 적용됩니다.
  - 켜기/끄기 설정은 `HKCU\Software\TaskbarSysMon\Plugins`에 플러그인 ID별 값으로 저장되어 `.ini`의 `enabled`보다 우선합니다. (앱 폴더에 설치된 기본 플러그인도 설정에서 끌 수 있습니다.)
- **플러그인 폴더 열기**: `%LOCALAPPDATA%\TaskbarSysMon\plugins` 폴더를 엽니다. 여기에 `.ini`와 실행 파일을 넣으면 2초 내에 자동으로 감지됩니다.
- **새로고침**: 목록을 다시 읽습니다.
- **사용 설명서**: 이 문서를 GitHub에서 엽니다.

### 6. 주의 사항

- 플러그인은 사용자 권한으로 실행됩니다. 관리자 권한이 필요한 작업은 하지 마세요.
- 플러그인은 종료될 때까지 계속 실행되므로 루프 안에서 무거운 작업을 반복하지 말고, `Sleep`으로 갱신 간격을 두세요(권장 2~10초).
- 콘솔 창이 뜨지 않도록 `WIN32`/숨김 실행으로 빌드하거나 `CREATE_NO_WINDOW` 방식으로 동작하게 만드세요.
- 다른 프로그램/파일을 삭제하거나 시스템 설정을 바꾸는 플러그인은 만들지 마세요.

---

## English

### 1. Plugin folder and config file

Plugin definitions are `.ini` files loaded from:

- User folder: `%LOCALAPPDATA%\TaskbarSysMon\plugins\*.ini`
- App folder (bundled sample): `<install dir>\plugins\*.ini` (e.g. `C:\Program Files\TaskbarSysMon\plugins`)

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
| `enabled` | `1` on, `0` off (default 1) |
| `command` | Executable path. Relative paths resolve from the `.ini` folder; `%ENV%` variables are expanded |
| `args` | Optional command-line arguments |
| `anchor` | Placement: `left`, `right`, `main-left`, `main-right`, `custom` (default `main-right`) |
| `x` | For `anchor=custom`: offset from the taskbar left in logical px (scaled by DPI) |
| `order` | Sort order within the same anchor (smaller first) |

### 2. Placement (`anchor`)

- `left` — left taskbar slot (after weather/widgets); moves right of the main capsule if the main widget also uses the left slot.
- `right` — right slot (between app icons and the tray); shifted left automatically to avoid overlap.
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
- Max 8 items per plugin, max 8 plugins total.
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

#### Example 3: Device battery plugin (concept)

A plugin that reads battery levels for Bluetooth/USB devices only needs to output:

```text
ITEM|headset|warn|QCY H3 Pro|40%
ITEM|keyboard|good|AULA F87 PRO|96%
ITEM|mouse|good|DAREU A950 Air|75%
END
```

Use `anchor=custom` and `x=120` (or similar) to place it in a separate taskbar area away from the main CPU/GPU widget.

### 5. Settings → Plugins tab

- **Detected plugins**: checkable list of discovered `.ini` configs with name/ID/placement.
  - Checked = on, unchecked = off; changes apply within ~2 seconds.
  - The on/off choice is stored per plugin ID under `HKCU\Software\TaskbarSysMon\Plugins` and overrides `enabled` in the `.ini` (so bundled plugins in the app folder can be disabled too).
- **Open plugins folder**: opens `%LOCALAPPDATA%\TaskbarSysMon\plugins`. New `.ini` files are detected within ~2 seconds.
- **Refresh**: reloads the list.
- **Plugin guide**: opens this document on GitHub.

### 6. Notes

- Plugins run with normal user privileges. Do not perform admin-only actions.
- Plugins stay alive; keep loops light and sleep 2–10 seconds between updates.
- Avoid visible console windows (build as `WIN32`/hidden process or equivalent).
- Do not write plugins that delete files or change system settings.
