# Community plugins / 사용자 제작 플러그인

Anyone can submit a Taskbar SysMon plugin. Accepted plugins are listed in the **Community plugins** table in [`docs/plugin-gallery.md`](../docs/plugin-gallery.md) and stored under `community-plugins/<plugin-id>/`. You keep credit as the author.

## 한국어

### 제출 방법

1. **간단 제출 (GitHub Issue)**
   - [Plugin submission 이슈 열기](https://github.com/newclear-ui/taskbar-sysmon/issues/new?template=plugin-submission.yml)
   - 양식을 채우고, 소스 코드와 `plugin.ini`를 담은 `.zip` 파일을 이슈에 끌어다 놓거나 공개 저장소·gist 링크를 남깁니다.
   - 관리자가 확인 후 `community-plugins/<plugin-id>/`와 [`docs/plugin-gallery.md`](../docs/plugin-gallery.md) 커뮤니티 목록에 반영합니다.
2. **Pull Request 직접 제출**
   - 저장소를 fork합니다.
   - `community-plugins/<plugin-id>/` 폴더를 만들고 아래 파일을 넣습니다.
     - `plugin.ini` (실제로 동작하는 설정 파일. `command`는 상대 경로 또는 설치 안내)
     - 소스 코드 (예: `plugin.ps1`, `plugin.cpp`, `plugin.py` 등)
     - `README.md` (한국어/English: 기능, 필요한 앱·기기, 설치/복사 방법, 알려진 제한)
     - (선택) 스크린샷 `preview.png`
   - [`docs/plugin-gallery.md`](../docs/plugin-gallery.md)의 **커뮤니티 플러그인 / Community plugins** 표에 한 줄을 추가합니다.
   - Pull Request를 엽니다.

### 제출 전 체크리스트

- [ ] 일반 사용자 권한으로 동작합니다. (관리자 권한, 서비스·드라이버 설치, 시스템 설정 변경 금지)
- [ ] 파일을 삭제하거나 다른 프로그램의 데이터를 변조하지 않습니다.
- [ ] 네트워크 전송·텔레메트리가 있다면 README에 명확히 적었습니다. (권장: 없음)
- [ ] 상주 프로세스로 동작하고, `stdin`의 `QUIT\n` 또는 EOF에서 종료합니다.
- [ ] 콘솔 창이 보이지 않게 실행합니다. (PowerShell은 `-WindowStyle Hidden`, C++은 `WIN32` 하위 시스템 등)
- [ ] 프로토콜 v1을 지킵니다: UTF-8 `ITEM|<icon>|<tone>|<label>|<value>` 줄과 `END`, 필드 안에 `|` 금지, 최대 8개 항목.
- [ ] 폴링 간격은 2~10초 이상으로 두고, 루프 안에서 무거운 작업을 반복하지 않습니다.
- [ ] 소스 코드와 `plugin.ini`를 포함했습니다. **서명되지 않은 미리 빌드된 바이너리만 올리지 마세요.** (부득이한 경우 README에 빌드 방법을 함께 제공)
- [ ] 제출물이 저장소 라이선스(MIT)로 배포되는 것에 동의합니다. (작성자 크레딧 유지)

### 폴더 예시

```text
community-plugins/
  my-plugin/
    plugin.ini
    my-plugin.ps1        # 또는 my-plugin.cpp / my-plugin.py
    README.md
    preview.png          # 선택
```

`plugin.ini` 예:

```ini
[plugin]
id=my-plugin
name=My plugin
devices=Supported device or purpose
enabled=1
command=powershell.exe
args=-NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File "my-plugin.ps1"
anchor=right
x=0
order=120
```

> `community-plugins/`의 플러그인은 앱에 자동 번들되지 않습니다. 사용하려면 `plugin.ini`와 실행 파일/스크립트를 `%LOCALAPPDATA%\TaskbarSysMon\plugins` 폴더에 복사한 뒤 설정 → 플러그인 탭에서 켜면 됩니다. (스크립트의 상대 경로는 `plugin.ini`가 있는 폴더 기준입니다.)

## English

### How to submit

1. **Easy way (GitHub issue)**
   - [Open a Plugin submission issue](https://github.com/newclear-ui/taskbar-sysmon/issues/new?template=plugin-submission.yml)
   - Fill in the form and drag a `.zip` containing the source and `plugin.ini` into the issue, or link to a public repository / gist.
   - A maintainer reviews it and adds it to `community-plugins/<plugin-id>/` and the Community plugins table in [`docs/plugin-gallery.md`](../docs/plugin-gallery.md).
2. **Pull request**
   - Fork this repository.
   - Create `community-plugins/<plugin-id>/` with:
     - `plugin.ini` (a working config; `command` relative to the folder or documented install steps)
     - source code (e.g. `plugin.ps1`, `plugin.cpp`, `plugin.py`, ...)
     - `README.md` (Korean/English: what it does, required apps/devices, how to install/copy, known limits)
     - optional `preview.png`
   - Add one row to the **Community plugins** table in [`docs/plugin-gallery.md`](../docs/plugin-gallery.md).
   - Open the pull request.

### Checklist before submitting

- [ ] Runs with normal user privileges (no admin rights, no service/driver install, no system settings changes).
- [ ] Does not delete files or modify other apps' data.
- [ ] Any network access or telemetry is clearly disclosed in the README. (Best: none)
- [ ] Stays alive as a persistent process and exits on `QUIT\n` from `stdin` or EOF.
- [ ] Shows no visible console window. (PowerShell `-WindowStyle Hidden`, C++ `WIN32` subsystem, etc.)
- [ ] Follows protocol v1: UTF-8 `ITEM|<icon>|<tone>|<label>|<value>` lines followed by `END`, no `|` inside fields, max 8 items.
- [ ] Polling interval is 2–10 seconds or slower; loops stay light.
- [ ] Includes source code and `plugin.ini`. **Do not submit only an unsigned prebuilt binary**; if a binary is unavoidable, include build instructions in the README.
- [ ] You agree that accepted files may be distributed under the repository's MIT license with credit to you.

### Folder example

```text
community-plugins/
  my-plugin/
    plugin.ini
    my-plugin.ps1        # or my-plugin.cpp / my-plugin.py
    README.md
    preview.png          # optional
```

Example `plugin.ini`:

```ini
[plugin]
id=my-plugin
name=My plugin
devices=Supported device or purpose
enabled=1
command=powershell.exe
args=-NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File "my-plugin.ps1"
anchor=right
x=0
order=120
```

> Plugins under `community-plugins/` are not bundled into the installer automatically. To use one, copy its `plugin.ini` and script/executable into `%LOCALAPPDATA%\TaskbarSysMon\plugins`, then enable it in Settings → Plugins. (Relative script paths resolve from the folder containing `plugin.ini`.)
