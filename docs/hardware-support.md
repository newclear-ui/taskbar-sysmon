# Hardware support / 하드웨어 지원 현황

이 문서는 Taskbar SysMon이 CPU·GPU·팬 센서를 어떤 방식으로 읽고, 어떤 데스크톱 메인보드·노트북 벤더를 지원하는지, 그리고 아직 지원하지 않는 항목은 왜 지원하지 않는지 정리합니다.

This document summarizes how Taskbar SysMon reads CPU/GPU/fan sensors, which desktop motherboards and laptop vendors are supported, and why some vendors are still unsupported.

---

## 한국어

### 1. 공통 센서 경로

| 항목 | 방법 | 상태 |
|---|---|---|
| CPU 온도·패키지 전력 — AMD | SMN `0x00059800` + RAPL `0xC0010299`/`0xC001029B` (`AMDFamily17.bin`) | Zen 3 (5800X3D, 5600G) 실기 검증. 모듈은 family 0x17~0x1A(Zen 1~Zen 5) 허용 |
| CPU 온도·패키지 전력 — Intel | MSR `0x1B1`/`0x19C` + `0x1A2` TjMax, RAPL `0x606`/`0x611` (`IntelMSR.bin`) | Tiger Lake(14ITL) 실기 검증. Core Ultra 등 최신 모델도 동일 MSR 경로 사용 (185H 실기 로그 확인 필요) |
| GPU 온도·클럭·전력·팬 | NVIDIA NVML / AMD ADL / Intel IGCL (`GpuVendorBackends.cpp`) | NVIDIA RTX 3080 Ti·4080 Laptop 실기 확인, AMD Radeon(5600G) 실기 확인. Intel 내장 GPU는 드라이버가 노출하는 항목만 표시 |
| GPU 사용률·메모리 | Windows GPU Engine / GPU Adapter Memory PDH 폴백 | 벤더 API가 값을 주지 않을 때 사용 |
| 데스크톱 팬 RPM | Super I/O `LpcIO.bin` | 아래 지원 표 참고 |
| 노트북 팬 RPM | 벤더별 프로바이더 + PawnIO 모듈 | 아래 노트북 지원 표 참고 |

### 2. 데스크톱 메인보드 (Super I/O 팬)

| Super I/O 계열 | 칩 ID | 상태 | 비고 |
|---|---|---|---|
| Nuvoton NCT679x | `0xD3/0xD4/0xD5/0xD8` | 지원·실기 검증 | R-5800X3D(MSI X570, NCT6797D), R-5600G(ASRock B550M, NCT6796DR)에서 CPU 팬 RPM 확인 |
| ITE IT87xx | IT8689E/IT8688E/IT8686E/IT8696E (`0x8689` 등) | 지원 코드 반영 | Gigabyte B650M K(IT8689E) 대응, 실기 검증 대기. ITE legacy 설정 모드·16비트 tach·bank 0·0x4E IT8883 bridge 처리 |
| Fintek F718xx | F71858/F71862/F71869/F71869A/F71878AD/F71882/F71889AD/F71889ED/F71889F/F71808E | 지원 코드 반영 | vendor ID `0x1934`, 16비트 tach, 실기 검증 대기 |
| Winbond W836xx | 레거시 W83627 계열 | 미지원 | 레거시 8비트 bank tach 및 오래된 플랫폼 의존. 공식 W83627DHG-P 데이터시트는 Nuvoton 자료실에 있음 |

- 작업표시줄 위젯은 팬 RPM을 읽을 수 없는 PC(노트북 EC 미지원 포함)에서 팬 항목을 자동으로 숨깁니다.
- Super I/O 탐색은 슬롯 0(`0x2E`) / 슬롯 1(`0x4E`)을 자동 탐색합니다.
- 읽기 전용만 수행하며 팬 제어 설정은 변경하지 않습니다.

### 3. 노트북 프로바이더

서비스 시작 시 SMBIOS 레지스트리 `HKLM\HARDWARE\DESCRIPTION\System\BIOS`의 제조사·모델을 읽고, 맞는 프로바이더를 우선순위대로 시도합니다. 성공한 프로바이더는 `HKLM\SOFTWARE\TaskbarSysMon`의 `LaptopVendor` / `LaptopProduct` / `LaptopFanProvider`에 저장해 다음 시작 때 재사용하고, 실패하면 캐시를 지우고 재감지합니다.

| 벤더 | 프로바이더 | 방법 | 상태 |
|---|---|---|---|
| Lenovo ThinkPad | `ThinkPadEc` | EC `0x84/0x85` 읽기 전용 (`LpcThinkpadEC.bin`, 실패 시 `LpcACPIEC.bin`, `0x1600` 창 또는 `0x62/0x66`) | 코드 구현 완료, 실기 검증 대기 |
| Lenovo Legion | `LenovoLegionWmi` | `ROOT\WMI` `LENOVO_FAN_METHOD.Fan_GetCurrentFanSpeed(FanID=0)` | 코드 구현 완료, 실기 검증 대기 |
| ASUS | `AsusWmi` | `ROOT\WMI` `AsusAtkWmi_WMNB.DSTS(0x00110013/0x00110014)`, 하위 16비트 × 100 RPM, presence bit `0x10000` | 코드 구현 완료, 실기 검증 대기 |
| Dell | `DellSmm` | `DellSMM.bin` `ioctl_query_smm`, `I8K_SMM_GET_SPEED (0x02a3)` fan 0/1 | 코드 구현 완료, 실기 검증 대기 |
| HP Omen/Victus | `HpOmenEc` | `LpcACPIEC.bin` EC `0xB0/0xB1` 16비트 RPM (`OMEN`/`VICTUS` 문자열 매칭) | 코드 구현 완료, 실기 검증 대기 |

- 모든 프로바이더는 감지 실패 시 `laptop provider=none` 로그를 남기고 기존 Super I/O 폴백으로 넘어갑니다.
- EC 프로바이더는 `Access_EC` 뮤텍스를 사용하고 읽기 전용으로만 동작합니다. WMI 프로바이더는 읽기 전용 메서드만 호출합니다.
- 위 표의 "실기 검증 대기"는 코드가 컴파일·패키징되고 데스크톱에서 폴백 동작만 확인된 상태이며, 해당 노트북 실기에서 팬 RPM이 확인됐다는 뜻은 아닙니다.

### 4. 지원 보류 중인 노트북 벤더와 이유

| 벤더 | 보류 이유 |
|---|---|
| **MSI EC** | 모델별 EC 레지스터 맵이 달라 일반화할 수 없습니다. 같은 주소가 다른 모델에서 팬·전원·충전 관련 레지스터일 수 있고, 팬 채널 선택에 EC 쓰기가 필요한 모델도 있습니다. 잘못된 접근은 팬 정지·과열·EC 먹통으로 이어질 수 있어 추측 구현하지 않습니다. |
| **Acer WMI** | `AcerGamingFunction.GetGamingFanSpeed`가 RPM이 아니라 **팬 속도 %**만 반환해 현재 RPM 기반 공유 메모리 형식과 맞지 않습니다. WMI 메서드·채널 검증과 % 표시를 위한 형식 확장이 먼저 필요합니다. |
| **Razer HID** | HID feature report 기반 프로토콜로, 읽기처럼 보여도 EC/펌웨어 상태를 변경할 수 있습니다. 실제 기기에서 프로토콜 검증 없이 호출하면 조명·팬 모드·전원 상태를 바꾸거나 장치 리셋을 유발할 수 있습니다. |
| **Clevo / TongFang EC** | NBFC 모델별 EC 테이블 의존도가 높고, 페이지/채널 선택에 EC 쓰기가 필요한 경우가 있습니다. 추측 구현 시 팬 커브·모드 변경, EC 락업 위험이 있어 모델별 검증 자료가 필요합니다. |

이 벤더들은 지원 자료(모델별 레지스터 맵, 제조사 도구 분석, 실기 로그)가 확보되기 전까지 활성화하지 않습니다.

### 5. 참고 자료 (공식/커뮤니티)

- Nuvoton Super I/O Series: <https://www.nuvoton.com/products/cloud-computing/i-o/super-i-o-series/>
  - NCT6796D-E: <https://www.nuvoton.com/products/cloud-computing/i-o/super-i-o-series/nct6796d-e/>
- ITE PC I/O & EC: <https://www.ite.com.tw/en/product/cate2>
- Fintek Super I/O (LPC): <https://www.fintek.com.tw/index.php/zh-tw/products/prod-sio/sio-lpc>
- Winbond W83627DHG-P 데이터시트: <https://www.nuvoton.com/resource-files/DA00-WW83627DHG-P.pdf>
- PawnIO.Modules: <https://github.com/namazso/PawnIO.Modules>
- LibreHardwareMonitor EC 구현: <https://github.com/LibreHardwareMonitor/LibreHardwareMonitor/tree/master/LibreHardwareMonitorLib/Hardware/Motherboard/Lpc/EC>
- Linux 드라이버·문서:
  - ThinkPad ACPI: <https://docs.kernel.org/admin-guide/laptops/thinkpad-acpi.html>
  - Lenovo WMI GameZone: <https://docs.kernel.org/wmi/devices/lenovo-wmi-gamezone.html>
  - LenovoLegionLinux: <https://github.com/johnfanv2/LenovoLegionLinux>
  - LenovoLegionToolkit: <https://github.com/BartoszCichecki/LenovoLegionToolkit>
  - ASUS Linux: <https://asus-linux.org/>, <https://github.com/zeule/asus-ec-sensors>
  - MSI EC: <https://github.com/BeardOverflow/msi-ec>, <https://github.com/torvalds/linux/blob/master/drivers/platform/x86/msi-ec.c>
  - HP OmenMon: <https://github.com/OmenMon/OmenMon>
  - Dell: <https://docs.kernel.org/hwmon/dell-smm-hwmon.html>, <https://github.com/vitorafsr/i8kutils>
  - Acer: <https://github.com/torvalds/linux/blob/master/drivers/platform/x86/acer-wmi.c>, <https://github.com/teohumble1/predator-fan-control>
  - NoteBook FanControl: <https://github.com/hirschmann/nbfc>, <https://github.com/nbfc-linux/nbfc-linux>
  - 하드웨어 프로브 DB: <https://linux-hardware.org/>

---

## English

### 1. Common sensor paths

| Item | Method | Status |
|---|---|---|
| CPU temp/package power — AMD | SMN `0x00059800` + RAPL `0xC0010299`/`0xC001029B` (`AMDFamily17.bin`) | Verified on Zen 3 (5800X3D, 5600G). Module allows family 0x17–0x1A (Zen 1–Zen 5) |
| CPU temp/package power — Intel | MSR `0x1B1`/`0x19C` + `0x1A2` TjMax, RAPL `0x606`/`0x611` (`IntelMSR.bin`) | Verified on Tiger Lake (14ITL). Latest models such as Core Ultra use the same MSR path (185H service log still needed) |
| GPU temp/clock/power/fan | NVIDIA NVML / AMD ADL / Intel IGCL (`GpuVendorBackends.cpp`) | Verified on NVIDIA RTX 3080 Ti / 4080 Laptop and AMD Radeon (5600G). Intel iGPU shows only metrics exposed by the driver |
| GPU usage/memory | Windows GPU Engine / GPU Adapter Memory PDH fallback | Used when vendor APIs provide no value |
| Desktop fan RPM | Super I/O `LpcIO.bin` | See the support table below |
| Laptop fan RPM | Vendor providers + PawnIO modules | See the laptop support table below |

### 2. Desktop motherboards (Super I/O fans)

| Super I/O family | Chip IDs | Status | Notes |
|---|---|---|---|
| Nuvoton NCT679x | `0xD3/0xD4/0xD5/0xD8` | Supported, hardware verified | CPU fan RPM verified on R-5800X3D (MSI X570, NCT6797D) and R-5600G (ASRock B550M, NCT6796DR) |
| ITE IT87xx | IT8689E/IT8688E/IT8686E/IT8696E (`0x8689`, etc.) | Code implemented | Gigabyte B650M K (IT8689E) support; hardware verification pending. ITE legacy config mode, 16-bit tach, bank 0, 0x4E IT8883 bridge handling |
| Fintek F718xx | F71858/F71862/F71869/F71869A/F71878AD/F71882/F71889AD/F71889ED/F71889F/F71808E | Code implemented | Vendor ID `0x1934`, 16-bit tach; hardware verification pending |
| Winbond W836xx | Legacy W83627 family | Not supported | Legacy 8-bit banked tach and old platforms. Official W83627DHG-P datasheet is hosted by Nuvoton |

- When fan RPM cannot be read (including unsupported laptop EC), the widget hides the fan item automatically.
- Super I/O probing scans slots 0 (`0x2E`) and 1 (`0x4E`) automatically.
- All access is read-only; fan control settings are not modified.

### 3. Laptop providers

At service startup Taskbar SysMon reads the vendor/model from the SMBIOS registry key `HKLM\HARDWARE\DESCRIPTION\System\BIOS`, then tries matching providers in priority order. A successful provider is cached in `HKLM\SOFTWARE\TaskbarSysMon` as `LaptopVendor` / `LaptopProduct` / `LaptopFanProvider` and reused on the next start; if it fails, the cache is cleared and detection runs again.

| Vendor | Provider | Method | Status |
|---|---|---|---|
| Lenovo ThinkPad | `ThinkPadEc` | EC `0x84/0x85` read-only (`LpcThinkpadEC.bin`, fallback `LpcACPIEC.bin`, 0x1600 window or 0x62/0x66) | Implemented; hardware verification pending |
| Lenovo Legion | `LenovoLegionWmi` | `ROOT\WMI` `LENOVO_FAN_METHOD.Fan_GetCurrentFanSpeed(FanID=0)` | Implemented; hardware verification pending |
| ASUS | `AsusWmi` | `ROOT\WMI` `AsusAtkWmi_WMNB.DSTS(0x00110013/0x00110014)`, low 16 bits × 100 RPM, presence bit `0x10000` | Implemented; hardware verification pending |
| Dell | `DellSmm` | `DellSMM.bin` `ioctl_query_smm`, `I8K_SMM_GET_SPEED (0x02a3)` fan 0/1 | Implemented; hardware verification pending |
| HP Omen/Victus | `HpOmenEc` | `LpcACPIEC.bin` EC `0xB0/0xB1` 16-bit RPM (`OMEN`/`VICTUS` match) | Implemented; hardware verification pending |

- If a provider fails, the service logs `laptop provider=none` and falls back to the existing Super I/O path.
- EC providers acquire the `Access_EC` mutex and perform read-only operations only. WMI providers call read-only methods only.
- "Hardware verification pending" means the code compiles/packages and the desktop fallback was tested; it does not mean fan RPM was confirmed on that laptop model.

### 4. Unsupported laptop vendors and reasons

| Vendor | Reason |
|---|---|
| **MSI EC** | EC register maps differ by model, so there is no safe generic mapping. The same address can be fan/power/charging on another model, and some models need EC writes to select a fan channel. A wrong access could stop a fan, cause overheating, or lock the EC, so it is not guessed. |
| **Acer WMI** | `AcerGamingFunction.GetGamingFanSpeed` returns fan speed **percent**, not RPM, which does not match the current RPM-based shared-memory format. WMI method/channel verification and a percent display format are needed first. |
| **Razer HID** | HID feature reports can change EC/firmware state even when they look like reads. Without real-hardware protocol verification, calls could alter lighting, fan mode, or power state, or reset the device. |
| **Clevo / TongFang EC** | Heavily dependent on model-specific NBFC EC tables, and page/channel selection can require EC writes. Guessing risks changing fan curves/modes or locking the EC; per-model verification data is required. |

These vendors remain disabled until model-specific register maps, vendor tool analysis, and real-hardware logs are available.

### 5. References (official/community)

- Nuvoton Super I/O Series: <https://www.nuvoton.com/products/cloud-computing/i-o/super-i-o-series/>
  - NCT6796D-E: <https://www.nuvoton.com/products/cloud-computing/i-o/super-i-o-series/nct6796d-e/>
- ITE PC I/O & EC: <https://www.ite.com.tw/en/product/cate2>
- Fintek Super I/O (LPC): <https://www.fintek.com.tw/index.php/zh-tw/products/prod-sio/sio-lpc>
- Winbond W83627DHG-P datasheet: <https://www.nuvoton.com/resource-files/DA00-WW83627DHG-P.pdf>
- PawnIO.Modules: <https://github.com/namazso/PawnIO.Modules>
- LibreHardwareMonitor EC implementation: <https://github.com/LibreHardwareMonitor/LibreHardwareMonitor/tree/master/LibreHardwareMonitorLib/Hardware/Motherboard/Lpc/EC>
- Linux drivers/docs:
  - ThinkPad ACPI: <https://docs.kernel.org/admin-guide/laptops/thinkpad-acpi.html>
  - Lenovo WMI GameZone: <https://docs.kernel.org/wmi/devices/lenovo-wmi-gamezone.html>
  - LenovoLegionLinux: <https://github.com/johnfanv2/LenovoLegionLinux>
  - LenovoLegionToolkit: <https://github.com/BartoszCichecki/LenovoLegionToolkit>
  - ASUS Linux: <https://asus-linux.org/>, <https://github.com/zeule/asus-ec-sensors>
  - MSI EC: <https://github.com/BeardOverflow/msi-ec>, <https://github.com/torvalds/linux/blob/master/drivers/platform/x86/msi-ec.c>
  - HP OmenMon: <https://github.com/OmenMon/OmenMon>
  - Dell: <https://docs.kernel.org/hwmon/dell-smm-hwmon.html>, <https://github.com/vitorafsr/i8kutils>
  - Acer: <https://github.com/torvalds/linux/blob/master/drivers/platform/x86/acer-wmi.c>, <https://github.com/teohumble1/predator-fan-control>
  - NoteBook FanControl: <https://github.com/hirschmann/nbfc>, <https://github.com/nbfc-linux/nbfc-linux>
  - Hardware probe database: <https://linux-hardware.org/>
