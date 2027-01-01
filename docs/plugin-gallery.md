# Plugin Gallery / 플러그인 목록

Taskbar SysMon에서 사용할 수 있는 공식·커뮤니티 플러그인을 한눈에 모은 페이지입니다.  
A single place to browse official and community plugins for Taskbar SysMon.

- 사용법·작성법: [`docs/plugins.md`](plugins.md)
- 커뮤니티 제출 안내: [`community-plugins/README.md`](../community-plugins/README.md)
- [플러그인 제출하기 (GitHub Issue)](https://github.com/newclear-ui/taskbar-sysmon/issues/new?template=plugin-submission.yml)

---

## 한국어

### 공식 플러그인 (앱과 함께 배포)

| 플러그인 | 화면 예시 | 표시 내용 | 파일 | 포함 버전 |
|---|---|---|---|---|
| **Disk** | ![Disk](screenshots/plugins/plugin-disk-sample.png) | 시스템 드라이브 사용률 (`C: 81%`) | [소스](../native/plugins/sample_plugin.cpp) · [설정](../native/plugins/disk.ini) | v0.1.7 |
| **Mouse battery** | ![Mouse battery](screenshots/plugins/plugin-mouse-battery.png) | 무선 마우스 배터리 (Attack Shark X11, VXE R1 Pro Max / ATK HUB) | [소스](../native/plugins/mouse_battery_plugin.cpp) · [설정](../native/plugins/mouse.ini) | v0.1.7 |
| **Disk I/O** | ![Disk I/O](screenshots/plugins/plugin-disk-io.png) | 물리 디스크 읽기/쓰기 속도. 2줄 기본(위 쓰기 W, 아래 읽기 R), `항목 선택`으로 디스크 선택 | [소스](../native/plugins/disk_io_plugin.cpp) · [설정](../native/plugins/disk_io.ini) | 다음 릴리스 (`main`) |
| **Network I/O** | ![Network I/O](screenshots/plugins/plugin-network-io.png) | LAN/Wi-Fi 업로드/다운로드 속도. 2줄 기본(위 업로드 ↑, 아래 다운로드 ↓), `항목 선택`으로 어댑터 선택 | [소스](../native/plugins/network_io_plugin.cpp) · [설정](../native/plugins/network_io.ini) | 다음 릴리스 (`main`) |

- 플러그인은 설정 → **플러그인** 탭에서 체크해 켜고, `편집할 플러그인`에서 선택해 `컴팩트`·`2줄 표시`·`위치`·`작업표시줄 이름`·`항목 선택`을 바꿀 수 있습니다.
- `Disk I/O`·`Network I/O`는 기본 비활성(`enabled=0`)입니다. 체크한 뒤 `항목 선택`을 눌러 표시할 디스크/어댑터만 고르세요.

### 커뮤니티 플러그인

다른 사용자가 제출한 플러그인 목록입니다. (아직 등록된 플러그인이 없습니다 — 첫 번째로 등록해 보세요!)

| 플러그인 | 작성자 | 기기 / 용도 | 스크린샷 | 소스 |
|---|---|---|---|---|
| _(아직 없음)_ | | | | |

### 커뮤니티 플러그인 제출

- **간단 제출**: [Plugin submission 이슈](https://github.com/newclear-ui/taskbar-sysmon/issues/new?template=plugin-submission.yml)에 소스와 `plugin.ini`를 `.zip`으로 첨부하거나 저장소 링크를 남깁니다.
- **Pull Request**: `community-plugins/<plugin-id>/` 폴더에 `plugin.ini`, 소스, `README.md`, (선택) 스크린샷을 추가하고 이 페이지의 커뮤니티 표에 한 줄을 추가합니다.
- 자세한 규칙·체크리스트: [`community-plugins/README.md`](../community-plugins/README.md)

---

## English

### Official plugins (bundled with the app)

| Plugin | Preview | What it shows | Files | Included in |
|---|---|---|---|---|
| **Disk** | ![Disk](screenshots/plugins/plugin-disk-sample.png) | System drive usage (`C: 81%`) | [Source](../native/plugins/sample_plugin.cpp) · [Config](../native/plugins/disk.ini) | v0.1.7 |
| **Mouse battery** | ![Mouse battery](screenshots/plugins/plugin-mouse-battery.png) | Wireless mouse battery (Attack Shark X11, VXE R1 Pro Max / ATK HUB) | [Source](../native/plugins/mouse_battery_plugin.cpp) · [Config](../native/plugins/mouse.ini) | v0.1.7 |
| **Disk I/O** | ![Disk I/O](screenshots/plugins/plugin-disk-io.png) | Physical disk read/write speed. 2 rows by default (write W top, read R bottom); select disks via `Items...` | [Source](../native/plugins/disk_io_plugin.cpp) · [Config](../native/plugins/disk_io.ini) | next release (`main`) |
| **Network I/O** | ![Network I/O](screenshots/plugins/plugin-network-io.png) | LAN/Wi-Fi upload/download speed. 2 rows by default (upload ↑ top, download ↓ bottom); select adapters via `Items...` | [Source](../native/plugins/network_io_plugin.cpp) · [Config](../native/plugins/network_io.ini) | next release (`main`) |

- Enable plugins in Settings → **Plugins**; select one in `Plugin` to change `Compact`, `2 rows`, `Position`, `Taskbar name` and `Items...`.
- `Disk I/O` and `Network I/O` are off by default (`enabled=0`). Check the plugin, then use `Items...` to pick only the disk(s) or adapter(s) to display.

### Community plugins

Plugins submitted by other users. (No community plugins yet — be the first!)

| Plugin | Author | Devices / purpose | Screenshot | Source |
|---|---|---|---|---|
| _(none yet)_ | | | | |

### Submit a community plugin

- **Easy**: attach a `.zip` with source + `plugin.ini` in the [Plugin submission issue](https://github.com/newclear-ui/taskbar-sysmon/issues/new?template=plugin-submission.yml), or link to a public repository.
- **Pull request**: add `plugin.ini`, source, `README.md` and an optional screenshot under `community-plugins/<plugin-id>/`, then add one row to the community table on this page.
- Rules and checklist: [`community-plugins/README.md`](../community-plugins/README.md)
