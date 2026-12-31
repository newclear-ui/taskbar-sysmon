# TaskbarSysMonSvc — PawnIO 센서 서비스

Taskbar SysMon(v1 Windhawk 모드 / v2 네이티브 공용)에 **CPU 팬 RPM**과 **Core Temp 없이 읽는
CPU 온도·패키지 전력**을 제공하는 관리자 권한 센서 도우미 서비스입니다.

PawnIO 드라이버는 Administrators/SYSTEM만 열 수 있기 때문에, 일반 사용자 권한으로 도는 위젯
(v1의 `explorer.exe` 도우미 프로세스, v2의 explorer 내 위젯 DLL)이 직접 접근할 수 없습니다.
이 서비스가 LocalSystem으로 PawnIO를 읽고 결과를 공유 메모리
(`Global\TaskbarSysMonSensors_v1`, 읽기 전용 DACL)로 게시하면 위젯이 이를 읽습니다.

## 읽는 센서 (PawnIO 모듈)

| 항목 | 방법 | 모듈 |
|---|---|---|
| CPU 온도 (°C) — AMD | SMN `0x00059800` (THM_TCON_CUR_TMP) → Tctl/Tdie, 49°C 오프셋 플래그 처리 | `AMDFamily17.bin` |
| CPU 패키지 전력 (W) — AMD | RAPL MSR `0xC0010299` (PWR_UNIT) + `0xC001029B` (PKG_ENERGY_STAT) 델타 | `AMDFamily17.bin` |
| CPU 온도 (°C) — Intel | MSR `0x1B1` (PACKAGE_THERM_STATUS) / `0x19C` (THERM_STATUS) DTS, TjMax는 `0x1A2` (TEMPERATURE_TARGET) | `IntelMSR.bin` |
| CPU 패키지 전력 (W) — Intel | RAPL MSR `0x606` (POWER_UNIT) + `0x611` (PKG_ENERGY_STATUS) 델타 | `IntelMSR.bin` |
| CPU 팬 (RPM) | Super I/O Nuvoton NCT679x 13비트 tach (bank 4, 0x4B0…) — 슬롯 0(0x2E)/1(0x4E) 자동 탐색 (AMD/Intel 공통) | `LpcIO.bin` |

- CPU 벤더는 CPUID로 자동 판별하며, AMD는 `AMDFamily17.bin`, Intel은 `IntelMSR.bin`을 로드합니다.
  Core Temp는 설치하거나 사용하지 않습니다.
- 검증 시스템:
  - **R-5800X3D** (MSI MPG X570 GAMING PRO CARBON WIFI + Ryzen 7 5800X3D):
    슬롯 1(0x4E), Nuvoton `0xD4` rev `0x51`(NCT6797D), HM base 0x0A20 — CPU 온도 65~68°C,
    패키지 전력 65~85W, CPU 팬 1,485~1,594 RPM(인덱스 1), TjMax 90°C
  - **R-5600G** (ASRock B550M Phantom Gaming 4 + Ryzen 5 5600G, 2026-12-31 검증):
    슬롯 0(0x2E), Nuvoton `0xD4` rev `0x2A`(NCT6796DR), HM base 0x0290 — CPU 온도 59~62°C,
    패키지 전력 25~33W, CPU 팬 1,779~1,926 RPM(인덱스 1), TjMax 95°C
  - **14ITL** (Lenovo IdeaPad 3 14ITL6, i5-1135G7, 2026-12-31 검증):
    `IntelMSR.bin`으로 CPU 온도 45~51°C·패키지 전력 6~14W 확인, TjMax 100°C. 노트북 EC 팬은
    NCT679x가 아니어서 팬 RPM 없음 → 위젯이 팬 항목을 자동으로 숨김 (Core Temp 미실행)
- CPU 팬 선택: 인덱스 1이 0이 아니면 인덱스 1, 아니면 첫 번째 비-0 팬.
  (검증한 두 보드 모두 CPU_FAN이 인덱스 1)
- TjMax(색상 임계값용): AMD는 CPUID family/model로 결정(Zen 3 Vermeer 90°C, Cezanne APU 95°C, 기타 95°C),
  Intel은 MSR `0x1A2` bits 23:16에서 읽습니다(실패 시 100°C). 서비스 시작 시 로그에 기록됩니다.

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

# 3) 위젯 설치 (관리자 PowerShell) — v2 네이티브 또는 v1 Windhawk
powershell -NoProfile -ExecutionPolicy Bypass -File .\native\install-v2.ps1
# 또는 v1: powershell -NoProfile -ExecutionPolicy Bypass -File .\windhawk\install.ps1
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

- CPU 온도·전력은 AMD Ryzen(AMDFamily17: Zen~Zen5)과 Intel Core(IntelMSR)를 네이티브로 지원합니다.
  Core Temp는 설치하거나 사용하지 않습니다.
- Super I/O 팬 읽기는 Nuvoton NCT679x 계열(칩 ID 0xD3/0xD4/0xD5/0xD8)만 구현 — 노트북 EC 등은 미지원이며,
  팬 RPM을 읽을 수 없는 시스템에서는 위젯이 팬 항목을 표시에서 자동으로 제외합니다.
- 팬 인덱스 고정(1 우선)은 검증한 두 보드 기준 경험적 선택입니다. 다른 보드는 설정으로 뺄 수 있습니다.

## 라이선스

- 이 서비스 코드: MIT
- `modules/AMDFamily17.bin`, `modules/IntelMSR.bin`, `modules/LpcIO.bin`: PawnIO.Modules (LGPL-2.1-or-later) — `modules/COPYING` 포함
- PawnIO 드라이버: GPL-2.0 (별도 공식 설치본, 특수 예외 조항 포함; 이 저장소에 바이너리를 포함하지 않음)
