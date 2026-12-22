# sub-system 모델 (APM부터): 확인한 내용

2026-12-20. `msoc`에 Cortex-M sub-system을 넣기 위한 조사 기록이다. 구현한 것은 없다. 근거는 `src/qemu`(11.1.4)와 실행 중인 기기 `cvd_1`의 읽기 전용 확인, 별도의 작은 QEMU로 한 측정, `src/kernel/common`(GKI 6.18), `src/lk-exynos`, Galaxy S26 open source kernel(`src/galaxy-s942n`, SM-S942N, Exynos 2600 = S5E9965, kernel 6.12)이다. 계획은 따로 정리한다.

## 1. 정해진 것

- **구조**: 한 QEMU에 A core와 M core를 함께 둠(1안). sub-system은 좁은 경계(register 영역, interrupt 선, bus window, 전원/reset/clock 신호)의 독립 module. 이 경계를 지켜 나중에 process 분리나 외부 simulator 연결(2안식)이 가능하게 둠.
- **첫 sub-system**: APM. firmware는 ESCA v3 방식. 애매한 부분은 Exynos 2600 기준.
- **다음 sub-system**: RoT(보안 processor). firmware source가 없음.
- **속도 단계**: 4 GHz를 최고로 두고 2의 거듭제곱 단계(4 GHz ÷ 2^n). A core는 4 / 2 / 1 GHz에서 DVFS, sub-system core는 1 GHz / 512 MHz / 256 MHz. 실제 spec보다 조금 높은 값이며 엄밀한 정확도는 요구하지 않음.
- **그 밖의 요구**: sub-system 12종까지 확장, 종마다 다른 mailbox 방식 수용, sub-system별 auto power gating, ALIVE block만 켜 두는 sleep.
- **보안 domain (2026-12-22)**: 접근의 보안 속성은 의미가 다른 세 bit를 지원해야 함: TrustZone의 secure, 별도 RoT용 secure, hardware 권한 구별용 secure. TZPC/TZASC 모델과 bus window의 gate는 이 셋을 전제로 함. 나머지 두 bit의 상세 정의는 나중에 받음.
- **TrustZone bit의 극성 (2026-12-22)**: hardware 속성과 TZPC의 저장값은 NS 기준(0 = secure, 1 = non-secure). QEMU 내부 표현(`attrs.secure`는 1 = secure)으로는 gate 출력 한 곳에서만 바꾸고 `attrs.space`도 같이 채움.

## 2. 지금의 `msoc`

| 항목 | 상태 |
|---|---|
| CPU | `-cpu max` 8개, core마다 host thread 하나(MTTCG). 주파수 개념 없음. `cpufreq` 없음, `cpu_capacity` 전부 1024 |
| guest 시간 | generic timer 1 GHz 하나. 값은 host의 monotonic 시계(VM 정지 시간 제외) |
| SFR 접근 | 모델 함수 호출. 지연 모델 없음. PL011 register read 한 번이 약 95 ns(측정) |
| PMU | `0x11860000`, register 배열(`RST_STAT`, `INFORM`, software reset만 동작) |
| CMU | 없음. SFR window(`0x10000000` + 64 MiB)는 0으로 읽힘 |
| secure RAM | `0x02020000`부터 224 MiB. Exynos의 APM SRAM 주소(`0x0203B000`)와 겹침 |
| sleep | TF-A에 SYSTEM_SUSPEND 없음. kernel은 `s2idle`만 제공 |

## 3. QEMU에서 확인한 것

- **A + M을 한 머신에**: upstream 선례 `ast2700fc`(cortex-a35 4개 + cortex-m4 2개, M core마다 자체 memory container). `armv7m`의 `memory` link, `init-svtor`, `start-powered-off` 사용.
- **core 수**: TCG thread context가 `smp.max_cpus`로 제한되므로 `-smp 8,maxcpus=N`. `maxcpus`를 늘려도 device tree는 같음(seed 제외).
- **reset 해제**: `arm_set_cpu_on_and_reset()`, `arm_set_cpu_off()` 선례(`hw/misc/iotkit-sysctl.c` 등).
- **M core의 clock**: `armv7m`은 `cpuclk` 연결 필수(SysTick 주기).
- **deep sleep**: NVIC가 `SCR.SLEEPDEEP`을 무시(RAZ/WI). auto power gating에는 작은 QEMU patch가 필요.
- **전원**: reset container와 Clock API는 있고 power domain 개념은 없음. QEMU의 suspend 상태는 모든 vCPU를 멈추므로 ALIVE core가 도는 sleep에는 맞지 않음.
- **외부 연결 수단**: `hw/remote`, `vfio-user`, vhost-user는 PCI와 virtio 전용. remote-port(Xilinx fork)는 이 트리에 없음. RTL이나 emulator와 연결하려면 경계에 bridge device를 직접 만들어야 함.

### 3.1 시간과 속도 측정 (bare-metal 2-명령 loop, `-M virt`)

| 조건 | 결과 |
|---|---|
| 제한 없음 | 명령 20억 개에 1.02 ~ 1.10 s (약 1,900 MIPS) |
| `-icount shift=0` | guest 2.000 s, host 3.9 s |
| `-icount shift=2` | guest 8.000 s, host 3.9 s |
| icount, 옆 core도 실행 | 같은 일이 guest 시간으로 1.6배 |
| 명령 수 상한 100 / 200 / 400 MIPS | 4.000 / 1.999 / 0.999 s (목표 4 / 2 / 1) |
| 명령 수 계측만 켬 | 30 ~ 50 % 느려짐 |

- **icount**: 명령 수가 곧 시간. 모든 core가 thread 하나에서 돌고(부팅 최소 3.5배, 기록된 CPU 시간으로 계산) 시간을 나눠 써서 core별 주파수가 되지 않음. process 전체에만 적용.
- **기본 `ips` plugin**: core 2개에서 종료 시 멈춤. 그대로는 쓸 수 없음.

### 3.2 2의 거듭제곱 속도 단계 (실험용 plugin)

core가 CPU 시간 t를 쓰면 t × (2^n − 1)만큼 재우는 방식. 명령 수를 세지 않음.

| 단계 | 목표 | 측정 |
|---|---|---|
| 1/2 | 2배 | 2.06배 |
| 1/4 | 4배 | 4.8 ~ 5.3배 |
| 1/8 | 8배 | 10.5배 |
| 1/16 | 16배 | 27.7배 |
| 1/64 | 64배 | 106배 |

- 재우는 시간 계산은 정확. 자주 자는 thread는 host에서 명령당 실행 시간이 늘어남(0.71 → 0.9 ~ 1.19 ns).
- core 2개에 서로 다른 단계를 줘도 독립 동작. 한 번은 1/4 설정에서 약 20배가 나왔고 재현되지 않음.
- 사용자 판단(2026-12-20): 이 정도 차이면 도입 가능.

## 4. Exynos 2600의 APM (ESCA)

S5E9965는 ACPM의 후속인 ESCA만 사용한다(`CONFIG_EXYNOS_ESCA=m`, IPC는 `esca_ipc_v3.c`).

### 4.1 구성

| 항목 | PHY layer (APM0) | APP layer (ASM) |
|---|---|---|
| core 수 | 2 | 1 |
| SRAM | `0x0203B000`, 0x57000 | `0x02092000`, 0x8000 |
| firmware 자료구조 위치 | SRAM + 0xE300 | SRAM + 0x7D00 |
| AP로 오는 interrupt | `MAILBOX_APM12AP` | `MAILBOX_ASM2AP` |
| plugin | SPMI, FLEXPMU, SCI, GPADC, MFD, DVFS, DMC, FVP | DM, THERMAL, LLC, BCM, WOW, MIF_GOV, NPUTHERM |

- **firmware 적재**: kernel driver에 적재 코드 없음. 부팅 단계에서 이미 올라와 있음. Exynos850 bootloader(`src/lk-exynos`)도 APM의 client로만 동작.
- **주변 장치**: APM RTC(`0x14900090`)의 32-bit tick, 주기 30,517 ns. DVFS 시각 기록에 사용.
- **주파수-전압 표(fvmap)**: APM0 SRAM + 0x48A00. kernel이 부팅 때 읽음.

### 4.2 IPC v3

- kernel이 SRAM의 `struct esca_framework`를 읽어 `ipc → domains → channels`와 mailbox 배치(`struct ipc_hw`: `polarity`, `max_irqs`, `offset_intgr/intcr/intmr/intsr/intmsr/issr`)를 얻음. mailbox 주소도 firmware가 알려 줌.
- **보내기**: 명령 word를 mailbox `ISSR`에 쓰고 `INTGR`로 채널 bit를 올림. firmware가 `data[3]`에 `0x2AFE2AFE`, `data[0]`에 응답 구조체의 SRAM offset을 적을 때까지 10 µs 간격으로 polling.
- **받기**: 응답 구조체의 `slave_responded`가 `0xE2CAE2CA`가 되면 `data[]`를 복사하고 `master_received`에 `0xA9A9A9A9`를 씀.
- **가상 채널**: 채널 번호가 firmware가 알린 수 이상이면 번호를 `cmd[0][20:16]`에 넣어 채널 0으로 보냄.
- **동기 / 비동기**: 채널 flag(firmware가 정함)로 결정.
- **응답 queue의 lock**: kernel과 firmware가 SRAM의 `mplock`을 함께 씀.
- **시간 제한**: 응답 75 ms(firmware가 준 값이 있으면 그 값), interrupt 대기 15 ms × 5회. 넘으면 ramdump 뒤 watchdog 만료. SRAM read는 3회 연속 같은 값이 나와야 통과.
- **framework 명령**: bit 22 STOP(reboot 때 firmware를 멈춤), bit 27 APM watchdog reset.

### 4.3 AP와 firmware의 역할

| 일 | 주체 | 방법 |
|---|---|---|
| DVFS(전 domain) | firmware | AP는 {domain, kHz, 명령, 시작 tick} 4 word 전송. CMU/PLL은 firmware가 쓰고 AP는 읽기만 함 |
| CPU DVFS 경로 | – | cpufreq `fast_switch` → `ESCA_IPC_PHY__NOTI_FS`(비동기, 명령 7). 완료는 같은 채널로 {domain, kHz, 시작/끝 tick} |
| 그 밖의 DVFS | – | APP layer의 DM plugin(`DM_FREQ_REQ` 등 메시지 15종), 완료는 `DM_SYNC` |
| PMIC, ADC | firmware | MFD 채널 4 word(register, 기능, 값, SID) |
| power domain on/off | AP | `<PD>_CONFIGURATION` bit 0을 쓰고 `<PD>_STATUS`를 최대 200 ms polling. IPC 없음 |
| CPU idle 단계 | AP가 알림 | PMU `CPU_INFORM`(0xF4 + 4n): 1 C2, 2 cluster off, 3 SICD, 4 sleep |
| sleep 진입/복귀 | 양쪽 | PMU `SPARE0`(0x3A0)에 (phase << 8 \| mode)를 쓰고 `SPARE_CTRL`(0x3C30) bit 0을 올림. firmware가 상위 16 bit에 같은 값을 되돌림 |
| wake-up 원인 | AP가 읽음 | PMU `WAKEUP_STAT`(0x3B50, 0x3B54), mask는 0x3B44, 0x3B64 |

- **PMU_ALIVE**: `0x14860000`. `offset | 0xC000`에 bit 번호를 쓰면 set, `offset | 0x8000`은 clear.
- **실제 전원 차단 주체**: AP source에는 보이지 않음. firmware(flexpmu)가 하는 것으로 추정.

## 5. sub-system 표 (S5E9965에서 빌드되는 driver 기준)

| sub-system | core | firmware 적재 | 주소 변환 | 알림 방식 | 메시지 위치 |
|---|---|---|---|---|---|
| APM (ESCA) | 2 + 1 | 부팅 단계 | – | 공용 mailbox IP | mailbox와 SRAM |
| CHUB | Cortex-M55 | kernel이 SRAM에 복사 | BARAC 2개 | 공용 mailbox IP | SRAM의 queue |
| VTS | MCU | kernel이 SRAM에 복사 | BAAW | 공용 mailbox IP | `ISSR0–5`와 SRAM |
| DCPU (빌드 안 됨) | MCU | kernel이 SRAM에 복사 | block 안 remap register | 공용 mailbox IP | `ISSR`과 SRAM |
| PSP (보안 processor) | – | kernel에 없음 | 찾지 못함 | 공용 mailbox IP | mailbox 안 120 byte 영역 |
| DBGC | – | kernel에 없음 | 찾지 못함 | 공용 mailbox IP | mailbox 안 |
| ABOX | Cortex-A32 3개 | kernel이 SRAM과 DRAM에 복사 | SysMMU | 자체 GIC-400의 SGI | DRAM의 ring |
| AUDSP | HiFi5 | kernel이 TCM과 DRAM에 복사 | SysMMU | ABOX IPC 경유 | ABOX의 queue |
| NPU | 제어 CPU + NPU core | kernel이 예약 DRAM에 복사 | SysMMU | IP 내부 register | DRAM의 mailbox |
| MFC × 2 | 내장 RISC | kernel이 DRAM에 복사 | SysMMU | IP 내부 register | SFR과 DRAM queue |
| APV | 내장 RISC | kernel이 DRAM에 복사 | SysMMU | IP 내부 register | SFR과 DRAM |
| modem, GNSS | 외부 chip | userspace | PCIe 쪽 SysMMU | PCIe doorbell / MSI, SPI / GPIO | DRAM의 ring |

- **공용 mailbox IP의 배치**: `MCUCTL` 0x00, `INTGR0` 0x08, `INTCR0` 0x0C, `INTMR0` 0x10, `INTSR0` 0x14, `INTMSR0` 0x18, `INTGR1` 0x1C, `INTCR1` 0x20, `INTMR1` 0x24, `INTSR1` 0x28, `INTMSR1` 0x2C, `ISSR`은 0x100부터. AP는 `INTGR1`의 하위 16 bit로 보내고 `INTSR0`의 상위 16 bit로 받음.
- **PSP**: mailbox `0x129E0000`. AP → PSP는 `INTGR1`, PSP → AP는 `INTSR0[23:16]`. 자료는 mailbox 안의 영역(길이 register 4개 + 양방향 120 byte). AP 쪽 driver(`psp`, `custos`)만 있고 firmware는 없음.
- **firmware 검증**: kernel이 복사한 뒤 EL2에 검증을 요청(S2MPU, hypervisor call). 이 chain에서 대응 방법은 미정.
- **reset과 전원**: sub-system마다 PMU 하위 block(`STATE_CONFIGURATION`, `STATUS`, `CPU_OPTION`, `CPU_OUT`). MFC의 하위 block에는 hardware auto power gating 제어 bit가 있음.
- **풀지 않았거나 빠진 것**: camera ICPU, GPU, WLBT.

## 6. kernel(GKI 6.18) 쪽 사실

- 내장: `REMOTEPROC`, `RPMSG`, `MAILBOX`, `CPU_FREQ`(schedutil), `ARM_SCMI_CPUFREQ`. 꺼짐: `CPUFREQ_DT`, `COMMON_CLK_SAMSUNG`, `RPMSG_VIRTIO`, `RPMSG_NS`.
- `TRIM_UNUSED_KSYMS=y`. module이 쓸 수 있는 symbol은 export 목록 안으로 제한(remoteproc, rpmsg, mailbox, virtqueue 계열은 있음).
- tree에 upstream ACPM driver(`exynos-acpm.c`, `exynos-mailbox.c`)가 있으나 한 세대 전 방식. ESCA v3 driver는 vendor source에서 6.18로 옮겨야 함.
- module 빌드 경로는 `scripts/ko_build.sh`(tree 안 source는 `INTREE_SRC`).

## 7. 열려 있는 것

- APM core의 종류. source에는 NVIC, MPU, SysTick 사용만 보임.
- ESCA 채널 중 어느 것이 실제 채널이고 어느 것이 가상 채널인지(firmware 표가 정함).
- APM firmware를 싣는 부팅 단계.
- memory map을 Exynos850 기준으로 유지할지 Exynos 2600 기준으로 옮길지. 어느 쪽이든 secure RAM과 APM SRAM의 겹침은 풀어야 함.
- kernel 쪽을 vendor driver 그대로 옮길 범위(ESCA core만, 또는 cal-if / DM / cpufreq까지).
- Android 실제 코드에서의 속도 단계 정확도와 부팅 시간 영향. 측정은 모두 2-명령 loop.
- EL3와 PSCI 쪽 sleep 처리. vendor source에 없음.
