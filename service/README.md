# TaskbarSysMonSvc — PawnIO 센서 서비스

Taskbar SysMon(Windhawk 모드)에 **CPU 팬 RPM**과 **Core Temp 없이 읽는 CPU 온도·패키지 전력**을 제공하는
관리자 권한 센서 도우미 서비스입니다.

PawnIO 드라이버는 Administrators/SYSTEM만 열 수 있기 때문에, Windhawk 모드(일반 사용자 권한의
`explorer.exe` 도우미 프로세스)가 직접 접근할 수 없습니다. 이 서비스가 LocalSystem으로 PawnIO를 읽고
결과를 공유 메모리(`Global\TaskbarSysMonSensors_v1`, 읽기 전용 DACL)로 게시하면 모드가 이를 읽습니다.

## 읽는 센서 (PawnIO 모듈)

| 항목 | 방법 | 모듈 |
|---|---|---|
| CPU 온도 (°C) | SMN `0x00059800` (THM_TCON_CUR_TMP) → Tctl/Tdie, 49°C 오프셋 플래그 처리 | `AMDFamily17.bin` |
| CPU 패키지 전력 (W) | RAPL MSR `0xC0010299` (PWR_UNIT) + `0xC001029B` (PKG_ENERGY_STAT) 델타 | `AMDFamily17.bin` |
| CPU 팬 (RPM) | Super I/O Nuvoton NCT6797D(0xD4/rev0x51) 13비트 tach (bank 4, 0x4B0…) | `LpcIO.bin` |

- 이 PC(MSI MPG X570 GAMING PRO CARBON WIFI + Ryzen 7 5800X3D)에서 검증:
  - CPU 온도 65~68°C, 패키지 전력 65~85W, CPU 팬 1,485~1,594 RPM (팬 인덱스 1)
- CPU 팬 선택: 인덱스 1이 0이 아니면 인덱스 1, 아니면 첫 번째 비-0 팬. (MSI X570에서 CPU_FAN이 인덱스 1)
- TjMax(색상 임계값용)는 90°C로 고정 (5800X3D 기준).

## 설치

요구 사항: Windows 10/11 x64, 관리자 권한.
`install-service.ps1`이 PawnIO가 없으면 공식 설치본을 내려받아 `-install -silent`로 설치하고,
서비스 exe와 모듈을 `C:\Program Files\TaskbarSysMon\`에 복사한 뒤 `TaskbarSysMonSvc`를 등록·시작합니다.

```powershell
# 1) 빌드 (일반 권한)
cmake -S service -B service\build -A x64
cmake --build service\build --config Release

# 2) 설치 (관리자 PowerShell)
powershell -NoProfile -ExecutionPolicy Bypass -File .\service\install-service.ps1

# 3) Windhawk 모드 설치/재빌드 (관리자 PowerShell)
powershell -NoProfile -ExecutionPolicy Bypass -File .\windhawk\install.ps1
```

로그: `C:\ProgramData\TaskbarSysMon\service.log`

## 공유 메모리 구조 (`Global\TaskbarSysMonSensors_v1`)

```cpp
struct SharedSensors {
    volatile LONG seq;      // seqlock: 홀수 = 쓰는 중, 짝수 = 안정
    uint32_t magic;         // 0x54534D31 'TSM1'
    uint32_t version;       // 1
    uint32_t flags;         // bit0 온도, bit1 전력, bit2 팬
    float cpuTemp, cpuTempLimit, cpuPower, cpuFanRpm;
    uint32_t fanIndex, reserved;
    uint64_t updatedTickMs; // GetTickCount64 기준
};
```

DACL: `SYSTEM`/`Administrators` 전체, `Authenticated Users` 읽기(`GR`).
모드는 3초 이상 갱신이 없으면 데이터를 무시하고, 서비스 재시작 시 매핑을 다시 엽니다.

## 제약

- AMD Ryzen (AMDFamily17: Zen~Zen5)만 지원. Intel CPU는 아직 기존 Core Temp 경로에 의존합니다.
- Super I/O 팬 읽기는 Nuvoton NCT679x 계열(칩 ID 0xD3/0xD4/0xD5/0xD8)만 구현 — 노트북 EC 등은 미지원.
- 팬 인덱스 고정(1 우선)은 이 보드 기준 경험적 선택입니다. 다른 보드는 설정으로 뺄 수 있습니다.

## 라이선스

- 이 서비스 코드: MIT
- `modules/AMDFamily17.bin`, `modules/LpcIO.bin`: PawnIO.Modules (LGPL-2.1-or-later) — `modules/COPYING` 포함
- PawnIO 드라이버: GPL-2.0 (별도 공식 설치본, 특수 예외 조항 포함; 이 저장소에 바이너리를 포함하지 않음)
