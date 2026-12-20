# sub-system 모델: APM(ESCA v3)을 올리고 Android Home까지

2026-12-20. 조사 기록은 `reports/subsystem_apm_findings.md`. 이 문서는 그 위에서 정한 계획이다. 구현은 시작하지 않았다.

## 1. 목표와 범위

- **목표**: memory map을 Exynos 2600(S5E9965) 기준으로 옮긴 `msoc`에서, EPBL이 실은 APM firmware(ESCA v3, 자체 작성)가 동작하고, kernel의 ESCA driver가 두 layer와 IPC를 주고받는 상태로 Android Home까지 부팅.
- **이번 범위에 넣지 않는 것**: DVFS와 속도 단계, CMU 모델, power gating, sleep, RoT sub-system, 다른 sub-system, 외부 simulator 연결.

## 2. 결정 (2026-12-20, 사용자)

| 항목 | 결정 |
|---|---|
| sub-system 구조 | 한 QEMU에 A core와 M core(1안). 2안식 확장이 가능하도록 경계를 좁게 유지 |
| APM firmware | ESCA v3 방식. 애매한 부분은 Exynos 2600 기준 |
| 이번 완성 범위 | Android Home + IPC 성립까지 |
| memory map | 전체를 Exynos 2600 기준으로 이전 |
| APM 적재 | EPBL이 검증하고 적재, reset 해제 |
| kernel | ESCA core는 vendor source를 옮김. cpufreq는 뒤 단계에서 작은 driver를 새로 작성 |
| A core | 8개 유지. MPIDR 배치만 2600 방식(core마다 0x100) |
| APM core | Cortex-M55 |
| layer | PHY(APM0)와 APP(ASM) 둘 다 올림. PHY의 둘째 core는 모델에 두고 reset 상태로 대기 |
| console | 주소만 2600(`0x10840000`), IP는 PL011 |
| 속도 단계 | 4 GHz ÷ 2^n. A core 4 / 2 / 1 GHz, sub-system core 1 GHz / 512 / 256 MHz. 뒤 단계 |
| 다음 sub-system | RoT. firmware source가 없어 그때 다시 인터뷰 |

## 3. 단계

각 단계는 검증을 통과해야 다음으로 넘어간다. 기기를 내리고 QEMU나 firmware를 다시 빌드하는 단계는 표시했다.

### M0. 기준선

- 지금 상태에서 `scripts/regress.sh sanity`와 부팅 시간을 TEE 구성과 VM 구성 각각 기록.
- 이후 단계의 비교 기준. 부팅 시간 비교는 같은 host 상태에서 번갈아 측정.

### M1. memory map을 2600 기준으로 (기기 재시작, 전체 재빌드)

sub-system 없이 주소만 옮긴다.

| 대상 | 지금 | 옮긴 뒤 |
|---|---|---|
| GIC distributor | `0x10400000` | `0x10200000` (redistributor와 ITS는 2600 device tree 값) |
| console (PL011) | `0x13820000` | `0x10840000` |
| chip ID | `0x10000000`, S5E3830 | `0x10000000`, S5E9965 |
| PMU | `0x11860000` | PMU_ALIVE `0x14860000` |
| SFR window(미구현 영역) | `0x10000000` + 64 MiB | `0x10000000` ~ `0x3FFFFFFF`, `0x60000000`대 |
| virt 고유 장치(PCIe, fw_cfg, RTC 등) | `0x1C000000` ~ `0x4FFFFFFF` | 2600이 쓰지 않는 `0x40000000` ~ `0x5FFFFFFF` |
| A core MPIDR | 0 ~ 7 | `0x000` ~ `0x700` |

- 고칠 곳: `machine/hw/arm/msoc.c`와 주소를 가진 파일 13개(iROM/EPBL의 platform header, TF-A `platform_def.h`, Hafnium과 Trusty의 manifest와 device tree, 시험 module과 script).
- secure RAM은 `0x02020000`에 그대로 두되, M2에서 APM SRAM 영역을 비울 수 있게 firmware 배치를 미리 조정.
- MPIDR 변경은 별도 commit으로 분리. TF-A, Hafnium, Trusty, pKVM이 모두 영향을 받음.
- **검증**: 두 구성에서 Android Home, `scripts/regress.sh sanity`, `scripts/msoc_tamper_test.sh`, 부팅 시간이 M0와 같은 범위.

### M2. QEMU에 sub-system 뼈대 (QEMU 재빌드)

- **core**: Cortex-M55 3개(APM0 2개, ASM 1개). `-smp 8,maxcpus=11`. M core는 자체 cluster와 자체 memory container.
- **memory**: APM0 SRAM `0x0203B000`(0x57000), ASM SRAM `0x02092000`(0x8000). AP의 non-secure에서도 보임. secure RAM에서 이 구간을 뺌.
- **mailbox**: 공용 mailbox IP 모델(`INTGR0` 0x08 ~ `INTMSR1` 0x2C, `ISSR` 0x100부터) 2개. AP 쪽 interrupt는 SPI 61(APM0), 62(ASM).
- **주변 장치**: APM RTC tick(`0x14900090`, 주기 30,517 ns).
- **PMU**: APM0과 ASM의 reset 제어. sub-system마다 power domain 객체를 처음부터 둠(이번에는 켜고 끄기만).
- **경계**: sub-system은 register 영역, interrupt 선, bus window, 전원/reset/clock 신호로만 연결. 머신의 sub-system table에 backend 열을 두고 지금은 `model`만 구현.
- **단독 시험 머신**: sub-system만 올리고 AP 쪽을 qtest로 흉내.
- **검증**: qtest로 reset 해제 뒤 firmware 실행 확인. M core가 대기 상태일 때 Android 부팅 시간이 M1과 같은 범위.

### M3. APM firmware (ESCA v3 framework)

- 자체 작성, C, Android clang으로 M55용 빌드. vendor firmware binary는 쓰지 않음.
- **내용**: 시작 코드, NVIC와 SysTick, SRAM의 `esca_framework`(PHY는 + 0xE300, APP은 + 0x7D00), `ipc → domains → channels` 표(채널 번호는 2600과 같게), mailbox 배치 정보(`ipc_hw`), 응답 queue와 `mplock`, log buffer, 시각 정보.
- **서비스**: FRAMEWORK 채널의 TEST, STOP, STOP_WDT. 나머지 plugin은 표에 자리만 둠.
- PHY와 APP은 같은 source에서 표만 달리해 빌드.
- **검증**: 단독 시험 머신에서 kernel driver와 같은 순서(`ISSR` 쓰기, `INTGR`, `0x2AFE2AFE` 확인, `slave_responded`, `master_received`)를 qtest로 수행.

### M4. 부팅 chain (firmware 재빌드, 기기 재시작)

- boot storage에 APM0과 ASM image slot 추가. 다른 단계와 같은 서명 형식.
- EPBL이 두 image를 검증해 각 SRAM에 싣고 PMU로 reset 해제.
- **검증**: 변조 시험에 두 slot 추가. LK 진입 전에 firmware의 log buffer에 기동 기록.

### M5. kernel (vendor_boot 재생성, 기기 재시작)

- vendor source의 ESCA v3 core(`esca_drv.c`, `esca_ipc_v3.c`, plugin과 debug 부분)를 GKI 6.18용 module로 옮김. vendor 전용 의존(debug snapshot, ramdump 등)은 얇은 대체 코드로 처리.
- device tree: `msoc`가 `esca_phy0_layer`, `esca_app_layer` node를 생성(SRAM, `initdata-base`, interrupt).
- 시험 module: 두 layer의 FRAMEWORK 채널로 TEST를 반복 전송.
- 부팅 때 자동 적재(기존 vendor ramdisk 경로).
- **검증**: driver probe, IPC 왕복 반복에서 timeout 0, 두 구성에서 Android Home, `scripts/regress.sh sanity`, 부팅 시간이 M0와 같은 범위.

### M6. 기록

- `plan.md` 4절과 5절, `architecture.md`의 memory map과 부팅 순서 갱신.

## 4. 이번 범위 뒤의 순서

1. CMU 모델과 속도 단계, DVFS(작은 cpufreq driver → `NOTI_FS` → firmware → CMU → A core 4 / 2 / 1 GHz).
2. RoT sub-system. 시작 전에 인터뷰.
3. power domain, auto power gating(`SLEEPDEEP` patch 포함).
4. sleep(ALIVE만 유지). TF-A, Hafnium, Trusty, pKVM의 suspend / resume 포함.
5. kernel이 firmware를 싣는 sub-system(CHUB 방식)과 나머지 mailbox 방식, 주소 변환기.

## 5. 위험과 대응

| 위험 | 대응 |
|---|---|
| MPIDR 변경이 secure world와 PSCI에 미치는 영향 | 별도 commit, 단계 검증. 문제가 크면 이 항목만 되돌리고 보고 |
| 2600의 값이 kernel source에 없는 항목(mailbox 주소, APM reset register, PMU의 reset 관련 offset, chip ID 값) | vendor source를 먼저 찾고, 없으면 같은 SoC의 다른 sub-system 방식(예: CHUB의 PMU 하위 block)을 따라 정의하고 기록 |
| kernel의 SRAM read 검사(3회 일치)와 `mplock` | firmware가 구조체를 갱신하는 순서를 driver의 읽는 순서에 맞춤. 단독 시험 머신에서 먼저 확인 |
| IPC 시간 제한(75 ms, 넘으면 watchdog) | 이번 범위에서는 M core 속도 제한 없음. 속도 단계 도입 때 interrupt로 일찍 깨우는 설계 필요 |
| M core 추가로 인한 부팅 시간 변화 | M core는 대기 중 host thread가 잠듦. M2와 M5에서 비교 측정 |
| vendor driver의 GKI 6.18 차이, symbol 제한 | 필요한 symbol을 M5 시작 때 목록으로 확인. 없는 것은 대체 구현 |

## 6. 진행 규칙

- 단계마다 동작 상태에서 local commit. push는 요청이 있을 때만.
- 기기를 내리기 전에 `cvd fleet` 확인. 실행 중인 기기가 읽는 파일은 기기를 내린 뒤에만 다시 빌드.
- 2600 기준으로 정한 값과 자체 정의한 값을 구분해 `architecture.md`에 기록.

## 7. 진행

**2026-12-20: M0 ~ M2 완료.** 기록 `logs/362_msoc_exynos2600_map_subsys.log`, 구성과 주소는 `architecture.md` "memory map을 Exynos 2600 기준으로, always-on sub-system".

- **결과**: 두 구성에서 `scripts/regress.sh sanity` 통과. VM 구성의 launcher까지 M0 200 ~ 210 s, M1a 196 ~ 204 s, M1b + M2 195 ~ 200 s. TEE 구성은 zygote 36.6 / 38.1 s(12-19 기록 34.7 ~ 35.0 s), 안정된 뒤 `createOperation` 12.3 ms(12-19 기록 11.7 ms).
- **계획과 달라진 것**
  - `-smp 8,maxcpus=11` 대신 QEMU patch(`0011`): 머신이 `-smp` 밖의 core 수를 TCG에 알림. wrapper와 시험 script의 인자는 그대로.
  - M core를 4K page 머신에 넣으려고 같은 patch에서 Armv8-M core의 page 크기 요구를 풀었음.
  - GICv2(GIC-400) 구성 삭제. 2600은 GICv3뿐.
  - secure RAM에서 SRAM 구간을 빼지 않고 그 위에 SRAM을 겹쳐 올림(두 world 모두). firmware는 이 구간을 쓰지 않음.
- **다음 단계로 넘긴 것**
  - SPI 번호: 이 머신은 256개. 2600의 800번대 번호(PSP 800)는 QEMU patch가 더 필요. RoT 단계에서 처리.
  - GICv2m의 SPI 176 ~ 239는 2600의 VTS(185) 등과 겹침. 그 block을 넣을 때 다시 옮김.
  - `secure/testsp`의 manifest는 CPU 목록만 맞췄고 이 구성으로 build해 보지 않았음.

**2026-12-20: M3 ~ M6 완료.** 기록 `logs/363_esca_v3_firmware_driver.log`, 구성은 `architecture.md` "ESCA v3: firmware, EPBL의 적재, kernel driver".

- **결과**: EPBL이 두 firmware를 검증해 싣고, kernel의 ESCA v3 driver가 두 layer를 probe해 IPC가 성립한 상태로 Android Home까지 부팅. 두 구성에서 `scripts/regress.sh sanity` 통과.
  - 부팅 시간: VM 구성 launcher까지 194 ~ 198 s(M0 200 ~ 210 s), TEE 구성 zygote까지 35.2 / 37.0 s(12-19 기록 34.7 ~ 35.0 s).
  - IPC: layer마다 loopback 1,000회에서 timeout 0, 왕복 평균 약 150 µs, 최대 1.9 ms. interrupt로 답하는 channel, queue channel, 네 process 동시 요청 통과.
  - reboot: kernel이 두 layer에 STOP을 보내고(`wfi done`), 다음 부팅에서 EPBL이 다시 싣는다.
- **계획과 달라진 것**
  - firmware의 일은 SysTick 없이 mailbox interrupt와 PendSV로 한다. timer가 필요한 plugin이 아직 없고, 쉬는 core를 깨우지 않으려는 것.
  - "LK 진입 전에 log buffer에 기동 기록" 확인은 EPBL이 한다: reset을 푼 뒤 firmware의 첫 log를 기다리고 version을 console에 낸다.
  - device tree node의 `dump`는 SRAM 자체를 가리킨다(vendor는 bootloader가 채우는 DRAM 주소).
  - vendor driver에서 FLEXPMU plugin용 함수 4개를 뺐고, `esca_mfd_spmi.c`, `esca_s2d.c`, `plugins/`는 가져오지 않았다.
  - 응답 시간 제한은 firmware가 주는 값으로 500 ms(vendor 기본 75 ms).
  - `scripts/subsys_test.sh --full`은 없앴다. 같은 확인을 kernel driver 시험이 한다.
- **다음 단계로 넘긴 것**
  - plugin(DVFS, PMIC, thermal 등)은 표에 자리만 있다. 4절의 순서대로 CMU와 DVFS부터.
  - 속도 단계는 같은 날 먼저 넣었다(QEMU patch `0012`): sub-system core는 512 MHz 단계 고정. 실행 중에 바꾸는 것은 CMU와 DVFS에서.
  - PHY의 둘째 core는 reset 상태 그대로다.
  - M core가 lockup에 빠지면 QEMU 전체가 끝난다(모델의 한계).

