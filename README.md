# Taskbar SysMon (taskbar-sysmon)

작업표시줄에 상주하는 경량 시스템 모니터 트레이 위젯입니다.
CPU·GPU의 온도, 사용률, 클럭, 전력, 팬 속도를 하나의 캡슐로 통합 표시합니다.

A lightweight native Win32 taskbar widget that unifies CPU/GPU temperature, load, clock, power and fan speed into a single capsule.

![mockup v0.4](docs/mockup/taskbar-sysmon-draft-v0.4.png)

- 목업 원본(HTML): [`docs/mockup/taskbar-sysmon-draft-v0.4.html`](docs/mockup/taskbar-sysmon-draft-v0.4.html)
- 설계 메모: [`docs/design-notes.md`](docs/design-notes.md)

## 주요 기능 (목표)

- **1줄 / 2줄 캡슐** — 작업표시줄 위에 떠 있는 다크 캡슐, 값에 따른 다이내믹 색상
- **좌 / 우 선택 배치** — 앱 아이콘 그룹 뒤(왼쪽) 또는 시스템 트레이 왼쪽(오른쪽), 드래그로도 이동
- **표시 항목 선택** — 온도 · 사용률 · 클럭 · 전력 · 팬 중 고른 항목만 표시, 폭 자동 축소
- **다중 GPU** — 감지된 GPU 중 선택한 1개만 표시(라벨 GPU / GPU1 / GPU2 …)
- **저부하** — 네이티브 C++ Win32, 1초 갱신, 값 변경 시에만 다시 그림
- **설치·공유** — 단일 설치 파일(목표) + 포터블 실행

## 현재 상태

- 디자인 목업 v0.4 완료 (`docs/mockup/`)
- 구현 진행 중 — 현재 빌드 상태는 아래 "Build" 참고

## Build

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
```

산출물: `build/Release/TaskbarSysMon.exe` (예정)

## License

미정 (추후 결정)
