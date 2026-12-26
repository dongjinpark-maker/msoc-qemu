# architecture.md — 구조 설명

> 계획과 진행 기록은 `plan.md`에 있다. 이 파일은 "무엇이 어떤 층에 있고, 단계마다 무엇이 바뀌는지"를 설명한다.
> 실제로 확인한 내용과 예정 사항을 구분해서 쓴다. 확인한 내용에는 날짜를 붙인다.

## 1. 층 구조

2026-12-12 검증 구성은 `MSOC_SECURE_OS=hafnium MSOC_SP=trusty`다. 첫 번째 init 단계에서 FF-A와 Trusty 모듈 6개를 불러온다. 한 장 요약은 [overview/brief](overview/brief/index.html)(2026-12-15).

```
┌──────────────────────────────────────────────────────────────────┐
│ Android userspace (사전 빌드: system / vendor / product ...)      │  ← AOSP를 빌드하기 전까지 고정
├──────────────────────────────────────────────────────────────────┤
│ Linux kernel: GKI Image (사전 빌드) + vendor 모듈(.ko)            │  ← EL2에서 시작, pKVM 초기화 (S5). .ko는 modules/ (S2)
├──────────────────────────────────────────────────────────────────┤
│ 부트로더: LK (upstream + bootloader/ overlay)                     │  ← S3c에서 U-Boot를 대체
├──────────────────────────────────────────────────────────────────┤
│ 펌웨어: iROM → BL1 → EPBL → BL2 → EL3_Monitor, 서명 검증          │  ← S3d, S3f. ECDSA P-384, GICv3
│ Secure world: Hafnium (S-EL2) → Trusty (S-EL1 partition)          │  ← S5. S4 구성에서는 Hafnium 없이 Trusty를 S-EL1에서 직접 실행
├──────────────────────────────────────────────────────────────────┤
│ QEMU 머신: `msoc` (자체 머신, `virt` 파생), 자체 빌드 QEMU 11.1.4 │  ← S3e에서 추가. `virt`도 선택 가능
├──────────────────────────────────────────────────────────────────┤
│ 호스트: Cuttlefish 호스트 도구(cvd) + QEMU wrapper (TCG) on WSL2  │
└──────────────────────────────────────────────────────────────────┘
```

어느 층을 쓸지는 `scripts/qemu-wrap/config.sh`로 고른다. `QEMU_SELECT`(`bundled`/`built`), `BOOTLOADER_SELECT`(`uboot` = S1 구성, `lk` = S3c, `tfa` = S3d), `MACHINE_SELECT`(`virt`/`msoc` = S3e 이후. `msoc`는 항상 TF-A 체인으로 부팅하고 `QEMU_SELECT=built`가 필요하다). `msoc`의 GIC 버전, CPU 옵션, secure OS 유무는 firmware를 빌드할 때 정해지고(`scripts/tfa_build.sh msoc`의 `MSOC_GIC_VERSION`, `MSOC_SECURE_OS`), 그 결과가 `build/msoc/machine.conf`에 적혀 wrapper가 읽는다. 2026-12-13부터 `QEMU_RAM`(`memfd` 기본 / `file`)과 `QEMU_PROFILE`(`0` 기본 / `1`)이 더 있다(5절). `msoc`의 CPU 수도 firmware를 빌드할 때 정한다(`MSOC_CPUS`, 기본 8). `machine.conf`에 적히고 `scripts/s1_launch.sh`가 `cvd create --cpus`로 넘긴다. `QEMU_SMP`는 비교 측정용으로, 기기를 새로 만들지 않고 다음 guest 재부팅부터 CPU 수만 바꾼다(5절).

### 부팅 단계의 이름 (2026-12-12)

`msoc` 체인의 단계는 Exynos 표기로 부른다. 문서, 개요 페이지, console이 같은 이름을 쓴다. Exynos의 순서는 iROM → BL1 → EPBL → BL2(non-secure) → EL3_Monitor → LK다(2026-12-12 사용자 확인).

| Exynos 표기 | 이 환경 | TF-A에서의 이름 | boot storage slot | console |
|---|---|---|---|---|
| iROM | boot ROM (`build/msoc/rom.bin`). BL1과 EPBL을 올리고 검증한 뒤 EL3에서 BL1으로 jump한다 | BL1 (`bl1.bin`) | flash0에 따로 있다 | `iROM:` |
| BL1 | 4 KiB block. 진입하면 EPBL로 jump한다 | 없음 (`stage_stub.S`) | `fwbl1` | 출력 없음 |
| EPBL | EL3에서 돈다. BL2를 올려 검증하고 non-secure EL1에서 실행한 뒤, always-on sub-system의 firmware를 올려 시작시키고(2026-12-20), EL3_Monitor, secure world, LK를 올리고 검증해 EL3_Monitor로 jump한다 | BL2 (`bl2.bin`, EL3용 빌드) | `epbl` | `EPBL:` |
| BL2 (non-secure) | 4 KiB block. system 초기화 단계다. EPBL이 ERET으로 non-secure EL1에 진입시키고, 끝나면 SMC로 EPBL에 돌아온다. 이 machine에는 초기화할 것이 없어 한 줄을 내고 돌아간다 | 없음 (`bl2_dummy.S`) | `bl2` | `BL2:` |
| EL3_Monitor | EL3에 남는 monitor (PSCI, SMC, SPMD) | BL31 (`bl31.bin`) | `el3_mon` | `EL3_Monitor:` |
| LK | 부트로더 | BL33 | `bootloader` | `welcome to lk` |

- console의 이름은 TF-A 메시지에 단계 이름 macro를 넣어 바꿨다(`patches/tfa/0002`, 값은 `tfa/plat/msoc/include/platform_def.h`의 `STAGE_NAME_BL1`, `STAGE_NAME_BL2`, `STAGE_NAME_BL31`). 바뀌는 것은 release 빌드에 나오는 NOTICE 줄이다(version, `Booting …`). debug 빌드에만 나오는 INFO, WARN 줄은 TF-A 이름 그대로다.
- code의 식별자(`IMAGE_BL1`, `BL31_IMAGE_ID`)와 TF-A 산출물 이름(`bl1.bin`, `bl2.bin`, `bl31.bin`)은 TF-A 이름 그대로다. TF-A의 BL2가 EPBL이므로 code의 `IMAGE_BL2`, `BL2_IMAGE_ID`, `bl2_*()`와 산출물 `bl2.bin`은 EPBL을 뜻한다. 체인의 BL2는 `bl2_dummy.S`이고 산출물은 `stage_bl2.bin`이다.
- 세 단계의 역할은 2026-12-12에 사용자가 정했다. BL1은 단계로만 둔다: EPBL로 jump하는 명령만 가진 4 KiB block이다. EPBL은 다음 단계를 올리고 검증하는 일을 모두 맡는다: TF-A의 BL2를 EL3에서 돌게 빌드한 것이다. BL2는 non-secure EL1에서 도는 system 초기화 단계이고, 이 환경에는 DRAM 초기화 같은 일이 없어 dummy다. iROM은 `fwbl1`과 `epbl`을 검증하고 나머지 slot은 EPBL이 검증한다. 자세한 것은 S3f "BL1, EPBL, BL2".
- console의 순서는 `iROM: Booting BL1` → `EPBL: v2.14…` → `SB: bl2: …` → `EPBL: Booting BL2` → `BL2: system initialisation at EL1: …` → `EPBL: BL2 returned by SMC from non-secure EL1` → sub-system firmware의 `SB: esca_…` 줄과 `EPBL: esca_…: firmware … is running`(2026-12-20) → 나머지 slot의 `SB:` 줄 → `EPBL: Booting EL3_Monitor` → EL3_Monitor의 줄들이다. 그 직전 구조(EPBL이 4 KiB block이고 TF-A의 BL2가 S-EL1에서 `BL2:`로 나오던 구조)는 tag `epbl-smc-done`과 `logs/`의 209~216번에 있다.
- iROM, BL1, EPBL, EL3_Monitor는 EL3에서, BL2는 non-secure EL1에서 돈다. BL2가 non-secure EL1이라는 것은 사용자가 확인한 Exynos의 구조다.
- secure world(`tzsw` slot의 Trusty 또는 partition package, `spmc` slot의 Hafnium)는 Exynos의 TZSW/LDFW 자리이고 이름은 그대로 둔다. TF-A에서는 BL32다.
- `virt` 구성(S3d)은 TF-A의 QEMU 플랫폼을 그대로 쓰므로 TF-A 이름으로 적는다. console도 TF-A 이름이다.
- 2026-12-12 이전의 로그(`logs/`의 193번까지)는 iROM을 BL1, EL3_Monitor를 BL31로 적었다. BL1과 EPBL block은 `logs/`의 201번부터 있다. EPBL이 TF-A의 BL2가 되고 BL2가 non-secure EL1의 block이 된 것은 217번부터다.

### CPU가 관찰하는 하드웨어와 모델의 한계 (2026-12-12)

[메모리 맵과 테스트 ROM 관찰값](overview/lab/observed.txt) · [프로젝트 펌웨어의 MMIO 기록](overview/lab/firmware.txt) · 테스트 ROM `overview/lab/probe.S`와 실행 script `probe.py`

- `msoc_init()`은 메모리 맵을 정하고 부모인 `virt`의 초기화 함수를 호출한다. 그 위에 미구현 SFR 영역과 Chip ID, PMU를 등록한다. 일반 RAM은 호스트 메모리로 연결되고 MMIO는 장치 콜백으로 전달된다. `memory_region_ops_*` 추적은 CPU의 모든 메모리 접근을 보여주지 않는다.
- PMU의 `RST_STAT`과 `SYSTEM_CONFIGURATION`은 별도 쓰기 동작이 있다. 나머지 offset은 배열에 저장되므로 실제 레지스터의 존재와 기능을 읽기만으로 판정할 수 없다. 같은 프로세스의 SWRESET에서 INFORM0이 유지됐지만 래퍼는 재부팅 때 QEMU 프로세스를 새로 만든다.
- 테스트 ROM은 UART 초기화 없이 PL011 출력에 성공했고 DRAM 설정 없이 0x81000000을 읽고 썼다. 실제 펌웨어의 첫 문자나 DRAM 사용 가능 시점을 판단하려면 대상 RTL에서 전원·클록·리셋·핀과 PHY 조건을 대조해야 한다.

## 2. 고정되는 것과 바꿀 수 있는 것

AOSP를 빌드하지 않는 동안 Android userspace는 사전 빌드 Cuttlefish 이미지다. 이 vendor 이미지는 Cuttlefish 가상 HW를 기대한다.

| 구분 | 내용 |
|---|---|
| 고정 (Android가 보는 장치) | virtio-pci 장치들(블록, 네트워크, GPU, 입력, 콘솔), PCIe ECAM 호스트, PL011 콘솔, GIC(Cuttlefish는 `gic-version=2`를 넘기지만 `msoc`에서는 wrapper가 firmware에 맞춰 3으로 바꾼다. Android는 둘 다 동작), generic timer |
| 고정 (호스트 쪽 동반 프로세스) | Cuttlefish 호스트 데몬. 일부 HAL(oemlock, Weaver 등)은 virtio-console 포트 너머의 호스트 프로세스와 통신한다. KeyMint와 Gatekeeper는 2026-12-13부터 Trusty의 app을 쓴다(3절 "KeyMint, Gatekeeper, secure storage를 Trusty로") |
| 변경 가능 | QEMU 머신 정의(메모리 맵, 리셋 벡터, EL3/EL2), 커널 이전 펌웨어 체인, 새로 추가하는 MMIO 장치와 그 `.ko` 드라이버, 커널과 initramfs(교체 가능) |
| AOSP 빌드 없이 바꾼 것 | 저장 장치(virtio-blk → UFS, 2026-12-22), KeyMint와 Gatekeeper HAL: odm partition, vendor ramdisk, bootconfig로 바꿀 수 있는 범위 |
| AOSP 빌드 후에만 가능 | 그 밖의 vendor HAL 교체, partition 구성 변경 |

## 3. 단계별 구성

### S1: 기본 동작 (stock `virt`) — 2026-12-10 확인

실행 주체는 Cuttlefish `cvd`다. 디스크를 조립하고 호스트 데몬을 띄운 뒤 QEMU를 실행한다.

```
cvd create (scripts/s1_launch.sh)
 ├─ assemble_cvd: overlay/composite 디스크, bootconfig, U-Boot 환경 생성
 ├─ run_cvd: 호스트 데몬 실행 (secure_env, modem_simulator, webRTC, socket_vsock_proxy, cf_vhost_user_input ...)
 └─ scripts/qemu-wrap/qemu-system-aarch64   ← --qemu_binary_dir로 끼운 wrapper
     ├─ vhost_device_vsock                  ← 사용자 공간 vsock 데몬 (WSL2 우회)
     ├─ scripts/qemu_reset_watch.py         ← 게스트 재부팅 감지 (추가 QMP socket)
     └─ 번들 QEMU 10.2.90 (TCG)
```

확인된 QEMU 구성 (`logs/qemu_cmdline.log`):

| 항목 | 값 |
|---|---|
| 머신 | `virt,gic-version=2,usb=off,dump-guest-core=off,memory-backend=vm_ram` (EL3/TrustZone 없음) |
| CPU, 메모리 | `-cpu max`, `-smp 4`, 4096MB (`memory-backend-file`, `share=on`) |
| 펌웨어 | `-bios etc/bootloader_aarch64/bootloader.qemu` (U-Boot 2025.01) |
| 스토리지 | `virtio-blk-pci-non-transitional` 3개 (OS overlay, persistent, sdcard) |
| 콘솔 | PL011 `-serial`(커널 로그), `virtio-serial-pci` 포트 31개 (hvc0 커널 로그, hvc2 logcat, hvc3~ KeyMint·Gatekeeper·Bluetooth·GNSS·oemlock·Weaver 등 호스트 데몬용 fifo) |
| 화면, 입력 | `virtio-gpu-pci` 720x1348, `virtio-mouse/keyboard-pci`, `vhost-user-input-pci` |
| 네트워크 | `virtio-net-pci` 2개 (tap `cvd-mtap-01`, `cvd-etap-01`) |
| 기타 | `virtio-rng-pci`, `virtio-balloon-pci`, `AC97`(오디오 없음), `qemu-xhci`, vsock 장치 |

부팅 흐름: QEMU 리셋 → U-Boot(EL2 또는 EL1, 확인 안 함) → boot image 로딩(AVB 상태 orange) → GKI 6.18 → Android init → Launcher3.

접속 경로:

| 용도 | 호스트 주소 | 경로 |
|---|---|---|
| adb | `127.0.0.1:6620` | `scripts/vsock_tcp_proxy.py` → unix socket `/tmp/cf_vhu_vsock_3/vm.vsock` → 게스트 vsock 5555 |
| fastboot (부트로더, fastbootd 공통) | `tcp:127.0.0.1:6520` | Cuttlefish `socket_vsock_proxy` → 브리지 `cvd-ebr` → 게스트 link-local IPv6의 TCP 5554 |
| 화면 | `adb exec-out screencap -p` | QEMU VNC는 `127.0.0.1:6444`, WebRTC 페이지는 `https://localhost:1443` (스트림 동작은 미확인) |

### S3a: 자체 빌드 QEMU — 2026-12-10 확인

- QEMU `v11.1.4`(2026-12-17까지는 `v11.1.0`) 소스 빌드(`build/qemu/qemu-system-aarch64`)를 wrapper가 실행한다. 선택은 `scripts/qemu-wrap/config.sh`의 `QEMU_SELECT`(`bundled` / `built`)로 한다.
- 머신과 장치 구성은 S1과 같다(Cuttlefish가 넘기는 인자 그대로). `-L`은 Cuttlefish 호스트 패키지의 firmware 경로를 그대로 쓴다.
- 이 시점부터 QEMU 소스를 고칠 수 있다. 머신 추가나 장치 모델은 `src/qemu`에서 작업하고 변경분은 패치로 프로젝트 저장소에 둔다.
- v11.1.4 위에 올린 패치(모든 소스의 patch 목록은 `patches/README.md`, `patches/qemu/`, `scripts/src_fetch.sh`가 적용):

  | 패치 | 내용 |
  |---|---|
  | `0001` | `virt`의 memory map을 파생 머신이 바꿀 수 있게 한다(S3e) |
  | `0002` | upstream `5a050f59`(v11.2.0. v11.1.x에는 없다)의 backport. 실패한 `STXR` 뒤의 `WFE`가 잠들지 않게 Event Register를 세운다. v11.1.0부터 TCG의 `WFE`는 실제로 CPU를 재우는데, 다른 CPU의 store로 exclusive가 깨진 경우를 깨어날 사건으로 치지 않았다. LK(Trusty)의 spin lock이 이 순서(`wfe` → `ldaxr` → `stxr` 실패 → `wfe`)라서, interrupt가 막힌 채 lock을 다투던 Trusty CPU가 깨어나지 못했다("FF-A" 절의 "Trusty driver와 TIPC") |

  | `0003` | soft TLB의 범위 flush가 index 전체를 비우지 않게 한다(`accel/tcg/cputlb.c`). 범위에 든 entry가 없으면 아무것도 하지 않고, 4096 entry 이하의 TLB는 entry를 하나씩 검사해 범위의 것만 지운다. jump cache도 해당 page의 것만 지운다(5절) |
  | `0004` | ASID가 바뀔 때 global이 아닌 translation만 지운다(`target/arm`). kernel의 global mapping, stage 2, EL2·EL3의 TLB는 남는다. `0003`이 필요하다 |
  | `0005` | `SCTLR_ELx`에서 pointer authentication key enable과 `TCF0`만 바뀌는 쓰기는 TLB를 비우지 않는다. Linux는 task를 바꿀 때 이 bit들을 쓴다 |
  | `0006` | 두 단계 translation의 TLB entry는 stage 1의 page 크기를 갖는다. pKVM의 stage 2가 1 GiB block이라 모든 entry가 1 GiB page의 일부로 취급되던 것을 없앤다 |
  | `0007` | `float32`의 min/max에서 두 operand가 normal 또는 0이면 정수 비교로 끝낸다(`fpu/softfloat.c`) |
  | `0008` | counter register(`CNTVCT_EL0` 등)를 읽을 때 BQL을 잡지 않는다 |
  | `0009` | 모든 CPU에 대한 flush를, 실행 중이 아니고 해당 TLB에 넣은 것이 없는 CPU에는 보내지 않는다. 꺼져 있거나 잠든 CPU를 그 일로 깨우지 않는다(5절) |
  | `0010` | 모든 CPU에 대한 flush(`TLBI ...IS`)를 CPU들을 세우지 않고 처리한다. 요청한 CPU는 자기 TLB를 바로 비우고 다른 CPU의 요청 목록에 넣은 뒤, 실행 중이던 CPU가 처리할 때까지만 기다린다. `0003`, `0009`가 필요하다(5절) |
  | `0019` | 간접 권한(`FEAT_S1PIE`, `-cpu max`에서 GKI가 사용)에서 clean page를 읽을 때 만드는 TLB entry에 쓰기 권한을 넣지 않는다. 넣으면 그 뒤의 쓰기가 page table walk를 거치지 않아 dirty 표시가 빠지고, kernel이 swap에서 돌아온 page를 clean으로 보고 버려 쓴 내용이 사라진다. v11.2.0과 master(2026-12-23)에도 같은 문제가 있다. 시험은 `scripts/mem_test.sh`(기기 없이), `scripts/regress.sh`의 `memory` 항목 |

  v11.1.4로 올리면서 뺀 것(그 version에 들어 있다): `0011` Store-Release와 그 뒤 Load-Acquire의 순서(RCsc, `logs/347_qemu_store_release_ordering.log`), `0012` TCG optimizer의 계산 오류(`logs/357`). 확인 프로그램은 `scripts/sb_litmus.c`, `scripts/tcg_mul_check.c`.

  exception return 뒤의 `WFE`도 같은 문제가 있고 upstream에 아직 수정이 없다(확인 프로그램: `logs/143_wfe_microtest.log`). LK의 lock은 `sevl`로 시작하고 lock을 기다리는 동안 exclusive 구간 안에 있어 이 경우에 걸리지 않는다. interrupt를 막은 채 `WFE`로 기다리는 firmware를 새로 올릴 때는 이 점을 먼저 의심한다.

### S3b~S3c: LK 부트로더 — 2026-12-10

**구성.** upstream LK(`src/lk`, git 제외)에 프로젝트 저장소의 overlay(`bootloader/`)를 얹어 빌드한다. LK의 `LKINC` 기능을 쓰므로 upstream 트리는 `patches/lk/`의 패치(2026-12-12 현재 8건) 외에는 손대지 않는다.

```
bootloader/                              LK overlay (LKINC)
  project/qemu-virt-arm64-android.mk     프로젝트: arm64, SMP off, app/exynos_main + shell
  target/qemu-virt-android/              보드 계층 (platform은 upstream qemu-virt-arm 그대로)
    include/target/boot_layout.h         고정 로드 주소 (Exynos의 *_BASE에 해당)
    boot_mem.c                           위 주소를 LK pmm에 예약
    bootinfo.c                           reboot mode (misc의 BCB에서 읽음)
    ab_update.c                          A/B 슬롯 선택 (misc+2048의 AOSP bootloader_control)
    board.c                              key/PMIC/lock state/DTB/console/bootconfig/reset hook
    kernel_jump.c, kernel_jump_asm.S     커널 handoff
  app/exynos_main/                       Exynos850 LK에서 이식한 부팅 흐름
    exynos_main.c                        부팅 모드 판단 (exynos_boot_task)
    boot/cmd_boot.c                      load_boot_images → avb_main → configure_dtb → handoff
    boot/cmd_scatter_load_boot.c         boot image v3/v4 분해, ramdisk 연결, bootconfig trailer
    boot/avb_main.c, avb_ops.c           libavb 구동 (AvbOps)
    boot/avb_root_pubkey.h               vbmeta 서명 키 (AOSP test key)
  lib/part/                              GPT 이름으로 파티션 접근 (Exynos part_* API 이름)
  lib/fastboot/                          fastboot: 명령 계층(Exynos 이식) + TCP transport + sparse image
  lib/libavb/                            AOSP external/avb(`src/avb`)를 LK용으로 빌드
```

**부팅 흐름** (`exynos_boot_task`, Exynos 순서 그대로).

1. `boot_mem_init()`, `part_init()`: 로드 주소 예약, 두 디스크의 GPT 읽기.
2. key 확인(`exynos_key_check`) → `ab_update_slot_info_bootloader()` → PMIC reset 원인(`chk_smpl_wtsr`) → reboot mode 확인. `REBOOT_MODE_FASTBOOT`이면 fastboot, 아니면 `cmd_boot`.
3. `cmd_boot`: `load_boot_images()`가 현재 슬롯의 `boot`, `init_boot`, `vendor_boot`를 고정 주소로 읽고 `cmd_scatter_load_boot`가 커널과 ramdisk(vendor → init_boot → boot 순)를 배치한다.
4. `avb_main()`: libavb로 `boot`, `init_boot`, `vendor_boot`를 검증하고 `androidboot.vbmeta.*`를 만든다.
5. `configure_dtb()`: 보드 DTB를 복사해 `/chosen`에 bootargs와 initrd 범위를 쓴다. `androidboot.*`는 cmdline에서 빼서 bootconfig trailer로 옮긴다(`load_bootconfig_v4`).
6. `board_jump_to_kernel()`: PCI bus master와 timer를 끄고, handoff stub을 identity mapping한 임시 address space로 전환한 뒤 MMU/D-cache를 끄고 커널로 jump(`x0` = DTB).

**메모리 배치** (`target/boot_layout.h`, DRAM base `0x40000000`).

| 영역 | 주소 | 예약 크기 |
|---|---|---|
| LK (QEMU가 직접 올릴 때) | `0x40100000` | (upstream 링크 주소) |
| kernel | `0x48000000` | 128MB |
| ramdisk + bootconfig | `0x50000000` | 128MB |
| DTB | `0x58000000` | 2MB |
| `init_boot` 이미지 | `0x5C000000` | 64MB |
| LK (TF-A의 BL33일 때) | `0x60000000` | (TF-A QEMU 플랫폼의 BL33 주소) |
| `boot` 이미지 | `0x70000000` | 128MB |
| `vendor_boot` 이미지 | `0x78000000` | 128MB |

**Exynos 의존 부분의 대응.** 부팅 흐름은 아래 hook만 부른다. SoC 모델이 생기면 hook 구현만 바꾼다.

| Exynos850 | 이 환경 (`target/qemu-virt-android`) | 상태 |
|---|---|---|
| reboot mode: PMU `SYSIP_DAT0` | misc의 BCB (`boot-recovery`, `boot-fastboot`, `bootonce-bootloader`) | 구현 |
| A/B: `slotinfo` 파티션 (`EXBC`), 빌드에서 꺼져 있음 | misc+2048의 AOSP `bootloader_control` (`BCAB`). Cuttlefish boot HAL과 같은 형식 | 구현 |
| lock state, rollback index: RPMB | 항상 unlocked, rollback index 저장 안 함 | placeholder |
| AVB key: keystorage SMC | 컴파일에 포함한 key | 구현 (test key) |
| AVB hash: EL3 SSS SMC | libavb 내장 SHA (SW) | 구현 |
| DTB: `vendor_boot` + `dtbo` overlay, SoC 노드 수정 | QEMU가 만든 DTB를 그대로 사용 | 구현 (overlay 없음) |
| console, 보드 bootconfig | Cuttlefish persistent disk의 `uboot_env`, `bootconfig` 파티션 | 구현 |
| key, PMIC, charger, display, DSS/ramdump | 없음 (hook이 "이상 없음" 반환) | stub |
| `SMC_CMD_END_OF_BOOTLOADER`, LDFW, root of trust 전달 | 없음 | EL3_Monitor에 SiP service를 넣을 때 |
| fastboot: USB gadget (DWC3) | TCP 5554 (LK `lib/minip`, IPv4). 주소는 bootconfig의 `androidboot.auto_eth_guest_addr` | 구현 |
| kernel 진입: identity map 상태에서 MMU off | 임시 identity mapping 후 MMU off | 구현 |

**Exynos 소스와 달라진 점.** 파일 머리 주석에 각각 적었다. 요약: (1) 파티션 전체 대신 header로 계산한 크기만 읽고 magic을 확인한다. (2) boot image v1/v2는 가져오지 않았다. (3) bootconfig는 cmdline을 거치지 않고 trailer에 직접 넣으며 32KB까지 받는다. (4) bootargs는 64칸 테이블 대신 문자열 하나로 다룬다. (5) libavb는 Exynos 트리의 사본 대신 AOSP 최신본을 쓴다.

**fastboot.** `exynos_boot_task`가 fastboot로 가면 `fastboot_start()`가 같은 thread에서 TCP 5554를 열고 기다린다(Exynos는 USB interrupt에서 처리하고 boot task는 끝난다). 명령 계층 `fastboot_cmd.c`는 Exynos의 `rx_handler` → `fb_do_*` 구조 그대로다.

- 지원: `getvar`(`all`, slot, partition 크기 등), `download`, `flash`(raw, Android sparse), `erase`(앞 32MB와 뒤 1MB만 0으로), `set_active`, `reboot`, `reboot-bootloader`, `reboot-fastboot`, `reboot-recovery`, `continue`.
- 뺀 것: `ramdump`, `diskdump`, `diskinfo`, `partinfo`, debug-snapshot 항목(Exynos debug 기능), lock/unlock(저장할 곳이 없어 실패를 돌려준다).
- 네트워크: LK는 기본적으로 NIC마다 DHCP를 시작하는데, 보드가 그 hook을 바꿔 평소에는 네트워크를 쓰지 않고 fastboot 때만 ethernet NIC(MAC `00:1a:11:e1:..`)에 주소를 준다.
- 호스트에서의 주소: `fastboot -s tcp:192.168.98.3:5554` (기기 1번 기준, 호스트의 `cvd-ebr` bridge로 직접 닿는다). Cuttlefish의 `tcp:127.0.0.1:6520` proxy는 게스트의 IPv6 link-local로 붙기 때문에 LK(IPv4)에는 닿지 않는다. fastbootd는 지금처럼 6520을 쓴다.
- download buffer: `0x80000000`부터 256MB, fastboot에 들어갈 때만 예약한다.

**Cuttlefish 연결.** wrapper가 `BOOTLOADER_SELECT=lk`일 때 `-bios <U-Boot>`를 `-kernel <lk.elf>`로 바꾼다. QEMU가 ELF를 RAM에 올리고 EL1에서 시작하며 DTB를 RAM 시작(`0x40000000`)에 둔다. LK와 커널 console은 같은 `kernel.log`로 나온다.

**단독 실행.** `scripts/lk_run_standalone.sh`는 cvd 없이 QEMU + LK + 디스크 사본(`build/dev/`)만으로 띄운다. LK는 1초 안에 뜨고 커널 earlycon까지 stdout으로 나온다. 부트로더 수정은 여기서 먼저 확인한다.

### S3d: Exynos 단계 구조의 EL3 체인 — 2026-12-10

이 절은 `virt` 구성이라 단계 이름이 TF-A의 것이다. Exynos 표기와의 대응은 1절 "부팅 단계의 이름".

**구성.** `-machine virt,...,secure=on`에서 CPU는 EL3로 reset되어 secure flash(`0x0`)의 TF-A BL1부터 실행한다. wrapper가 `BOOTLOADER_SELECT=tfa`일 때 `-bios`를 `build/tfa/flash.bin`으로 바꾸고 `-machine`에 `secure=on`을 붙인다.

```
reset (EL3)
  └ BL1   secure flash 0x00000000            TF-A bl1.bin   ← Exynos iROM (BL1, EPBL 단계는 없다)
      └ BL2   secure RAM 0x0e1xxxxx (S-EL1)  FIP에서 로드    ← Exynos BL2 (Exynos에서는 non-secure)
          └ BL31  secure RAM (EL3 상주)      PSCI, SMC      ← Exynos EL3_Monitor
              └ BL33  DRAM 0x60000000 (EL1)  LK             ← Exynos bootloader (LK)
                  └ GKI kernel 0x48000000 (EL1)
(BL32 자리는 비어 있다                                       ← Exynos LDFW / TZSW)
```

| 항목 | 값 |
|---|---|
| TF-A | v2.14.0, `PLAT=qemu`, GICv2. `scripts/tfa_build.sh` |
| flash 이미지 | `build/tfa/flash.bin`: `0x00000` `bl1.bin`, `0x40000` `fip.bin`(BL2, BL31, BL33=`lk.bin`) |
| LK 링크 주소 | `0x60000000` (TF-A QEMU 플랫폼의 BL33 주소). `LK_LOAD_OFFSET=0x20000000`으로 따로 빌드(`build/lk-bl33`) |
| DTB | QEMU가 `0x40000000`에 둔 것을 BL2가 고쳐 쓴다(`/psci` 노드 추가, method `smc`). LK는 같은 위치에서 읽는다 |
| PSCI | 커널과 LK 모두 SMC → BL31. reset은 BL31이 secure GPIO로 QEMU에 요청한다 |
| EL2 | 없음(`virtualization=off`). LK와 커널은 S1과 같이 EL1 |
| console | BL1/BL2/BL31/LK/kernel 모두 같은 PL011 → `kernel.log` |

**맞춰야 했던 것.**

- **LK의 PSCI conduit.** upstream LK는 "EL2로 진입했으면 SMC, 아니면 HVC"로 정한다. EL3 firmware 아래에서 EL1로 진입하면 HVC가 undefined다. DTB의 `/psci` method를 보드가 읽어 SMC를 고르게 했다(`patches/lk/0002`, `board_psci_conduit()`).
- **`-cpu max`와 TF-A의 feature 설정.** Cuttlefish는 `-cpu max`를 쓴다. TF-A QEMU 플랫폼이 켜지 않는 feature(FPMR 등)를 커널이 쓰면 EL3 trap이 없어 undefined instruction으로 panic한다. `tfa_build.sh`에서 `ENABLE_FEAT_FPMR=2` 등 관련 옵션을 "CPU에 있으면 켬"으로 넘긴다.
- **EL2를 켜면(`virtualization=on`) 부팅하지 않는다.** TF-A가 LK를 EL2로 넘기고 LK가 EL1로 내려오는데, LK의 EL2 설정이 최소한이라 커널의 pointer authentication 등의 접근이 EL2로 trap되는 것으로 보인다(원인은 확정하지 않았다). 커널을 EL2로 넘기려면(pKVM) LK에 EL2 handoff가 필요하다.

**Exynos와 아직 다른 점.** BL2 → EL3_Monitor → LK의 순서는 같다. BL1과 EPBL 단계가 없고, BL2가 non-secure가 아니라 S-EL1에서 돌며, 이미지 형식은 TF-A의 FIP다. Exynos850은 eMMC `boot0`에 `fwbl1`/`epbl`/`bl2`/`bootloader`/`el3_mon`을 raw offset으로 두고, 각 단계가 다음 단계의 서명을 검증한다. 여기서는 TF-A trusted boot를 켜지 않았으므로 BL1 → BL2 → BL31 → LK 사이에는 검증이 없다. LK 이후(`boot`/`init_boot`/`vendor_boot`)만 AVB로 검증한다.

### S3e: 자체 머신 타입 `msoc` — 2026-12-11

**구성.** QEMU에 머신 타입 `msoc`를 추가했다. `virt`를 상속해 CPU, GIC, PCIe host, secure memory, DTB 자동 생성을 그대로 쓰고, 메모리 맵과 reset 동작, SoC 전용 블록만 바꾼다. Android가 보는 장치(virtio-pci, PL011, generic timer)는 종류가 같고 주소만 다르다.

| 구성 요소 | 위치 | 내용 |
|---|---|---|
| 머신 소스 | `machine/hw/arm/msoc.c` | 메모리 맵 테이블, chip ID, PMU. `scripts/src_fetch.sh`가 `src/qemu/hw/arm/`에 symlink로 건다 |
| `virt` 패치 | `patches/qemu/0001-*.patch` | `VirtMachineClass`에 `base_memmap` 포인터 추가. 파생 머신이 low memory map을 통째로 바꿀 수 있다. `virt` 자체의 동작은 그대로다 |
| TF-A 플랫폼 | `tfa/plat/msoc/` | `plat/qemu`를 재사용하고 `platform_def.h`(주소)와 `msoc_pm.c`(reset)만 따로 둔다. `src/tfa/plat/msoc`로 symlink |
| LK 플랫폼 | `bootloader/platform/msoc/` | upstream `platform/qemu-virt-arm`에서 주소만 바꾼 것. project는 `msoc-arm64-android`, 보드 코드(`target/qemu-virt-android`)는 두 머신이 공유한다 |
| 빌드 | `scripts/tfa_build.sh msoc` | S3e 시점에는 `build/tfa/flash-msoc.bin`(TF-A BL1 + FIP). S3f부터 `build/msoc/rom.bin` + `build/msoc/boot0.img` |

**메모리 맵.** 기준은 공개 Exynos850 값이다(Linux `exynos850.dtsi`, 공개 LK의 `exynos3830.h`와 대조). 2026-12-20에 기준을 Exynos 2600으로 옮겼다. 아래 표는 그 전의 값이고, 지금의 값은 "memory map을 Exynos 2600 기준으로, always-on sub-system" 절에 있다.

| 주소 | 크기 | 내용 | Exynos850 대응 |
|---|---|---|---|
| `0x0000_0000` | 16 MiB | flash0: boot ROM. reset vector. secure 전용 | iROM (BL0) |
| `0x0100_0000` | 16 MiB | flash1: 부트 스토리지 자리 (S3f에서 사용) | eMMC `boot0` |
| `0x0202_0000` | 15.9 MiB | secure RAM: BL1(`0x0202_3000`, 4 KiB), EPBL(`0x020c_b000`), EL3_Monitor, iROM data, secure OS | iRAM `0x02020000` |
| `0x1000_0000` | 4 KiB | chip ID. `PRO_ID` = `0xE3830000` | `chipid@10000000` |
| `0x1186_0000` | 64 KiB | PMU: `RST_STAT`(+0x404), `INFORM0~3`(+0x800~), `SYSIP_DAT0`(+0x810), `SYSTEM_CONFIGURATION`(+0x3A00) | `system-controller@11860000` |
| `0x12a0_1000` / `0x12a0_2000` | 4 / 8 KiB | GIC distributor / CPU interface (GICv2) | GIC-400 `0x12a01000` |
| `0x1382_0000` | 4 KiB | console UART. IP는 PL011 | `serial@13820000` (IP는 Exynos UART) |
| `0x1383_0000` | 4 KiB | secure UART (TF-A crash console) | 실제 SoC에서는 `i2c_0` 자리 |
| `0x1000_0000`~`0x13ff_ffff`의 나머지 | | `unimplemented-device`: 접근은 `-d unimp`로 기록되고 0을 읽는다 | CMU, MCT, WDT, GPIO 등 |
| `0x1c00_0000`~`0x1e20_1fff` | | SoC에 대응이 없는 `virt` 장치: platform bus, RTC, fw_cfg, GPIO, secure GPIO, virtio-mmio | — |
| `0x2000_0000` | 752 MiB | PCIe MMIO. I/O는 `0x4eff_0000`, ECAM은 `0x40_5000_0000`(highmem) | — |
| `0x8000_0000` | | DRAM | DRAM `0x80000000` |

DRAM 안의 배치(4 GiB 기준): DTB `0x8000_0000`(QEMU가 생성), kernel `0x8800_0000`, ramdisk `0x9000_0000`, kernel용 DTB `0x9800_0000`, LK `0xa000_0000`, 이미지 로드 버퍼 `0xb000_0000`~, fastboot 버퍼 `0xc000_0000`. `virt` 구성에서 DRAM 시작만 `0x4000_0000` → `0x8000_0000`으로 옮긴 것이다(`boot_layout.h`의 `DRAM_BASE = MEMBASE`).

**reset.**

- power-on: CPU는 EL3로 reset되어 `0x0`의 iROM부터 실행한다. `-machine msoc`만으로 EL3가 켜진다(`virt`의 `secure=on`이 기본값).
- SW reset: PSCI `SYSTEM_RESET` → EL3_Monitor → PMU `SYSTEM_CONFIGURATION`의 `SWRESET_SYSTEM`(bit 1)에 1을 쓴다. Linux `exynos850.dtsi`의 `syscon-reboot`와 같은 레지스터다. 모델은 `RST_STAT`에 `SWRESET`(bit 29)을 기록하고 시스템을 reset한다. power-on 직후의 `RST_STAT`는 `PIN_RESET`(bit 16)이다.
- PMU 레지스터는 always-on 영역으로 보고 시스템 reset에서 지우지 않는다. LK가 부팅 때 `rst_stat`를 Exynos 부트로더와 같은 형식으로 출력한다(`rst_stat:0x10000 / PINRESET`, SW reset 뒤 `rst_stat:0x20000000 / SWRESET`). 단, Cuttlefish 아래에서는 WSL2 우회(4절) 때문에 guest reset마다 QEMU 프로세스가 새로 뜨므로 값이 유지되지 않는다. standalone 실행(`RESET_STAYS=1 BOOT_CHAIN=msoc scripts/lk_run_standalone.sh`)에서는 유지된다.
- power off는 아직 `virt`의 secure GPIO 경로다.

**주소가 바뀌어서 맞춘 것.**

- **커널 command line의 `earlycon`.** Cuttlefish가 `uboot_env`에 써 둔 값은 `virt`의 UART 주소(`0x9000000`)다. LK가 DTB의 `/chosen/stdout-path`가 가리키는 UART 주소로 바꿔 넣는다(`board_fix_earlycon`).
- **bootconfig의 `androidboot.boot_devices`.** Android는 이 이름(PCIe host의 주소, `<addr>.pcie`)으로 디스크를 찾는다. `virt`에서는 `4010000000.pcie`, `msoc`에서는 `4050000000.pcie`다. LK가 DTB의 `pci-host-ecam-generic` 노드 주소로 바꿔 넣는다(`board_fix_boot_devices`). 고치지 않으면 first stage init이 `super`를 찾지 못한다.
- **LK GIC 드라이버.** distributor 영역이 64 KiB 미만이면 panic한다. GICv2(GIC-400)는 4 KiB이므로 GICv2일 때는 4 KiB를 허용했다(`patches/lk/0005`).
- **TF-A.** `PLAT=msoc`는 `plat/qemu/qemu/platform.mk`를 include하고 include 경로 앞에 자기 `platform_def.h`를 둔다. `plat/qemu/common`에 `PLAT_qemu` 조건부 코드가 있어 같은 define을 넘긴다.

**Exynos와 아직 다른 점.** 주소와 reset 경로는 맞췄지만 IP는 `virt`의 것이다: UART는 PL011, timer는 generic timer(MCT 없음), clock/pinctrl 없음. 스토리지는 virtio-blk이고 부트 이미지는 여전히 FIP다(S3f에서 변경). SoC 블록 모델이 늘어나 `virt` 상속이 걸림돌이 되면 독립 머신으로 분리한다.

### S3f: boot storage와 단계 간 서명 검증 — 2026-12-11

**구성.** FIP를 걷어내고 SoC 방식으로 바꿨다. boot ROM은 flash0, 나머지 이미지는 boot storage(flash1)의 고정 offset에 있다. 각 단계는 다음 단계 이미지의 서명을 확인한 뒤에만 실행을 넘긴다.

```
flash0 0x0000_0000  build/msoc/rom.bin    iROM = TF-A BL1 + root 공개키
flash1 0x0100_0000  build/msoc/boot0.img  boot storage (16 MiB)                  ← eMMC boot0

reset (EL3)
  └ iROM (EL3)  : boot storage의 `fwbl1`, `epbl` slot을 secure RAM에 올리고 각각 서명 확인. MMU를 끄고 BL1으로 jump
      └ BL1 (EL3)   : EPBL로 jump
          └ EPBL (EL3)  : `bl2` slot을 DRAM에 올리고 서명 확인. ERET으로 BL2에 진입
              └ BL2 (non-secure EL1) : system 초기화(이 machine에서는 할 일 없음). SMC로 EPBL에 복귀
          └ EPBL (EL3)  : `el3_mon`, secure world slot(`tzsw` 등, S4/S5), `bootloader`(LK)를 올리고 각각 서명 확인. EL3_Monitor로 jump
              └ EL3_Monitor (EL3) : 초기화 → LK → (AVB로 boot/init_boot/vendor_boot 확인) → kernel
```

**boot storage 배치.** 512바이트 block 단위. offset은 공개 Exynos850 partition 표의 값이다. 정의는 `tfa/plat/msoc/include/msoc_boot0.h` 한 곳에 있고 TF-A와 `scripts/msoc_image.py`가 같이 읽는다.

| slot | block | offset | 크기 | 내용 |
|---|---|---|---|---|
| `fwbl1` | `0x0000` | `0x000000` | 4 KiB | BL1. Exynos850의 이 자리는 12 KiB이고 앞의 4 KiB만 쓴다 |
| `epbl` | `0x0018` | `0x003000` | 76 KiB | EPBL (TF-A BL2, EL3용 빌드). 이미지는 52 KiB쯤이다 |
| `bl2` | `0x00b0` | `0x016000` | 4 KiB | BL2 (non-secure EL1의 block). Exynos850의 이 자리는 192 KiB이고 앞의 4 KiB만 쓴다. 이미지는 172바이트다 |
| `esca_phy0` | `0x02d0` | `0x05a000` | 128 KiB | APM0의 ESCA firmware (2026-12-20. Exynos850에서는 `dram_train` 자리) |
| `esca_app` | `0x03d0` | `0x07a000` | 36 KiB | ASM의 ESCA firmware |
| `bootloader` | `0x0438` | `0x087000` | 2 MiB | LK |
| `el3_mon` | `0x1438` | `0x287000` | 352 KiB | EL3_Monitor (TF-A BL31) |
| `tzsw` | `0x1838` | `0x307000` | 12.5 MiB | secure OS: Trusty(S4), 또는 Hafnium 아래의 secure partition package(S5). Exynos는 GPT partition에 둔다. 이 slot부터는 프로젝트가 추가했다 |
| `spmc` | `0x7c38` | `0xf87000` | 448 KiB | Hafnium (S5 구성에서만 사용) |
| `tos_fw_config` | `0x7fb8` | `0xff7000` | 4 KiB | SPMC manifest (S5) |
| `tb_fw_config` | `0x7fc0` | `0xff8000` | 4 KiB | EPBL이 읽는 secure partition 목록 (S5) |

slot 크기는 올라갈 메모리 영역보다 작게 잡았다(`epbl` ≤ EPBL 영역 212 KiB, `el3_mon` ≤ EL3_Monitor 영역 중 iROM data와 겹치지 않는 952 KiB). slot 전체를 올리고 전체를 검증한다.

**BL1, EPBL, BL2 (2026-12-12).** iROM과 EL3_Monitor 사이의 세 단계다.

| 항목 | BL1 | EPBL | BL2 |
|---|---|---|---|
| source | `tfa/plat/msoc/stage_stub.S` | TF-A의 BL2(`BL2_RUNS_AT_EL3=1`)와 `tfa/plat/msoc/msoc_epbl.c`, `msoc_epbl_bl2.S` | `tfa/plat/msoc/bl2_dummy.S` |
| 실행 상태 | EL3, MMU off | EL3, MMU on | non-secure EL1, MMU off |
| 하는 일 | EPBL의 진입점으로 jump한다. 그것뿐이다 | (1) `bl2` slot을 DRAM에 올려 검증한다. (2) BL2를 실행하고 SMC를 기다린다. (3) 나머지 이미지를 올려 검증한다. (4) EL3_Monitor로 jump한다 | 자기가 도는 EL을 console에 적고 SMC로 돌아간다 |
| 이미지 크기 | 16바이트 | 52,076바이트 (Hafnium + Trusty 구성) | 172바이트 |
| load 주소 | `0x0202_3000` | `0x020c_b000` (TF-A의 `BL2_BASE`) | `0x8010_0000` (DRAM. device tree 자리 1 MiB의 바로 뒤) |
| console | 출력 없음 | `EPBL: v2.14…`, `EPBL: Booting BL2`, `EPBL: BL2 returned by SMC from non-secure EL1`, `EPBL: Booting EL3_Monitor` | `BL2: system initialisation at EL1: nothing to do on this machine` |

- **EPBL은 EL3에서 도는 TF-A BL2다.** TF-A에는 BL2를 EL3에서 돌리는 구성이 있다(`BL2_RUNS_AT_EL3`. TF-A는 RME나 `RESET_TO_BL2`일 때 쓴다). TF-A의 Makefile이 스스로 정하는 값이라 make 명령줄에서 준다(`scripts/tfa_build.sh`. 빠지면 `platform.mk`가 오류를 낸다).
  - 시작: `bl2_el3_entrypoint.S`. EL3 register를 초기화하고 `VBAR_EL3`에 `bl2_el3_exceptions`를 넣는다.
  - 끝: 이미지를 모두 올린 뒤 `bl2_run_next_image()`가 MMU를 끄고 EL3_Monitor로 ERET한다. iROM을 SMC로 부르지 않는다.
  - QEMU 플랫폼의 BL2 setup이 `enable_mmu_el1()`을 부른다. link에서 `--wrap=enable_mmu_el1`로 `enable_mmu_el3()`에 보낸다(`msoc_epbl.c`, `platform.mk`의 `BL2_LDFLAGS`).
  - `patches/tfa/0003`: BL2가 EL3에서 돌면 `IMAGE_AT_EL3`로 compile되게 한다. translation table이 EL3 regime으로 만들어진다. upstream master의 `make_helpers/cflags.mk`에도 같은 줄이 들어가 있다(2026-12-12 확인. commit은 찾아보지 않았다).
  - `patches/tfa/0002`: console의 `BL2:`가 `EPBL:`로 나오게 하는 `STAGE_NAME_BL2`.
- **BL2를 실행하는 방법** (`msoc_epbl.c`의 `bl2_plat_preload_setup()`. TF-A가 이미지를 올리기 직전에 부르는 hook이다):
  1. `bl2` slot을 DRAM `0x8010_0000`에 올리고 다른 slot과 같은 방식으로 검증한다. internal RAM은 secure 전용이라 non-secure에서 실행할 수 없다.
  2. `SCR_EL3`의 NS와 RW를 세운다. EL2는 쓰지 않으므로 EL1이 AArch64이고 trap이 없게 `HCR_EL2` 등을 둔다(TF-A가 non-secure EL1 payload에 하는 것과 같다). `SCTLR_EL1`은 MMU off로 둔다.
  3. `msoc_enter_bl2()`(`msoc_epbl_bl2.S`)가 callee-saved register와 stack pointer를 저장하고, `VBAR_EL3`를 자기 vector로 바꾸고, `SPSR_EL3`를 EL1h로 해서 ERET한다.
  4. BL2가 x0에 `MSOC_SMC_BL2_DONE`(`0xc2000001`, SiP 범위의 fast call)을 넣고 SMC를 내면 lower EL sync vector로 들어온다. stack을 되찾고 `VBAR_EL3`를 되돌린 뒤 C로 돌아온다. SMC가 아닌 exception이면 `EPBL: exception while BL2 ran: …`을 내고 멈춘다.
  5. function id를 확인하고, 바꾼 register를 모두 되돌린다. SMC가 어디서 왔는지를 `SPSR_EL3`와 `SCR_EL3.NS`에서 읽어 console에 적는다.
- **iROM**: `fwbl1`을 직접 읽어 검증하고(`bl1_plat_handle_pre_image_load()`. TF-A에는 이 단계의 image id가 없다), TF-A의 BL2 image로 `epbl` slot을 올려 검증한다. 나갈 때는 `el3_exit`(S-EL1로 ERET) 대신 `tfa/plat/msoc/msoc_bl1_exit.S`로 나간다: MMU를 끄고 인자를 x0~x3에 넣어 EL3 그대로 BL1으로 jump한다. TF-A가 EL3의 BL2로 나갈 때(`bl1_run_bl2_in_root`)와 같은 방식이다. link에서 BL1 이미지에만 `--wrap=el3_exit`를 건다.
- **빌드**: `scripts/tfa_build.sh msoc`가 TF-A를 빌드한 뒤 BL1과 BL2 block을 만든다. BL1에는 그 빌드의 `bl2_entrypoint`(EPBL의 진입점)를 넣는다. `bl2.bin`을 `epbl` slot에, `stage_bl2.bin`을 `bl2` slot에 서명해 넣는다.
- **확인**: `scripts/msoc_tamper_test.sh`가 세 단계 자리에 서명된 시험 block을 넣어 본다(22건 중 7건. `logs/219_nsbl2_tamper_test.log`).
  - BL1이나 EPBL 자리의 `b .` block: 다음 단계가 시작하지 않는다.
  - BL2 자리의 block 5종: SMC로 돌아오기만 하는 block은 부팅이 계속된다. 돌아오지 않는 block과 다른 function id로 돌아오는 block에서는 EPBL이 다음 이미지를 올리지 않는다. secure RAM(`0x0202_0000`)을 읽고 나서 돌아오게 만든 block은 읽는 명령에서 data abort가 나서 돌아오지 못한다. EL3로 trap되는 register(pointer authentication key)를 읽는 block에서는 EPBL이 `exception while BL2 ran`을 내고 멈춘다.
  - QEMU의 exception 기록(`-d int`)에 EL3 → EL1(`0x80100000`) ERET, EL1 → EL3 SMC, EL3 → EL3 ERET(EL3_Monitor)이 차례로 남는다(`logs/224_nsbl2_el_trace.log`).
  - 이 QEMU는 `SCR_EL3.EA`가 1이어도 lower EL의 synchronous external abort를 EL3로 보내지 않는다(`arm_deliver_fault()`). 그래서 secure RAM을 읽은 block의 abort는 EL1에서 나고 거기서 멈춘다. architecture의 정의대로면 EL3로 와서 EPBL이 오류를 낸다.

BL1과 BL2를 실제 단계로 키울 때(clock·PMIC·DRAM 초기화)는 `stage_stub.S`와 `bl2_dummy.S`에서 시작한다.

**서명 형식.** slot의 끝 528바이트가 sign field다. 배치는 공개 Exynos850 LK의 `SB_V40_SIGN_FIELD`와 같고, 앞의 네 값은 Exynos 서명 도구 cslv의 옵션(rollback count, sign type, key type, key index)에 대응한다.

```
slot:  [ image | 0 padding | rp_count | sign_type | key_type | key_index | signature(512) ]
       '-------------------------- 서명 범위 -----------------------------'
```

| 필드 | 값 | 비고 |
|---|---|---|
| `rp_count` | 이미지의 rollback count | 검증 측의 최소값보다 작으면 거부. 최소값은 지금 빌드 옵션(`MSOC_SB_MIN_RP_COUNT`, 기본 0)이다. OTP/RPMB 모델이 생기면 거기서 읽는다 |
| `sign_type` | 3 = ECDSA P-384, SHA-384 (기본, 2026-12-11 사용자 결정). 1 = RSASSA-PKCS1-v1_5, RSA-4096, SHA-512 (빌드 옵션) | boot chain은 빌드할 때 정한 한 가지만 받는다. 2(ECDSA P-521)는 자리만 정의. 숫자는 프로젝트가 정한 것이다 |
| `key_type` | 0 = ROM의 root key | |
| `key_index` | root key 번호 | 0번(개발용 키)만 있다 |
| `signature` | P-384: `r`, `s` 각 48바이트 big endian, 나머지 416바이트는 0. RSA: 512바이트 전체 | P-384에서 0이 아닌 나머지는 거부한다 |

- 서명: `scripts/msoc_image.py sign --key … --in bl2.bin --out bl2.slot --slot bl2 [--rb-count N]`. `verify`, `boot0`(이미지 조립), `layout`, `keygen`, `pubkey` 명령이 있다. `scripts/tfa_build.sh msoc`가 전부 호출한다.
- 알고리즘: `scripts/tfa_build.sh msoc` 앞에 `MSOC_SIGN_ALG=ecdsa-p384`(기본) 또는 `rsa4096`. ROM이 한 알고리즘만 갖는 것처럼, iROM과 EPBL에는 고른 쪽의 검증 코드와 root key만 들어간다. 다른 `sign_type`의 이미지는 `sign type N, this boot chain takes type M`으로 거부한다.
- 키: `build/msoc/keys/<알고리즘>/root0.pem`. 처음 빌드할 때 생성하는 개발용 키이고 git에는 넣지 않는다. 공개키는 header(`msoc_root_pubkey.h`, sign type 번호 포함)로 만들어 iROM과 EPBL에 넣는다. P-384는 압축하지 않은 점(`0x04 | X | Y`, 97바이트)이다. EPBL은 iROM이 검증하므로 EPBL 안의 키도 신뢰 범위에 든다.
- 검증 코드: `tfa/plat/msoc/msoc_secure_boot.c`. 2026-12-13부터 P-384 검증과 SHA-384는 부팅 단계용으로 쓴 code다(`msoc_p384.c`, `msoc_sha384.c`, 5절). 검증만 하고 공개된 값만 다루므로 constant-time이 아니고 heap을 쓰지 않는다. Mbed TLS 3.6.5(`src/mbedtls`, TF-A v2.14가 지정하는 버전)는 빌드 옵션으로 남겼다(`MSOC_P384_IMPL=mbedtls`: `msoc_mbedtls_crypto.c`, 설정 `include/msoc_mbedtls_config.h`. hash는 이때도 `msoc_sha384.c`). iROM과 EPBL의 `memcpy`는 word 단위로 복사하는 `msoc_memcpy.c`다(TF-A libc의 것은 byte 단위다). RSA 옵션은 libavb(`msoc_avb_crypto.c`)다. hook은 iROM(TF-A BL1)의 `bl1_plat_handle_post_image_load()`와 EPBL(TF-A BL2)의 `bl2_plat_handle_post_image_load()`(link의 `--wrap`으로 QEMU 플랫폼 handler 앞에 끼움)다.
- 실패 시: `ERROR: SB: <slot>: signature verification failed` 후 그 단계에서 멈춘다(TF-A `plat_error_handler`). Exynos처럼 USB download mode로 가는 경로는 없다.

**Exynos와 다른 점.**

- 단계의 순서와 각 단계의 EL, EPBL이 뒤의 이미지를 올리고 검증하는 것, BL2가 non-secure EL1에서 돌고 SMC로 EPBL에 돌아오는 것은 같다. 다른 점: BL1은 jump만 하고, EPBL을 올려 검증하는 일은 BL1 대신 iROM이 한다. BL2는 초기화할 hardware가 없어 dummy다. 실제 Exynos의 각 단계가 하는 나머지 일과 단계 사이의 인자는 대조하지 않았다.
- iROM은 eMMC controller로 `boot0`를 읽는다. 여기서는 memory-mapped flash다. 스토리지 controller 모델이 생기면 I/O driver만 바꾸면 된다(`msoc_io_storage.c`).
- Exynos는 이미지에 공개키(SB context)를 싣고 OTP의 hash와 대조한다. 여기서는 공개키 자체가 ROM에 있고 `key_index`로 고른다.
- cslv의 P-384 옵션을 쓰기로 했다(2026-12-11 사용자 결정). 다만 cslv의 실제 `sign_type`/`key_type` 값, 서명 범위, hash, `r`/`s`의 배치, padding 방식은 공개 자료에 없어 프로젝트가 정했다(SHA-384, 서명 앞 전체가 범위). 실제 값이 확인되면 `msoc_secure_boot.h`와 `msoc_image.py`를 맞춘다.
- 부트로더가 EL3에 검증을 맡기는 SMC(`SMC_CMD_CHECK_SIGNATURE`)는 만들지 않았다. LK 이후는 AVB가 담당한다.
- 이미지 암호화, anti-rollback counter 저장, secure boot 비활성 상태(개발 칩) 구분은 없다.

### S4: Trusty (secure OS) — 2026-12-11

**구성.** boot storage의 `tzsw` slot에 Trusty를 넣고, EL3_Monitor에 Trusty dispatcher(TF-A `SPD=trusty`)를 넣는다. EPBL이 `tzsw`를 secure RAM에 올려 서명을 확인하고, EL3_Monitor가 LK로 넘어가기 전에 Trusty를 S-EL1에서 먼저 초기화한다. Exynos의 TZSW/LDFW 자리다.

```
EPBL: el3_mon, tzsw, bootloader 로드 + 서명 확인
EL3_Monitor (EL3)
  ├─ Trusty 초기화 (S-EL1, 0x0220_0000~, secure RAM 222 MiB)   "secure os: initializing trusty …"
  └─ LK (EL2 → EL1)   SMC_FC_GET_VERSION_STR로 Trusty 확인:    "secure OS: Trusty (Project: generic-arm64, …)"
```

| 항목 | 내용 |
|---|---|
| 소스 | `scripts/trusty_fetch.sh`: Trusty manifest(`trusty/manifest`, `main`)의 project를 git으로 shallow clone해 `src/trusty`에 둔다. 2026-12-15부터는 project마다 Android 17 release(tag `android-17.0.0_r2`)의 commit이고 배치도 AOSP 것(`external/trusty/lk` 등)이다(30 GB, "Trusty를 Android 17 release로"). clang/Rust prebuilt는 필요한 버전만 sparse checkout. 받은 commit은 `scripts/trusty.lock`에 기록되고, 다음부터는 그 commit을 받는다 |
| 빌드 | `scripts/trusty_build.sh`: project `generic-arm64`, `GIC_VERSION=3`. Trusty tree의 prebuilt clang/Rust/make를 쓴다. 산출물 `build/trusty/build-generic-arm64/lk.bin`(11.8 MiB, debug 빌드, keymint·gatekeeper·storage 등 TA 포함) |
| firmware | `MSOC_SECURE_OS=trusty scripts/tfa_build.sh msoc`. EL3_Monitor에 `SPD=trusty TRUSTY_SPD_WITH_GENERIC_SERVICES=1`. Trusty의 console과 GIC 주소 조회는 SMC로 EL3_Monitor가 처리한다(콘솔 출력은 `secure os:` 접두로 같은 UART에 나온다) |
| 메모리 | secure RAM을 `0x0202_0000`~`0x0fff_ffff`(224 MiB)로 키웠다. 앞 2 MiB는 firmware(iROM data, EPBL, EL3_Monitor), `0x0220_0000`부터 Trusty. 실제 SoC는 DRAM 일부를 TZASC로 보호해 쓰지만 여기서는 별도 secure RAM이다 |
| CPU | Trusty dispatcher는 world 전환 때 FP 레지스터를 저장한다. 이 경우 TF-A가 normal world에 SME를 줄 수 없어 CPU 모델에서 SME를 뺀다(`-cpu max,sme=off`). SVE는 context 저장을 켜서 유지한다(`CTX_INCLUDE_SVE_REGS=1`). firmware 빌드가 `build/msoc/machine.conf`에 이 옵션을 적고 wrapper와 standalone 스크립트가 읽는다 |

**맞춰야 했던 것.**

- **TF-A의 runtime service 순서.** Trusty의 console/GIC 조회 SMC(entity 61)를 처리하는 generic service와 dispatcher 본체가 같은 entity 범위를 등록한다. 링크 순서상 dispatcher가 나중에 등록돼 이 SMC가 unknown으로 처리되고, Trusty는 GIC 주소를 얻지 못해 출력 없이 멈췄다. dispatcher가 이 entity를 generic service로 넘기도록 했다(`patches/tfa/0001`).
- **dispatcher의 dynamic mapping.** `PLAT_XLAT_TABLES_DYNAMIC`이 필요하다(`tfa/plat/msoc/platform.mk`).
- **slot 크기.** debug 빌드가 11.8 MiB라 `tzsw` slot을 12.5 MiB로 늘렸다(그 뒤는 S5의 slot).
- **LK의 확인 메시지.** LK는 Trusty의 version 문자열만 SMC로 읽어 출력한다. API version 협상(`SMC_FC_API_VERSION`)은 kernel의 Trusty driver 몫이라 건드리지 않는다.

**범위와 한계.**

- 확인한 것은 "Trusty가 S-EL1에서 부팅하고 non-secure에서 SMC로 닿는다"까지다. 이 상태로 Cuttlefish 기기 smoke test(부팅, fastbootd, LK fastboot, 재부팅)를 통과한다(`logs/67_s4_smoke.log`).
- Trusty(main)는 shared memory에 FF-A를 쓴다. upstream TF-A의 Trusty dispatcher에는 FF-A가 없어 Trusty가 `No compatible FF-A version found`를 내고 shared memory 없이 뜬다. 이 상태에서는 Linux Trusty driver와의 IPC(tipc)가 동작하지 않는다. Trusty tree의 TF-A fork(FF-A shared memory 포함)를 쓰거나, S-EL2에 Hafnium을 두는 구성(S5)으로 가야 풀린다.
- 이 구성에서 Android의 KeyMint/Gatekeeper는 Cuttlefish의 것 그대로다. Trusty의 app을 쓰는 것은 Hafnium 구성에서 한다("KeyMint, Gatekeeper, secure storage를 Trusty로").
- key, RNG는 Trusty의 fake 구현이다(`FAKE HWKEY`, `FAKE HWRNG` 로그). SoC의 RoT 블록 모델이 들어갈 자리다.

### S5: EL2 — non-secure는 pKVM, secure는 Hafnium 준비 — 2026-12-11

**non-secure 쪽 구성.** `msoc`는 EL2를 기본으로 켠다(`virtualization=on`이 기본값). EL3_Monitor가 LK를 EL2로 넘기고, LK는 EL1에서 동작하다가 커널을 다시 EL2에서 시작시킨다. 커널 command line의 `kvm-arm.mode=protected`(boot image에 들어 있다)로 pKVM이 EL2를 가져간다.

```
EL3_Monitor (EL3) ──eret──▶ LK 진입 (EL2)
                             │ arm64_elX_to_el1: VBAR_EL2 = stub vector, CNTHCTL/CNTVOFF, ICC_SRE_EL2 설정 후 EL1로
                             ▼
                           LK (EL1): AVB, boot image 로드, DT/bootconfig 구성
                             │ linux_handoff_stub: EL1 MMU/cache off 후  hvc #0 (x0 = magic, x1 = kernel, x2 = dtb)
                             ▼
                           stub (EL2) ──br──▶ kernel (EL2, MMU off, x0 = dtb)
                                                └ pKVM 초기화: "Protected hVHE mode initialized successfully"
```

| 항목 | 내용 |
|---|---|
| LK의 EL2 stub | `patches/lk/0006`. upstream LK는 EL2에서 EL1로 내려오면서 EL2에 아무것도 남기지 않는다. stub vector 하나(HVC로 받은 주소로 EL2에서 분기)와 timer, GICv3 system register 접근 허용을 추가했다 |
| handoff | `bootloader/target/qemu-virt-android/kernel_jump*.S/c`. LK가 EL2로 진입했을 때만 HVC 경로를 쓴다(`board_kernel_at_el2()`). EL2가 없는 구성(`virt` 기본)은 이전처럼 EL1에서 넘긴다 |
| GIC | pKVM은 GICv2 host를 지원하지 않는다(`kvm: GICv2 not supported in protected mode`). `msoc`의 기본을 GICv3로 바꿨다. 주소는 공개 gs101 DT 기준: distributor `0x1040_0000`, redistributor `0x1044_0000`(8 CPU분). gs101에 없는 것은 PCIe MSI용으로 붙인 GICv2m frame `0x1060_0000`과 ITS `0x1062_0000`(`msi=its`일 때만 생성)이다. `-machine msoc,gic-version=2`를 주면 Exynos850의 GIC-400 배치(S3e)다. 2026-12-20부터 주소는 Exynos 2600 기준이고 GICv2 구성은 없다 |
| firmware의 GIC 버전 | TF-A는 빌드 시점에 정한다(`MSOC_GIC_VERSION`, 기본 3). 머신의 `gic-version`과 맞아야 하므로 firmware 빌드가 `build/msoc/machine.conf`에 적고, wrapper와 standalone 스크립트가 읽는다. Cuttlefish가 넘기는 `gic-version=2`는 wrapper가 이 값으로 바꾼다 |
| MSI와 LPI | GICv3 redistributor의 LPI는 한 번 켜면 끌 수 없다. 부트로더가 ITS로 MSI를 받으려고 켜 두면 커널이 `Booted with LPIs enabled, memory probably corrupted`를 낸다. `msoc`는 MSI controller를 GICv2m frame으로 둔다(`msoc_instance_init`, DT에 ITS 없음). MSI가 SPI로 들어오므로 LPI가 쓰이지 않는다. LK는 MSI로 할당한 SPI를 edge로 설정해야 받는다(`patches/lk/0007`). legacy INTx는 대안이 못 된다: Cuttlefish 구성은 PCI 장치가 30개 안팎이라 INTx 4개를 공유하는데 LK는 vector당 handler가 하나다 |
| pKVM module | vendor ramdisk의 `pkvm_iommu_temp.ko`는 pKVM이 host 권한을 내리기 전에 올라가야 한다. 그러지 않으면 init이 나중에 로드할 때 hypervisor memory 접근으로 panic한다. LK가 EL2 handoff일 때 `kvm-arm.protected_modules=pkvm_iommu_temp`를 command line에 넣는다(`board_extra_cmdline`). 커널이 ramdisk의 `/system/bin/modprobe`로 먼저 올린다 |
| AVF | LK가 EL2 handoff일 때 bootconfig에 `androidboot.hypervisor.version=pkvm`, `vm.supported=1`, `protected_vm.supported=1`을 넣는다(`board_add_hypervisor`, 2026-12-15). 없으면 Android의 Virtualization service가 VM을 만들지 않는다. pvmfw는 LK가 넘긴다(2026-12-17, P1b, `bootloader/app/exynos_main/boot/pvmfw.c`): slot의 `pvmfw` 파티션을 다른 boot 이미지와 함께 AVB로 검증해 `0x9a000000`(2 MiB)에 두고 설정 데이터 v1.2(DICE handover, VM reference DT)를 붙여 `reserved-memory`(`linux,pkvm-guest-firmware-memory`)로 pKVM에 넘긴다. DICE는 TEE의 hwbcc가 준 CDI에서 LK가 pvmfw 인증서를 만든다(`lib/dice`: open-dice, Ed25519). reference DT에는 Secretkeeper TA의 key와 LK가 Android에 준 RoT 값(`/firmware/android`)이 들어간다. 개발 경로(`hypervisor.pvmfw.path`, `scripts/pvmfw_build.sh`)는 쓰지 않는다. protected VM의 FF-A: pKVM이 guest의 FF-A(direct message, memory share, VM 생성 통지)를 SPMC로 중계하고, Hafnium이 VM ID별로 받아 Trusty SP(0x8001)의 virtio-msg device로 넘긴다. Trusty test VM으로 AuthMgr, secure storage, hwcrypto, TIPC까지 확인했다(`scripts/trusty_vm_test.sh`, `logs/341_trusty_test_vm.log`). VM 쪽에는 FF-A notification이 없어 virtio-msg가 poll로 동작한다 |

**secure 쪽: Hafnium (S-EL2).** firmware를 `MSOC_SECURE_OS=hafnium`으로 빌드하면 EL3_Monitor에 SPMD가 들어가고 secure OS 자리(TF-A의 BL32)에 Hafnium이 올라간다. Trusty dispatcher 구성(S4)과는 빌드할 때 둘 중 하나를 고른다. partition은 test partition(기본) 또는 Trusty(`MSOC_SP=trusty`)다.

```
EPBL: el3_mon, spmc(Hafnium), tos_fw_config, tb_fw_config, tzsw(partition package), bootloader 로드 + 서명 확인
EL3_Monitor (EL3, SPMD)
  ├─ Hafnium (S-EL2, 0x0220_0000~)                  "Initializing Hafnium (SPMC)"
  │    └─ secure partition (S-EL1, 0x0400_0000~)    "[8001 0] msoc test partition: waiting for messages"
  └─ LK (EL2 → EL1) → kernel (EL2, pKVM)
```

| 항목 | 내용 |
|---|---|
| Hafnium | Trusty tree의 `external/hafnium`(2026-12-15부터 Android 17 release의 것, commit은 `scripts/trusty.lock`)을 Trusty build로 빌드한다(`TRUSTY_OUT=build/trusty-hafnium scripts/trusty_build.sh msoc-trusty-hafnium`, project 파일 `trusty/project/msoc-trusty-hafnium.mk`). platform은 `secure_qemu_aarch64`이고, 주소를 project에서 줄 수 있게 했다(`patches/trusty-external-hafnium/0001`): GICD `0x1040_0000`, GICR `0x1044_0000`, PL011 `0x1382_0000`, load address `0x0220_0000` |
| boot storage | slot 3개 추가: `spmc`, `tos_fw_config`, `tb_fw_config`. partition package는 `tzsw` slot에 둔다. 다른 slot과 같은 형식으로 서명하고 EPBL이 검증한다(`tfa/plat/msoc/msoc_io_storage.c`) |
| TF-A | `SPD=spmd SPMD_SPM_AT_SEL2=1 CTX_INCLUDE_EL2_REGS=1 ENABLE_FEAT_SEL2=2 ENABLE_SVE_FOR_SWD=1`. partition package(`[header][manifest][image]`)는 TF-A의 `sp` target이 만든다. TF-A의 규칙 생성기(`sp_mk_generator.py`)는 Poetry와 Python `fdt` package가 필요해서, partition 하나짜리 규칙 파일(`sp_gen.mk`)은 `scripts/tfa_build.sh`가 직접 쓴다 |
| manifest | SPMC manifest(secure RAM `0x0202_0000`~`0x0fff_ffff`, non-secure memory `0x8000_0000`~, partition 위치), partition 목록, partition manifest. test partition용은 `secure/testsp/`, Trusty용은 `trusty/project/msoc-hafnium/` |
| test partition | `secure/testsp`(`entry.S`, `testsp.c`). S-EL1, execution context 1개, 1 MiB. 부팅하면 stage 1 MMU를 켜고 RX/TX buffer를 등록한 뒤 `FFA_CONSOLE_LOG`로 한 줄 출력하고 `FFA_MSG_WAIT`로 대기한다. direct request의 명령(`testsp_proto.h`)에 따라 echo, memory retrieve/접근/relinquish, notification bind/조회/set을 한다("FF-A" 절). 자체 secure service를 올릴 때 출발점으로 쓸 수 있다 |
| CPU | SME는 뺀다(`sme=off`). SVE는 Hafnium이 normal world의 FP/SVE 상태를 직접 저장하므로 secure world에서도 쓸 수 있어야 한다(`ENABLE_SVE_FOR_SWD=1`). 빠지면 Hafnium의 첫 world 전환에서 EL3로 trap이 나고 부팅이 멈춘다 |

**pKVM과 같이 쓸 때 주의.** pKVM은 kernel과 SPMC 사이에서 FF-A를 중계하고, 초기화 때 `FFA_VERSION` 1.2를 부른다. Hafnium은 normal world가 정한 FF-A version을 다른 값으로 바꾸는 요청을 거부한다. 부트로더가 다른 version을 먼저 정하면 pKVM 초기화가 실패한다(`kvm: Failed to init hyp memory protection`, `error initializing Hyp mode: -95`). 그래서 LK는 FF-A를 한 세션에서만 1.2로 쓴다(2026-12-17, `boot/tee_session.c`): AOSP의 bootloader용 Trusty client `ql-tipc`(FF-A 1.2로 고친 것, `patches/trusty-external-trusty-bootloader`)로 hwbcc의 DICE와 Secretkeeper key를 받고, TEE KeyMint에 RoT(`SetBootParams`, `ConfigureBootPatchlevel`, P5a)를 넘기고, hwbcc의 normal world 권한을 거둔 뒤, 공유 page를 회수하고 RX/TX buffer를 해제한다. Trusty는 이 세션을 hypervisor가 알리기 전의 client 0(호환 VM)으로 다루고, pKVM이 host(ID 0)를 알릴 때 그것을 진짜 VM으로 바꾼다(`patches/trusty-trusty-kernel/0001`). LK의 secure OS 확인(`board_secure_os_probe`)은 여전히 Trusty의 SMC만 묻는다(`no Trusty dispatcher (monitor answered -1)`).

**Trusty를 partition으로 올리는 구성 (`MSOC_SP=trusty`) — 2026-12-11 동작.** Hafnium이 Trusty를 S-EL1 partition(`0x8001`)으로 올린다. kernel이 CPU를 켤 때마다 그 CPU의 Trusty execution context가 시작되고, normal world는 FF-A direct request와 `FFA_RUN`으로 Trusty에 닿는다.

```
EL3_Monitor (EL3, SPMD)
  ├─ Hafnium (S-EL2)                              "Loading VM id 0x8001: trusty."
  │    └─ Trusty (S-EL1, 0x0400_0000~, 128 MiB)   "[8001 0] initializing trusty (Project: msoc-trusty-hafnium, ...)"
  │         execution context: 켜진 CPU마다 하나   "Finished bootstrapping all SPs on CPU<n>"
  └─ LK (EL2 → EL1) → kernel (EL2, pKVM)
        └ direct request, FFA_RUN ─▶ pKVM ─▶ SPMD ─▶ Hafnium ─▶ Trusty
```

| 항목 | 내용 |
|---|---|
| Trusty의 interrupt driver | 공개 tree `main`의 `external/lk/dev/interrupt/hafnium/interrupts.c`는 전 함수가 미구현이다. release branch(`trusty/lk/common`의 `android17-qpr2-release`)에 구현이 있어 commit 2건을 고정 revision(`3a18735a`) 위로 옮겼다: `f4e60f71`(IPI 함수를 interrupt driver로 이동, `patches/trusty-external-lk/0001`), `46e89e0b`(Hafnium driver, `0002`). driver는 Hafnium의 para-virtual interrupt hypercall(`HF_INTERRUPT_ENABLE`, `HF_INTERRUPT_GET`, `HF_INTERRUPT_SEND_IPI`)을 쓴다. 2026-12-15의 Android 17 release에는 두 commit이 다 들어 있어 patch를 뺐다 |
| Hafnium revision | v2.13 기반(`fd7ddc01`). v2.12 기반이던 이전 revision은 S-EL2 timer가 빌드에서 빠져 있고 `sri-interrupts-policy`를 모른다. 새 revision에는 Trusty partition으로 시험했다고 적힌 수정 2건(IPI handler deadlock, `FFA_MSG_WAIT`의 managed exit flag)이 들어 있다. FF-A는 1.2 그대로다. 2026-12-15부터 Android 17 release(`c92fe3f`, 2026-06-05)이고 FF-A 1.3이다. 그 revision에 고친 것 하나가 `patches/trusty-external-hafnium/0002`다("Trusty를 Android 17 release로") |
| partition manifest | `trusty/project/msoc-hafnium/trusty.dts`. `sri-interrupts-policy = <3>`: Trusty가 대기 중일 때 온 interrupt는 pending으로 두고 Hafnium이 normal world에 schedule receiver interrupt를 올린다. `vm-availability-messages = <3>`: pKVM이 host에 대한 "VM created" message를 Trusty에 보낸다. `managed-exit-virq`, `ns-interrupts-action = <1>`: normal world interrupt가 오면 Trusty가 스스로 CPU를 내놓는다 |
| timer | Trusty는 EL1 physical timer(CNTP)를 쓴다. Hafnium이 이 register 접근을 trap해 S-EL2 physical timer로 돌리고, 만료를 virtual interrupt로 전달한다. QEMU의 S-EL2 timer(PPI 20) 연결은 `virt`에서 물려받았다 |
| CPU | manifest의 execution context는 32개(firmware의 CPU 번호 체계와 같음)이고, 실제로 시작되는 것은 켜진 CPU 수만큼이다. context는 CPU에 고정이다: CPU n에서 보낸 호출은 context n이 받는다. Hafnium이 쓰는 CPU 목록(`tos_fw_config.dts`의 `cpus`)에는 node가 8개 있다(2026-12-13에 4 → 8) |
| 실행 모델 | Trusty는 normal world가 CPU를 줄 때만 thread를 돌린다. direct request는 interrupt를 막은 채 바로 처리하고 응답한다. thread를 돌릴 일이 생기면(timer 만료, 다른 CPU로의 IPI, standard call 접수) Hafnium이 schedule receiver interrupt(SGI 8)를 올리고, kernel의 `arm_ffa` driver가 `FFA_NOTIFICATION_INFO_GET`으로 (partition, CPU)를 알아내 client의 callback을 부른다. client가 그 CPU에서 `FFA_RUN`을 한다. `FFA_RUN`은 Trusty가 다시 대기할 때 돌아오고, normal world interrupt로 CPU를 내놓을 때도 돌아온다. 어느 쪽인지는 idle 조회 message로 구분한다 |
| pKVM | host의 첫 FF-A 호출(`FFA_VERSION` 다음 호출) 때 pKVM이 Trusty를 한 번 실행하고 "VM created" framework message를 보낸다. 그동안 host의 호출은 되돌아왔다가 다시 시도된다. 이 호출은 interrupt가 열린 상태에서 해야 한다. 막은 채로 하면 끝나지 않는 것을 standalone에서 관찰했고 원인은 확인하지 못했다. `arm_ffa` module의 초기화는 이 조건을 만족한다 |
| 부팅 자가 시험 | `trusty/project/msoc-selftest`. Trusty image에 들어가는 kernel module이다. 부팅 중 20 ms sleep이 timer interrupt로 깨어나는지 console에 찍는다(`msoc selftest: woke up after … us, the timer interrupt works`). 1000 ms짜리 thread 하나는 Trusty가 CPU를 내놓은 뒤 만료되고, normal world가 처음 `FFA_RUN`을 할 때 깨어나 한 줄을 더 찍는다 |

Trusty가 받는 direct request(`lib/sm/sm.c`의 `sm_ffa_handle_direct_req`). 32-bit와 64-bit 요청을 모두 받고, kernel의 `ffa_send_direct_data`에서는 `data0`이 message, `data1`~`data4`가 인자다. 응답의 `data0`이 결과다.

| `data0` | message | 인자 | 결과 |
|---|---|---|---|
| 0 | `TRUSTY_FFA_MSG_RUN_FASTCALL` | fastcall 번호(SMC32), 인자 3개 | fastcall의 결과. 예: `SMC_FC_GET_VERSION_STR`(`0xbc00000a`), `SMC_FC_API_VERSION`(`0xbc00000b`), `SMC_FC_GET_SMP_MAX_CPUS`(`0xbc00000d`) |
| 1 | `TRUSTY_FFA_MSG_QUEUE_STDCALL` | stdcall 번호, 인자 3개 | 0(접수) 또는 -5(다른 call 처리 중). 처리는 Trusty thread가 CPU를 받았을 때 한다 |
| 2 | `TRUSTY_FFA_MSG_GET_STDCALL_RET` | — | stdcall의 결과. 끝나지 않았으면 -13 |
| 3 | `TRUSTY_FFA_MSG_RUN_NOPCALL` | 인자 3개 | 0. 처리 뒤 Trusty가 CPU를 요청한다(schedule receiver interrupt) |
| 4 | `TRUSTY_FFA_MSG_IS_IDLE` | — | 1: 이 CPU에서 돌릴 thread가 없다 |
| 그 외 | — | — | -8 |

- UUID는 둘이다. `40ee25f0-a2bc-304c-8c4c-a173c57d8af1`이 Trusty이고 client가 bind할 대상이다. `c5b82091-d4fe-48bb-b7e7-4d246ebb28be`는 `FFA_MSG_SEND_DIRECT_REQ2`용으로 manifest에 선언돼 있다(써 보지 않았다).
- `SMC_FC_API_VERSION`은 normal world 전체에 대해 한 번 정해지는 값이다. 시험에서는 현재 version(5)만 요청한다.

Trusty 쪽에 맞춰 둔 것(`trusty/project/msoc-trusty-hafnium.mk`):

- early identity mapping을 4K page로 한다(`MMU_IDENT_SIZE_SHIFT=29`, Trusty의 QEMU project와 같은 값). 기본값은 64K page라 table이 64K 정렬이어야 하는데, package 안에서 image가 `0x4000` 밀려 있어 정렬이 깨지고 MMU를 켠 직후 translation fault가 난다.
- CPU 번호 체계를 firmware와 맞춘다(execution context 32개, cluster당 16).

**확인한 범위.** test partition 구성으로 Cuttlefish 기기 smoke test를 통과했다(`logs/62_s5_hafnium_smoke.log`): 부팅마다 Hafnium 초기화와 partition 출력, kernel 부팅마다 pKVM 초기화, CPU 4개 online. slot 변조 시험 12건 통과(`logs/59_s5_hafnium_tamper_test.log`). 이 시험은 Hafnium v2.12 기반 revision과 RSA 서명 때의 것이다. v2.13 기반으로 바꾼 뒤에는 test partition 구성의 module 시험("FF-A" 절)과, Trusty partition 구성의 smoke test·변조 시험·module 시험을 했다(`plan.md` 4절 "Trusty를 Hafnium의 partition으로"). Hafnium v2.13은 `Finished initializing all VMs` 대신 CPU마다 `Finished bootstrapping all SPs on CPU<n>`을 찍는다. GKI에는 FF-A driver가 없어서, vendor module을 올리기 전에는 Android에 `/sys/bus/arm_ffa`가 없다.

**남은 것.** kernel의 Trusty driver와 TIPC, Trusty와의 memory sharing은 2026-12-11에 동작을 확인했다("FF-A" 절의 "Trusty driver와 TIPC"). Android HAL이 Trusty의 service를 쓰는 구성(KeyMint, Gatekeeper)과 secure storage(storage proxy, host의 RPMB mock)는 2026-12-13에 넣었다("KeyMint, Gatekeeper, secure storage를 Trusty로"). RPMB는 2026-12-22에 UFS 장치 모델 안으로 옮겼다("UFS: 부팅, RPMB, FMP" 절). 남은 것은 test partition과 Trusty를 함께 올리는 구성이다.



### 후속 (POC 범위 밖)

- 실제 SoC 부팅 블록: CMU/PMU/PMIC/DMC는 상태만 돌려주는 stub, UART·스토리지는 실제 IP 모델.
- RoT: OTP, lifecycle controller, key manager, crypto 가속기, TRNG, RPMB. 설계 참고는 조사 보고서 3절.
- AOSP 빌드(별도 빌드 머신)로 vendor 이미지를 자체 HW에 맞춘다.

### S2: kernel module과 test program — 2026-12-11

**구성.** kernel은 prebuilt GKI를 그대로 쓰고, 자체 driver는 vendor module(`.ko`)로 만든다. module과 그 test program을 넣는 자리와 빌드·시험 경로를 만들었다.

```
modules/<name>/   Kbuild + 소스         ── scripts/ko_build.sh  ──▶ build/modules/<name>/<name>.ko
apps/<name>/      소스 (C)              ── scripts/app_build.sh ──▶ build/apps/<name>          (static arm64)
                                           scripts/ko_test.sh  : adb push → insmod → program → rmmod
```

| 항목 | 내용 |
|---|---|
| module 빌드 방식 | kernel의 Kbuild로 out-of-tree 빌드(`make M=… MO=…`). kernel 자체는 빌드하지 않는다. 입력은 `scripts/kernel_fetch.sh`가 `src/kernel`에 받는다 |
| kernel과 맞추는 것 | source: 실행 중인 kernel의 commit(`7db742ad9d16`). compiler: 같은 clang(`r584948c`). 설정: 그 kernel build의 `.config`. symbol version(CRC): 그 build의 `vmlinux.symvers`. release 문자열: `uname -r`과 동일(vermagic) |
| 맞추지 못한 것 | `CONFIG_RUST`와 그에 딸린 설정(Rust toolchain 없음). C module에는 영향이 없음을 확인했다(`build/kernel/config.diff`, header 의존 없음). Rust module은 이 경로로 만들 수 없다 |
| module이 쓸 수 있는 symbol | GKI의 KMI symbol list 안의 것만(`CONFIG_TRIM_UNUSED_KSYMS`). 서명 없는 module이라 GKI 전용(protected) symbol은 쓸 수 없다. 없는 symbol을 쓰면 modpost가 빌드에서 알려 준다 |
| test program | 호스트의 cross compiler와 C library로 static link. target의 userspace에 의존하지 않아 Android shell과 일반 arm64 Linux에서 같은 파일이 돈다. bionic이나 Android framework를 쓰는 app(APK)은 범위 밖이다 |
| 기기에서 | `/data/local/tmp/msoc`에 넣고 `su 0 insmod`. userdebug 이미지의 `su`가 필요하다. `/data`는 기기를 다시 만들면 비므로 `ko_test.sh`가 매번 push한다. 부팅 때부터 떠 있어야 하는 module은 아래 "부팅 때 자동 로드"로 넣는다 |

**sample: `msoc_test`.** `msoc` machine의 chip ID(`0x1000_0000`, `PRO_ID`)와 PMU(`0x1486_0404`, `RST_STAT`) register를 `ioremap`으로 읽어 misc device `/dev/msoc_test`의 ioctl로 내준다. program은 `PRO_ID`가 `0xE9965000`인지와 왕복 ioctl(41 → 42)을 확인한다. machine model(`machine/hw/arm/msoc.c`) → kernel driver → userspace까지 한 줄로 이어지는 가장 작은 예다. 새 HW 블록 모델을 추가하면 같은 구조로 driver와 시험을 붙인다. 주소가 `msoc` 전용이라 다른 machine에서는 로드하면 안 된다.

**부팅 때 자동 로드 (vendor ramdisk) — 2026-12-11.** `module.conf`에 `AUTOLOAD=1`을 둔 module은 `scripts/vendor_boot_build.sh`가 `vendor_boot` 이미지에 넣고, first-stage init이 부팅 때 올린다. 지금 대상은 `trusty`와 그것이 의존하는 `arm_ffa`다(`.ko` 6개).

```
cf/arm64/vendor_boot.img (stock) ─┐
build/modules/*/*.ko ─────────────┼─ scripts/vendor_boot_build.sh ─▶ build/android/vendor_boot.img   vendor ramdisk fragment 하나 추가
cf/arm64/vbmeta.img (stock) ──────┘                                  build/android/vbmeta.img        vendor_boot hash 교체, 재서명
                                                                     build/android/product/          cf/arm64의 link + 위 두 이미지
                                                                     build/android/autoload.conf     담긴 module, 필요한 firmware 구성, 두 이미지의 hash
                                                                     build/android/inputs.txt        무엇으로 만들었는지(입력 전체의 hash와 module 구성)
scripts/s1_launch.sh: scripts/vendor_boot_build.sh --check가 통과하면 cvd의 product 디렉터리로 build/android/product를 준다
```

| 항목 | 내용 |
|---|---|
| 넣는 자리 | boot image v4의 vendor ramdisk fragment(type `dlkm`, 이름 `msoc_dlkm`). stock fragment는 그대로 두고 뒤에 하나를 붙인다. LK는 table의 fragment를 순서대로 모두 kernel에 넘기고(`cmd_scatter_load_boot.c`), kernel은 순서대로 풀어 뒤의 파일이 앞의 것을 덮는다 |
| fragment 내용 | `lib/modules/<.ko>`와 `lib/modules/modules.load`, `modules.dep`. 두 목록은 stock 내용에 추가분을 덧붙인 전체본이다. Trusty driver 구성에서 1.4 MB(압축 전 2.6 MB, `.ko`는 strip하지 않고 빌드 결과 그대로) |
| 로드 순서 | `modules.load`에 `module.conf`의 `DEPENDS` 다음 `KO` 순서로 적는다(`ko_test.sh`와 같은 순서). `modules.dep`에는 각 module이 자기 chain의 앞 module(`DEPENDS`의 module들, 그리고 같은 `KO` 목록에서 자기 앞의 것)에 의존한다고 적는다. driver 하나를 이루는 module 사이의 순서는 init이 목록을 어떤 방식으로 돌든 유지되고, 서로 무관한 driver는 엮이지 않는다(2026-12-12 변경. 그 전에는 목록의 앞 module 전부에 의존한다고 적었다. Trusty 구성에서는 결과가 같다). `.ko`가 스스로 선언한 의존은 이보다 좁다(`trusty-core.ko`는 의존 없음, `trusty-virtio.ko`는 `trusty-ipc`를 softdep으로만 둔다). 이름이 같은 module이 두 곳에서 나오거나 stock 목록에 이미 있으면 빌드를 거부한다(`-`와 `_`는 같은 이름으로 본다). 이 기기의 init은 목록을 차례로 올린다(`androidboot.load_modules_parallel` 없음) |
| AVB | `vendor_boot`는 `vbmeta`의 hash descriptor로 검증된다. 새 이미지에 hash footer를 붙이고, stock `vbmeta`의 descriptor를 그대로 가져와 `vendor_boot` hash만 바꾼 `vbmeta`를 AVB test key(`src/avb/test/data/testkey_rsa4096.pem`)로 다시 서명한다. stock `vbmeta`의 서명 key이자 LK에 넣어 둔 key다. 새 `vendor_boot`의 footer는 stock footer의 partition 크기, salt, hash algorithm, property(`com.android.build.vendor_boot.fingerprint`)를 그대로 쓴다. script는 결과를 놓기 전에 세 가지를 확인한다: stock과 새 `vbmeta`의 차이가 `vendor_boot` hash descriptor의 크기와 digest뿐인지(header, key, 나머지 descriptor와 property는 같아야 한다), 그 digest가 새 `vendor_boot`의 것인지, `avbtool verify_image`가 새 `vendor_boot`를 통과시키는지. 이 이미지로 부팅하면 LK의 AVB 결과는 `OK`다. (2026-12-11의 첫 구현은 `vbmeta` 비교가 `pipefail` 때문에 어떤 차이도 걸러내지 못했다. Codex 리뷰에서 나왔고 2026-12-12에 고쳤다. 다른 rollback index, 추가 property, 다른 key, 다른 flags, 다른 salt의 `vbmeta`를 만들어 거부되는 것을 `scripts/vendor_boot_test.sh`로 확인한다) |
| cvd에 넘기는 방식 | cvd 1.57.15는 `--vendor_boot_image`만 주면 `Cannot pass both kernel_path/initramfs_path and image file paths`로 기기 생성을 거부한다. 그래서 `cf/arm64`의 항목에 link를 걸고 두 이미지만 바꾼 디렉터리를 `--product_path`로 준다. stock 이미지는 건드리지 않는다. cvd는 기기를 만들 때 partition을 기기의 디스크(`os_composite.img`)로 복사하므로, 실행 중인 기기는 `build/android`를 다시 읽지 않는다 |
| firmware 구성과의 결합 | `module.conf`의 `AUTOLOAD_NEEDS`에 그 module이 필요한 구성을 적는다(`arm_ffa`: `MSOC_SECURE_OS=hafnium`, `trusty`: `MSOC_SECURE_OS=hafnium MSOC_SP=trusty`). 목록에 든 module과 그 `DEPENDS`의 조건을 모두 합친다. `s1_launch.sh`는 `build/msoc/machine.conf`가 이와 맞을 때만 이 이미지를 쓰고, 아니면 stock으로 띄운다. FF-A가 없는 firmware에서는 `ffa-module.ko`의 초기화가 실패하는데, boot 목록의 module이 로드에 실패하면 first-stage init이 부팅을 멈춘다(init의 `Failed to load kernel modules` 경로. 이 조합을 기기로 띄워 보지는 않았다). `MSOC_AUTOLOAD=0 scripts/s1_launch.sh`는 구성과 무관하게 stock으로 띄운다 |
| 이미지가 낡았거나 불완전할 때 | `inputs.txt`에 만든 재료를 적어 둔다: module 선택과 `module.conf`에서 읽은 구성, stock `vendor_boot`와 `vbmeta`, 서명 key, build script, `.ko` 각각의 sha256, `cf/arm64`의 항목 목록. `autoload.conf`에는 결과 두 이미지의 sha256을 적는다. `scripts/vendor_boot_build.sh --check`가 재료 목록을 다시 만들어 비교하고, 두 이미지가 기록과 같은지, `product/`의 link가 온전한지 본다. 어긋나면 `s1_launch.sh`가 기기를 만들지 않고 `vendor_boot_build.sh`를 다시 돌리라고 알린다(종료 코드: 0 사용, 2 firmware 구성이 달라 stock, 1 거부). 결과는 `build/android.new.<pid>`에 다 만들어 `--check`를 통과시킨 뒤 rename으로 `build/android`와 바꾸므로, 중간에 끊긴 빌드는 이전 결과를 그대로 둔다 |
| 올라오는 시점 | kernel 시각 4초대(first-stage init, `vendor`와 `/data` mount 전). recovery(fastbootd) 부팅에서도 같은 목록을 올린다 |
| 확인 | `scripts/s1_smoke.sh`는 기기가 어느 `vendor_boot`로 만들어졌는지를 기기에서 읽는다(LK가 bootconfig로 넘기는 `ro.boot.vbmeta.vendor_boot.digest`). `build/android`의 digest와 같으면 부팅 뒤와 재부팅 뒤에 목록의 module이 모두 올라와 있는지 보고, stock의 digest면 확인할 것이 없다고 적고, 둘 다 아니면(이전 빌드로 만든 기기) FAIL로 처리한다. `scripts/vendor_boot_test.sh`는 기기 없이 build script와 launch의 이미지 선택을 시험한다: 같은 결과가 다시 나오는지(다른 umask 포함), firmware 구성별 선택, 낡거나 섞인 결과의 거부, `vbmeta` 비교의 반대 사례 |

`vendor_dlkm`(second-stage에서 올리는 module 자리)에는 넣지 않았다. super partition과 `vbmeta_vendor_dlkm`을 다시 만들어야 한다. `/dev/trusty-ipc-dev0`의 SELinux label은 `u:object_r:device:s0`이다. 이 image의 `file_contexts`와 `ueventd.rc`에 이 node의 항목이 없어서다. root만 열 수 있고(`crw------- root root`), HAL이 쓰려면 vendor image를 바꿔야 한다.

### FF-A: normal world에서 secure partition 호출 — 2026-12-11

**구성.** Hafnium 구성(`MSOC_SECURE_OS=hafnium`)에서 Android 쪽이 secure partition을 FF-A로 호출한다. GKI에는 FF-A driver가 빠져 있어(`CONFIG_ARM_FFA_TRANSPORT is not set`) kernel tree의 driver를 vendor module로 올린다.

```
apps/msoc_ffa_test (EL0)         ioctl(/dev/msoc_ffa_test)
  └ msoc_ffa_test.ko             arm_ffa bus의 client driver, test partition의 UUID로 bind
      └ ffa-module.ko, ffa-core.ko   kernel의 arm_ffa driver (drivers/firmware/arm_ffa 그대로)
          └ SMC ─▶ pKVM (EL2, FF-A 중계) ─▶ SPMD (EL3) ─▶ Hafnium (S-EL2) ─▶ test partition (S-EL1)
```

| 항목 | 내용 |
|---|---|
| `modules/arm_ffa` | 소스 없이 `module.conf`만 있다. `INTREE_SRC=drivers/firmware/arm_ffa`로 kernel tree의 driver를 수정 없이 빌드하고, GKI 설정에 없는 `CONFIG_ARM_FFA_TRANSPORT`를 make 인자와 `-D`로 준다. 필요한 symbol은 모두 KMI에 있다 |
| `modules/msoc_ffa_test` | FF-A client driver. `ffa_device_id`에 test partition의 UUID(`b9eedc68-1cd4-4df4-8ba1-7daf7303ef56`)를 두고, bind되면 `/dev/msoc_ffa_test`를 만든다. ioctl 셋: direct request 하나(`sync_send_receive`), memory sharing 시험, notification 시험. 뒤의 둘은 단계별 결과를 돌려준다 |
| test partition | `secure/testsp`. direct request의 첫 data word가 명령, 응답의 첫 data word가 상태다. 명령 정의는 `secure/testsp/testsp_proto.h`이고 client module이 같은 파일을 쓴다 |
| pKVM | host의 FF-A 호출을 EL2에서 받아 SPMC로 중계한다. version 협상과 RX/TX buffer는 pKVM이 SPMC와 따로 맺는다. 그래서 부트로더가 `FFA_VERSION`을 먼저 부르면 안 된다(S5 절) |
| version | driver 1.2, Hafnium 1.2 (`ARM FF-A: Firmware version 1.2 found`). test partition의 manifest는 1.1 |
| SPMC가 없는 구성 | Trusty 구성(S4)에서는 `ffa-module.ko`가 `FFA_VERSION returned not supported`로 로드를 거부한다 |

**memory sharing.** normal world의 page를 partition과 공유하는 경로다.

```
kernel (client)                 pKVM (EL2)                    Hafnium (S-EL2)              partition (S-EL1)
 mem_ops->memory_share ───────▶ host page를 "shared"로 표시 ─▶ handle 발급
 direct request(retrieve, handle) ─────────────────────────────────────────────────────▶ FFA_MEM_RETRIEVE_REQ
                                                               partition의 stage 2에 map ◀─┘ (RX buffer로 주소 범위 수신)
                                                                                           stage 1에 NS block으로 map, 읽고 쓰기
 direct request(relinquish) ───────────────────────────────────────────────────────────▶ FFA_MEM_RELINQUISH
 mem_ops->memory_reclaim ─────▶ SPMC에 reclaim, host page 상태 복구
```

| 항목 | 내용 |
|---|---|
| 주소 공간 | Hafnium은 partition에 secure IPA 공간과 non-secure IPA 공간을 따로 준다(`VTCR_EL2.NSA=1`, `VSTCR_EL2.SA=0`, stage 2 table은 공용). 공유받은 memory는 물리 주소 그대로 non-secure 쪽에 map되고, partition은 stage 1 descriptor의 NS bit로 그쪽을 고른다 |
| partition의 stage 1 | level 1 table 하나(1 GiB block 512개, 39-bit). 첫 GiB는 secure identity map(partition 자신), 공유 영역이 걸친 GiB는 retrieve 동안만 NS block으로 map한다. 그래서 공유 영역은 첫 GiB 밖이어야 한다(`msoc`의 DRAM은 `0x8000_0000`부터) |
| message buffer | partition이 부팅 때 자기 memory의 두 page를 `FFA_RXTX_MAP`으로 등록한다. retrieve 응답(주소 범위 목록)이 RX buffer로 온다 |
| retrieve 요청 | FF-A 1.1 형식. sender와 handle은 요청자가 준 값, data access RW, instruction access는 지정하지 않는다(share에서는 지정하면 거부된다) |
| reclaim 순서 | partition이 relinquish하기 전의 reclaim은 Hafnium이 `DENIED`로 거부하고, pKVM은 host page 상태를 그대로 둔다. 시험이 이 경우를 확인한다 |
| SPMC manifest | normal world memory 범위가 `ns-memory` node로 있어야 share를 받는다(`secure/testsp/tos_fw_config.dts`: `0x8000_0000`부터 4 GiB) |

**notification.** 양쪽이 서로에게 bit 하나를 세워 알리는 비동기 신호다. 받는 쪽이 먼저 보낼 상대를 bind해야 한다.

| 방향 | 흐름 |
|---|---|
| kernel → partition | partition이 `FFA_NOTIFICATION_BIND`(direct request로 요청받아 수행) → kernel `notify_send`(`FFA_NOTIFICATION_SET`) → Hafnium이 schedule receiver interrupt(SGI 8)를 normal world에 올림 → `arm_ffa` driver가 `FFA_NOTIFICATION_INFO_GET`으로 대상 partition을 알아내 client의 callback 호출 → client가 `FFA_RUN`으로 partition을 실행 → Hafnium이 partition에 notification pending interrupt(virtual interrupt 5) 주입 → partition의 IRQ handler가 `FFA_NOTIFICATION_GET` |
| partition → kernel | kernel `notify_request`(driver가 `FFA_NOTIFICATION_BIND`) → partition이 `FFA_NOTIFICATION_SET`(direct request로 요청받아 수행) → schedule receiver interrupt → driver가 자기 앞으로 온 bitmap을 읽어 등록된 callback 호출 |

- partition manifest에 `notification-support`가 있어야 한다.
- partition은 interrupt를 평소에 막아 두고, partition manager에서 돌아온 직후의 짧은 구간에서만 연다. virtual interrupt는 Hafnium의 hypercall(`HF_INTERRUPT_ENABLE`, `HF_INTERRUPT_GET`)로 다룬다.
- pKVM은 notification 호출과 `FFA_RUN`을 그대로 SPMC에 넘긴다.

**확인한 범위.** 기기에서 `scripts/ko_test.sh msoc_ffa_test` 통과(`logs/103_ffa2_test.log`, 반복 `logs/104_ffa2_test_again.log`): partition 발견과 bind, 64-bit direct request, memory sharing(1 page / 1 range, 5 page / 2 range: 양방향 data 확인, 이른 reclaim 거부, relinquish, reclaim), notification 양방향(schedule receiver interrupt와 `FFA_RUN`, notification pending interrupt 포함). `FFA_MEM_LEND`, 여러 fragment의 share, per-vCPU notification, 32-bit direct request, 동시 호출은 시험하지 않았다. v2.13 기반 Hafnium으로 바꾼 뒤 같은 시험을 다시 통과했다(`logs/110_hf213_ffa_test.log`).

**Trusty partition 호출 (`msoc_trusty_test`).** `MSOC_SP=trusty` 구성에서는 같은 `arm_ffa` module 위에 Trusty용 client를 올린다. Trusty 쪽 interface는 S5 절의 "Trusty를 partition으로 올리는 구성"에 있다.

```
apps/msoc_trusty_test (EL0)      ioctl(/dev/msoc_trusty_test)
  └ msoc_trusty_test.ko          Trusty의 UUID로 bind. direct request 전달, FFA_RUN
      └ ffa-module.ko, ffa-core.ko
          └ SMC ─▶ pKVM ─▶ SPMD ─▶ Hafnium ─▶ Trusty (S-EL1, 호출한 CPU의 execution context)
```

| 항목 | 내용 |
|---|---|
| `modules/msoc_trusty_test` | ioctl 셋: direct request 하나를 그대로 전달하고 보낸 CPU 번호를 같이 돌려준다(`MSOC_TRUSTY_TEST_IOC_SEND`), 호출한 CPU에서 `FFA_RUN` 한 번(`_RUN`), module의 counter(`_STATS`). schedule receiver callback을 등록해 두고, 불리면 지목된 CPU의 work에서 `FFA_RUN`을 한 뒤 idle 조회로 더 돌릴지 정한다. Trusty driver는 아니다: IPC와 memory sharing이 없다 |
| `apps/msoc_trusty_test` | idle 조회, version 문자열, CPU 수, 모르는 message 거부. CPU마다(affinity로 고정) execution context의 응답과 `FFA_RUN`. nopcall 뒤 Trusty가 CPU를 요청하는 경로(schedule receiver interrupt → callback → `FFA_RUN`). API version 협상 뒤 standard call 하나(`SMC_SC_LOCKED_NOP`)를 접수시키고 결과를 받는다 |
| bus | `arm-ffa-1`, `arm-ffa-2`가 Trusty(`0x8001`, UUID 둘), `arm-ffa-3`이 kernel 자신이다 |

기기에서 `scripts/ko_test.sh msoc_trusty_test` 통과(`logs/115_trustysp_device_test.log`, 반복 `logs/116_trustysp_device_test_again.log`). version 문자열은 부팅 console의 Trusty banner와 같았고, CPU 0~3의 context가 모두 응답했으며, standard call은 Trusty가 schedule receiver interrupt로 CPU를 받아 처리했다.

**Trusty driver와 TIPC (`modules/trusty`) — 2026-12-11 동작.** `MSOC_SP=trusty` 구성에서 Trusty의 Linux driver를 vendor module로 올린다. userspace는 `/dev/trusty-ipc-dev0`으로 Trusty app의 port에 연결해 message를 주고받는다(TIPC). `msoc_trusty_test`와는 같은 FF-A device에 bind하므로 둘 중 하나만 올린다.

```
apps/trusty (EL0)                open(/dev/trusty-ipc-dev0), TIPC_IOC_CONNECT("com.android.trusty.avb"), write / read
  └ trusty-ipc.ko                TIPC. virtio driver: channel, message buffer
  └ trusty-virtio.ko             Trusty가 내놓는 virtio device를 등록. virtqueue memory를 Trusty와 공유, kick
      └ trusty-core.ko           fastcall / standard call, CPU별 nop thread(Trusty에 CPU를 주는 쪽), shared memory 관리
          └ trusty-ffa.ko        transport: Trusty message를 FF-A direct request로, FFA_RUN, FFA_MEM_SHARE
              └ ffa-module.ko, ffa-core.ko
                  └ SMC ─▶ pKVM ─▶ SPMD ─▶ Hafnium ─▶ Trusty (S-EL1) ─▶ app (S-EL0, 예: AVB)
```

| 항목 | 내용 |
|---|---|
| source | AOSP `kernel/common-modules/trusty`, branch `main-kernel-2026`의 `753a37b7`. kernel tree 밖의 저장소라 `scripts/kernel_fetch.sh`가 `src/kernel/trusty-modules`에 따로 받는다. `modules/trusty/module.conf`의 `EXT_SRC`가 이 위치를 가리킨다 |
| 빌드 | module 넷. 설정은 FF-A transport만 켠다(`CONFIG_TRUSTY_FFA_TRANSPORT`, `CONFIG_TRUSTY_VIRTIO`, `CONFIG_TRUSTY_VIRTIO_IPC`). SMC transport와 `trusty-log`, `trusty-test`는 넣지 않았다. 필요한 symbol은 모두 KMI에 있다 |
| device tree | driver는 platform device 계층 `trusty-ffa`(`android,trusty-ffa-v1`) → `trusty-core`(`android,trusty-core-v1`) → `virtio`(`android,trusty-virtio-v1`), `log`에 bind한다. firmware를 `MSOC_SP=trusty`로 빌드하면 LK가 kernel에 넘기는 DT에 이 node를 넣는다(`board_fixup_fdt`, build define `MSOC_TRUSTY_FFA`). 다른 구성의 DT에는 없다 |
| 로드 순서 | `ffa-core` → `ffa-module` → `trusty-core` → `trusty-ffa` → `trusty-ipc` → `trusty-virtio`. `trusty-ipc`가 먼저여야 한다. Trusty는 virtio device의 시작 요청을 Linux 쪽 driver가 이미 붙은 상태(status 7)에서만 받는다 |
| Trusty에 CPU를 주는 경로 | `trusty-core`가 CPU마다 nop thread를 둔다. standard call이나 virtqueue kick이 걸리면 그 CPU에서 direct request를 보내고, Trusty가 idle이 될 때까지 `FFA_RUN`을 반복한다. Trusty가 스스로 CPU를 원할 때(timer, 다른 CPU의 thread 깨우기)는 schedule receiver interrupt → `trusty-ffa`의 callback → 해당 CPU의 nop thread 순서다 |
| virtqueue | `trusty-virtio`가 device 목록(descriptor)과 virtqueue page를 `FFA_MEM_SHARE`로 Trusty와 공유한다. Linux → Trusty는 kick(nop call), Trusty → Linux는 Trusty에서 돌아올 때마다 driver가 queue를 확인한다 |
| driver patch | `patches/kernel-trusty-modules/0001`. (1) schedule receiver callback은 core device를 알아야 nop을 걸 수 있는데, core device의 probe 중에는 그 pointer가 아직 없어 probe 안의 첫 standard call이 끝나지 않았다. probe 중에는 platform bus에서 이름으로 찾는다. (2) Hafnium은 대기 중인 Trusty CPU의 pending interrupt를 `FFA_NOTIFICATION_INFO_GET`으로 한 번만 보고한다. 그 보고가 driver 준비 전에 소비되므로, Trusty의 scheduler 상태 page를 넘겨받는 시점에 모든 online CPU에 nop을 한 번 건다 |
| Trusty 쪽 수정 | `patches/trusty-trusty-kernel/0001`. upstream `cd97f316`의 backport: FF-A 1.2의 `FFA_MSG_WAIT`은 RX buffer를 놓는데, Trusty는 retrieve 응답을 읽기 전에 buffer를 잃지 않도록 유지 flag를 줘야 한다. 없으면 memory retrieve 뒤 `arm_ffa_rx_release … err = -31`이 난다. Android 17 release에는 들어 있어 2026-12-15에 patch를 뺐다 |
| QEMU 쪽 수정 | `patches/qemu/0002`(S3a 절). 없으면 driver를 올리고 십수 초 뒤 기기가 멈춘다. Trusty CPU 둘이 managed exit interrupt 처리 중 scheduler lock(`thread_lock`)을 다투다 `WFE`에서 깨어나지 못한다. lock은 비어 있고, Hafnium이 그 구간에서 normal world interrupt를 막아 두므로(`ICC_PMR_EL1`) kernel의 IPI도 그 CPU를 깨우지 못한다. kernel에는 hard lockup으로 보인다 |
| unload | driver를 내리는 경로는 쓰지 않는다. `rmmod trusty_virtio`가 `tipc_virtio_remove` 아래(`tipc_chan_queue_ctrlmsg`)에서 NULL pointer로 panic한다(원인 미확인, `logs/169_recheck_rmmod.log`). `module.conf`의 `KEEP=1`이 `ko_test.sh`에 "시험 뒤 내리지 않음"을 알린다. 내리려면 재부팅한다. 자동 로드 이미지로 만든 기기(S2 "부팅 때 자동 로드")는 재부팅하면 driver가 다시 올라온다. stock 이미지의 기기는 `ko_test.sh trusty`로 다시 올린다 |

`apps/trusty`가 보는 것: driver가 읽은 Trusty version 문자열(sysfs), `/dev/trusty-ipc-dev0` 생성, AVB app(`com.android.trusty.avb`) 연결과 `AVB_GET_VERSION` 요청/응답, 같은 요청 50회, 없는 port로의 연결 거부. AVB app은 normal world 연결을 허용하고 저장소 없이도 version 요청에 답하므로 첫 상대로 골랐다.

### KeyMint, Gatekeeper, secure storage를 Trusty로 — 2026-12-13

Android의 KeyMint와 Gatekeeper가 Trusty의 trusted app을 쓴다. 그 전에는 Cuttlefish의 software 구현(`…keymint-service.nonsecure`, `…gatekeeper-service.nonsecure`)이 normal world의 HAL process 안에서 돌았다. AOSP는 빌드하지 않았다. 바꾼 것은 odm partition 하나와 QEMU의 virtio serial port 하나, Trusty의 storage 설정이다.

```
keystore2 ── binder ── KeyMint HAL     /odm/bin/hw/android.hardware.security.keymint-service.trusty_tee  (hal_keymint_default)
gatekeeperd ─ binder ── Gatekeeper HAL  /odm/bin/hw/android.hardware.gatekeeper-service.trusty            (hal_gatekeeper_default)
                          │  /dev/trusty-ipc-dev0 (TIPC, Trusty driver, FF-A)
                          ▼
        Trusty (S-EL1, Hafnium의 partition): keymint app, gatekeeper app, storage app
                          │  TIPC port com.android.trusty.storage.proxy
                          ▼
            storageproxyd  /odm/bin/storageproxyd (tee) ── /data/vendor/ss/0
                          │  UFS 구성(2026-12-22부터 기본): /dev/sg1 = UFS의 RPMB unit
                          │     ── <instance>/msoc_rpmb/ufs_rpmb.img
                          │  virtio 구성: /dev/vport14p1 (virtio serial port "rpmb0")
                          ▼     ── rpmb_dev (host) ── <instance>/msoc_rpmb/RPMB_DATA
```

| 항목 | 내용 |
|---|---|
| HAL 실행 파일 | 세 program 모두 Android 17 release의 소스에서 AOSP 빌드 없이 만든다. KeyMint HAL(interface V5)은 `scripts/keymint_hal_build.sh`(Rust, cargo), Gatekeeper HAL과 `storageproxyd`는 `scripts/gatekeeper_storage_build.sh`(C/C++: Android.bp의 source와 flag, Soong의 전역 flag, Trusty tree의 clang과 NDK r29 sysroot). 쓰는 library(`libbase`, `libgatekeeper`, `libtrusty`, `libfstab`, wakelock, AIDL의 NDK 코드)와 libc++는 정적으로 묶는다. 기기에서 찾는 library는 `libbinder_ndk`, `liblog`, `libc`, `libdl`뿐이라 `/odm/lib64`는 없다. 2026-12-15 전에는 Trusty tree의 Android 16 prebuilt(`qemu_trusty_arm64-target_files-13220976.zip`)의 실행 파일과, 기기에 없는 library 여섯을 `/odm/lib64`에 넣어 썼다 |
| odm partition | stock odm은 0.5 MiB의 erofs이고 설정 파일과 SELinux 파일만 있다. `scripts/trusty_hals_build.sh`가 stock 내용에 위 파일과 `android/odm-trusty/`의 셋(init rc, `odm_file_contexts`, `ueventd.rc`)을 더해 8 MiB ext4로 다시 만든다(fstab에 odm의 ext4 줄이 원래 있다). `super.img`의 `odm_a`를 `lpadd --replace`로 바꾸고, `build/android/vbmeta.img`에서 odm의 hashtree descriptor만 새것으로 바꿔 다시 서명한다. dm-verity는 그대로 걸린다. vbmeta는 64 KiB로 만든다(cvd가 넘겨받은 vbmeta를 처음 쓸 때 그 자리에서 이 크기로 늘리기 때문에, 처음부터 그 크기여야 file이 바뀌지 않는다. `scripts/vendor_boot_build.sh`의 vbmeta도 같다). 산출물은 `build/android-trusty`(`odm.img`, `super.img`, `vbmeta.img`, cvd에 주는 `product/`) |
| service 정의 | vendor image와 APEX는 건드리지 않는다. `cvd`에 `--secure_hals=oemlock,host_keymint_secure,host_gatekeeper_secure`를 주면 guest가 host process와 통신하는 HAL package(`com.android.hardware.keymint.rust_cf_remote`, `com.android.hardware.gatekeeper.cf_remote`)를 고르고, 그 package의 VINTF(`IKeyMintDevice`, `ISharedSecret`, `ISecureClock`, `IRemotelyProvisionedComponent`, `IGatekeeper`의 `default`)가 등록된다. init은 이름이 같은 service 정의 가운데 먼저 읽은 것만 쓰고 `/odm/etc/init`을 APEX보다 먼저 읽는다. 그래서 odm의 rc(`android/odm-trusty/init.msoc_trusty.rc`)가 같은 이름(`vendor.keymint-rust`, `vendor.gatekeeper_default`)으로 Trusty HAL을 정의하면 package의 정의는 무시되고(`ignored duplicate definition`) Trusty HAL이 그 interface를 등록한다. host의 `secure_env`는 떠 있지만 guest에서 부르는 쪽이 없다 |
| SELinux | 처음에는 정책을 바꾸지 않았다(Enforcing). 2026-12-22에 UFS용 규칙 하나를 더했다("UFS: 부팅, RPMB, FMP" 절). stock 정책에 `tee`, `hal_keymint_default`, `hal_gatekeeper_default` domain과 `tee_device`, `tee_data_file` 규칙이 이미 있다. 더한 것은 label(`odm_file_contexts`: 실행 파일 셋, `/dev/trusty-ipc-dev0`, `/dev/vport14p1`, `/data/vendor/ss`)과 device node의 소유자·mode(`ueventd.rc`)다. `storageproxyd`의 거부 셋은 그대로 둔다: `/metadata/gsi`의 GSI 표시 검사(읽지 못하면 GSI가 아닌 것으로 본다), `ro.vendor.trusty.storage.fs_ready` 설정(이 기기에서 기다리는 쪽이 없다), Android 17판이 하는 vold 조회(거부되면 Android 16판처럼 `/proc/mounts`로 `/data`의 checkpoint를 본다). 거부는 logd의 auditd가 뜬 뒤에는 logcat에만 남는다 |
| secure storage | Trusty의 storage app은 저장을 직접 하지 못하고 Android의 `storageproxyd`에 맡긴다. 두 가지가 있다. (1) RPMB: 인증된 쓰기와 write counter가 있는 저장소. tamper-proof file system이 여기 선다. (2) `/data/vendor/ss`의 file: 내용은 Trusty가 암호화하고, 되돌림은 RPMB에 둔 superblock으로 알아챈다 |
| RPMB | UFS 구성은 UFS 장치의 RPMB를 쓴다("UFS: 부팅, RPMB, FMP" 절). virtio 구성은 Trusty tree의 mock 프로그램 `rpmb_dev`(host에서 돈다. Trusty build의 `host_tools/rpmb_dev`)를 쓴다. wrapper가 QEMU 실행마다 띄우고, QEMU에는 virtio serial device를 하나 더 달아(port 이름 `rpmb0`) socket으로 잇는다. 크기는 2048 block(512 KiB), data file은 instance 디렉터리의 `msoc_rpmb/RPMB_DATA`라서 기기를 지우면 `/data`와 함께 없어진다. `config.sh`의 `RPMB_MOCK=0`이면 달지 않는다. `rpmb_dev`는 Trusty tree의 clang에 든 `libc++.so`가 필요해서 `trusty_build.sh`가 `host_tools/lib`에 복사해 두고 wrapper가 그것을 쓴다(`src/trusty`가 없어도 뜬다) |
| Trusty 설정 | `trusty/project/msoc-trusty-hafnium.mk`: `WITH_HKDF_RPMB_KEY`(RPMB key를 hwkey에서 유도), `STATIC_SYSTEM_STATE_FLAG_PROVISIONING_ALLOWED=1`(key가 없는 RPMB에 첫 연결 때 key를 써 넣는 것을 허용), host tool `rpmb_dev` 빌드 |
| 선택 | `scripts/s1_launch.sh`가 firmware가 Hafnium + Trusty이고 `scripts/trusty_hals_build.sh --check`가 통과하면 이 구성으로 기기를 만든다. `MSOC_TRUSTY_HALS=0`이면 stock HAL로 만든다. KeyMint 구현이 바뀌면 `/data`의 key를 열 수 없으므로 전환은 기기를 새로 만드는 것으로만 한다 |

**부팅 순서.** `early_hal`에서 KeyMint HAL과 `storageproxyd`가 뜬다. 이때는 `/data`가 없어서 RPMB만 쓸 수 있다. 첫 부팅이면 `vold`가 `/data`를 암호화하기 전에 keystore2를 통해 `deleteAllKeys`를 부르고, KeyMint app은 tamper-proof file system의 secret file을 지운다. 즉 `/data`가 생기기 전에 RPMB 경로가 살아 있어야 한다. `post-fs-data`에서 `/data/vendor/ss`를 만들고 `storageproxyd`를 다시 띄우며, Gatekeeper HAL은 class `hal`에서 뜬다.

**`storageproxyd`가 뜨지 못하면** 첫 부팅이 `vdc cryptfs encryptFstab`에서 출력 없이 멈춘다. KeyMint app이 storage port를 끝없이 기다리고, init은 `vdc`를 기다리느라 service를 다시 띄우지도 log를 내지도 못한다. 이번에 두 번 겪었다. 한 번은 port 이름이 틀려서, 한 번은 `/odm/lib64`에 library가 빠져서다(손으로 돌릴 때는 `/data`의 실행 파일이라 system library가 보여서 드러나지 않았다). QEMU monitor의 `info qtree`에서 `rpmb0` port가 `guest off`이면 `storageproxyd`가 port를 열지 못한 것이다.

**port 이름의 의존**(virtio 구성). `/dev/vport14p1`의 14는 그 virtio serial device가 virtio device 가운데 몇 번째인가다. Cuttlefish가 열네 개(virtio0 ~ 13)를 달고 wrapper가 그 뒤에 하나를 더한다. Cuttlefish 쪽 구성이 바뀌어 번호가 달라지면 `android/odm-trusty`의 세 파일을 고쳐야 한다. `scripts/trusty_hals_test.sh`가 port 이름(`rpmb0`)으로 실제 node를 찾아 `storageproxyd`가 그것을 열고 있는지 본다.

**확인** (`scripts/trusty_hals_test.sh --reboot`, `logs/311`): 세 service가 `/odm`의 실행 파일로, 해당 domain에서, `/dev/trusty-ipc-dev0`을 연 채 돈다. 다른 KeyMint·Gatekeeper HAL process는 없다. 세 domain의 SELinux 거부는 위 SELinux 줄의 `storageproxyd` 셋뿐이다(2026-12-15까지 시험이 `dmesg`만 봐서 이 셋을 놓쳤다). keystore로 만든 key의 속성이 secure 쪽에서 강제되는 것으로 나오고(`Hardware:` 목록) 서명과 검증이 된다. PIN을 등록하면 맞는 값은 통과하고 틀린 값은 거절되며, host의 RPMB file과 `/data/vendor/ss/0`이 바뀐다. key 작업 두 갈래와 PIN 확인 한 갈래를 동시에 돌려 30건이 모두 성공한다(TIPC client가 셋이어도 응답이 빠지지 않는다). PIN을 둔 채 재부팅하면 user가 잠겨 있고(`RUNNING_LOCKED`), PIN을 넣으면 풀린다(`RUNNING_UNLOCKED`). 이 마지막 항목은 Gatekeeper app이 만든 token을 KeyMint app이 받아들여 user의 storage key를 푸는 경로다.

**시간.** 같은 시간대에 번갈아 재부팅한 값으로는 차이가 없다.

| HAL | `sys.boot_completed`까지 | launcher까지 | log |
|---|---|---|---|
| Trusty | 118.7초, 106.9초 | 176.7초, 183.7초 | `logs/314`, `logs/321` |
| stock | 118.8초, 118.1초 | 172.7초, 178.3초 | `logs/317`, `logs/318` |

RSA key 생성(`keystore_cli_v2 generate`) 2.1초, PIN 등록 1.9초, PIN 확인 0.7초다(TCG 위의 값).

**한계.**

- **RoT 정보의 출처.** KeyMint app은 verified boot key, lock 상태, boot hash, patch level을 받아야 동작한다. 실제 기기처럼 bootloader가 넘기고 TA는 그 뒤의 변경을 받지 않는다(2026-12-17, P5a): LK의 TEE 세션이 AVB 결과와 boot image header의 값을 `SetBootParams`, `ConfigureBootPatchlevel`로 보낸다(`boot/tee_session.c`). 개발 기기라 값은 key 0, unlocked, `Unverified`다. 그 전에는 HAL이 Android property에서 읽어 넘겼다. VM 구성의 KeyMint는 같은 값을 pvmfw가 검증한 DT에서 받는다.
- **key의 뿌리.** Trusty의 hwkey와 hwrng는 fake 구현이다(S4 절). RPMB key와 storage 암호화 key가 여기서 나오므로 고정값에서 유도된 key다. SoC의 RoT 블록 모델이 들어갈 자리다.
- **RPMB는 host의 file이다.** 쓰기 인증과 counter는 Trusty와 mock 사이에서 지켜지지만, host에서 file을 지우거나 예전 것으로 바꾸는 것은 막지 못한다. UFS 구성에서도 장치 안의 상태가 file인 것은 같다.
- **attestation.** key와 ID는 새 기기마다 `scripts/attestation_provision.sh`로 넣는다(AOSP 도구와 공개된 AOSP test keybox, 2026-12-17). 제품 key가 아니므로 시험용이다. TEE의 TA는 HAL이 넘기는 ID를 거절한다(`Attempt to set attestation IDs externally`). RKP 서버가 없어 odm에서 `remote_provisioning.tee.rkp_only=0`으로 둔다.
- **정적 link.** HAL 셋은 기기의 `/vendor/lib64`(`libbase` 등)를 쓰지 않아 ABI를 맞출 일이 없다. 대신 그 library에 들어가는 수정은 다시 빌드해야 반영된다.
- **하지 않은 것.** StrongBox는 없다. Weaver, oemlock, confirmation UI 등 다른 HAL은 Cuttlefish의 것 그대로다. 기기 안에서 factory reset을 해 `/data`만 새것이 된 경우는 시험하지 않았다.

### Trusty를 Android 17 release로, KeyMint V5 HAL — 2026-12-15

CTS의 Keystore module에서 ML-DSA 시험 49개가 실패했다(`logs/336`). ML-DSA는 KeyMint interface V5(Android 17)에서 들어왔는데 HAL은 Trusty prebuilt의 V4였고, Trusty의 KeyMint app도 ML-DSA를 몰랐다. Trusty tree 전체를 Android 17 release로 올리고 V5 HAL을 직접 빌드했다.

**Trusty tree.** 공개 Trusty manifest는 2025-03에 멈췄다. 대신 project마다 있는 tag `android-17.0.0_r2`의 commit을 `scripts/trusty.lock`에 적었다(없는 project 9개는 이전 commit). 세 저장소(KeyMint, KeyMint app, BoringSSL)만 올리는 방법은 Android 17의 crate와 KeyMint 코드가 Rust 1.85 이상을 요구해 다른 저장소로 번져서 버렸다. toolchain은 그 release가 고르는 clang `r596125`와 Rust 1.96.0(`prebuilts/rust-toolchain/linux-x86`)이다. makefile이 AOSP 배치를 전제하므로 LK, headers, TF-A(Trusty의 것)를 `external/trusty/` 아래로 옮겼다. 그 결과 Trusty 쪽에 얹었던 patch 셋(LK의 Hafnium interrupt driver 둘, Trusty kernel의 RX buffer 하나)이 release에 들어 있어 빠졌다.

| 바꾼 것 | 이유 |
|---|---|
| `aidl`을 소스에서 빌드(`scripts/aidl_build.sh`) | tree의 prebuilt `aidl`(2026-08-28 snapshot)은 release보다 새것이라 C++ 출력이 `TransactionCodeData::schemas`를 쓰고, release의 binder에는 그 field가 없다. Android tree 안의 빌드도 직접 빌드한 `aidl`을 쓴다 |
| Trusty의 메모리를 고정값으로(`ARM64_BOOT_PROTOCOL := STATIC`, `MEMBASE`, `MEMSIZE`, `KERNEL_LOAD_OFFSET`) | release의 Hafnium은 partition을 `x0 = 0`으로 시작한다. Trusty의 기본(`X0_MEMSIZE`)은 x0를 메모리 크기로 읽어 identity map이 2 MiB만 덮고, BSS를 지우다 translation fault로 멈춘다(console이 켜지기 전이라 Hafnium에는 `SMC 0x3c000000` 반복만 보인다). Trusty의 Hafnium project(`qemu-generic-arm64-gicv3-hafnium-test-debug.mk`)와 같은 설정이다 |
| EL3_Monitor에 TRNG 서비스(`TRNG_SUPPORT=1`, `tfa/plat/msoc/msoc_trng.c`) | release의 Trusty는 entropy를 SMCCC TRNG에서 받고 없으면 panic한다. entropy는 CPU의 `RNDR`(QEMU가 host의 난수로 답한다)이다. 실제 SoC라면 TRNG 블록이 할 일이고, RoT 모델이 들어갈 자리다 |
| Hafnium manifest에 `smc_whitelist`(TRNG 다섯 개) | Hafnium은 partition의 SMC를 기본으로 막는다. Trusty의 Hafnium project와 같은 목록이다 |
| partition manifest의 두 번째 UUID | release 값(`b52860c6…`)으로 |
| `patches/trusty-external-hafnium/0002` | release의 Hafnium은 normal world에서 `FFA_VERSION`이 아닌 FF-A 호출이 오면 그 world의 버전을 고정한다. SPMD가 secure interrupt를 알리는 `FFA_INTERRUPT`도 그렇게 세어서, LK가 AVB를 하는 동안 Trusty의 timer interrupt가 오면 버전이 v1.3으로 고정되고 pKVM의 `FFA_VERSION 1.2`가 거절된다(`kvm: Failed to init hyp memory protection`). `FFA_INTERRUPT`를 그 조건에서 뺐다. AOSP `main`에도 같은 조건이 있다 |

**KeyMint HAL.** `android.hardware.security.keymint-service.trusty_tee`(`system/core/trusty/keymint`)를 AOSP 빌드 없이 만든다. 2026-12-17까지는 feature `nonsecure`(RoT 값을 Android property에서 읽어 넘긴다)로 빌드했고, bootloader가 RoT를 넘기면서 뺐다.

| 단계 | 내용 |
|---|---|
| 소스 | `scripts/keymint_hal_fetch.sh`: 같은 tag의 sparse clone(`src/a17`), Android의 crate 모음에서 쓰는 crate만, crates.io에서 build 보조 crate 셋(Soong에는 필요 없어 모음에 없다), 기기 빌드의 `libbinder_ndk.so`, NDK r29의 aarch64 sysroot 일부(60 MiB) |
| AIDL | 고정된 interface(keymint V5, rkp V3, secureclock V1, sharedsecret V1)를 직접 빌드한 `aidl`로 Rust로 만들고, Soong의 `aidl_rust_glue.py`로 crate root를 만든다 |
| binder | NDK binder header를 Trusty tree의 `bindgen`으로(Android.bp의 flag 그대로), compat shim(C++)은 정적 library로 |
| 빌드 | `android/keymint-hal/gen_workspace.py`가 crate마다 Cargo.toml을 만든다(Android.bp의 vendor variant와 같은 feature, cfg `android_vendor`). 제3자 crate는 Android의 모음을 cargo의 directory source로 준다. crate마다 하나의 version만 있으므로 version 요구는 풀었다(Soong과 같다). `rustutils`는 property 읽기 함수 하나짜리 대체물(`android/keymint-hal/rustutils`) |
| target | Rust 1.96.0의 `aarch64-linux-android` std(BTI와 `panic=abort`로 빌드되어 있어 모든 crate를 그렇게 빌드), NDK sysroot, link는 기기의 `libbinder_ndk.so`(NDK 것에는 service manager 등 platform 함수가 없다) |
| 결과 | 2.1 MB, 필요한 library는 `liblog`, `libbinder_ndk`, `libc`, `libdl`뿐이다. interface hash가 V5의 것이다 |

**확인.** firmware 단독 실행에서 Trusty가 FF-A로 뜨고, 기기가 4분 16초에 부팅했다. Trusty driver가 release의 Trusty와 API 5로 붙는다. `scripts/trusty_hals_test.sh --reboot` 19항목 통과, CTS의 `MlDsaTest` 7개 통과(전체 module 결과는 `plan.md` 4절).

**Gatekeeper HAL과 `storageproxyd`** (같은 날). 같은 tag의 C/C++ 소스를 `scripts/gatekeeper_storage_build.sh`로 빌드한다. 소스는 대부분 Trusty tree에 같은 commit으로 있다(`system/core`, `system/libbase`, `system/gatekeeper`, `hardware/libhardware`, `external/fmtlib`). 없는 넷만 `scripts/keymint_hal_fetch.sh`가 받는다: `system/fs/fs_mgr`의 `libfstab`(Android 17에서 `system/core` 밖으로 옮겨졌다), `system/gsid`의 header, `hardware/libhardware_legacy`의 wakelock, `system/hardware/interfaces`의 vold·suspend AIDL. AIDL은 NDK backend로 만든다. Gatekeeper V1은 동결되지 않은 KeyMint V6를 import하므로 빌드 규칙대로 V6(current) 정의를 쓴다(쓰는 것은 `HardwareAuthToken` 같은 데이터형뿐이다). 컴파일에는 Soong의 전역 flag(C `gnu23`, C++ `gnu++23`, 경고 예외 목록)를 준다. 그렇지 않으면 `libbase`가 컴파일되지 않는다. 결과는 0.4 MB와 0.5 MB다.

### memory map을 Exynos 2600 기준으로, always-on sub-system — 2026-12-20

**구성.** `msoc`의 기준 SoC를 Exynos850에서 Exynos 2600(S5E9965)으로 옮기고, SoC의 always-on sub-system(APM0, ASM)을 Cortex-M55 core로 넣었다. 근거는 Galaxy S26 open source kernel(`src/galaxy-s942n`, git 밖)이다. 조사와 계획은 `reports/subsystem_apm_findings.md`, `reports/subsystem_apm_plan.md`. S3e 절의 memory map 표는 이 절의 표로 바뀌었다.

| 구성 요소 | 위치 | 내용 |
|---|---|---|
| 머신 | `machine/hw/arm/msoc.c` | memory map, interrupt 번호, CPU affinity. 시험용 머신 `msoc-subsys-test`도 여기 |
| PMU_ALIVE | `machine/hw/arm/msoc_pmu.c` | reset 원인, 유지 register, software reset, bit set / clear 별칭, sub-system core의 run 제어 |
| sub-system | `machine/hw/arm/msoc_subsys.c` | Cortex-M core, 자체 memory map, window, APM0 / ASM 묶음, tick counter |
| mailbox | `machine/hw/arm/msoc_mbox.c` | AP와 sub-system 사이의 공용 mailbox block |
| 선언 | `machine/include/hw/arm/msoc.h` | 위 장치의 type과 주소 |
| QEMU patch | `patches/qemu/0011-*.patch` | 새 source를 build에 추가, Armv8-M core를 4K page 머신에 허용, `-smp` 밖의 core 수를 TCG에 알림 |
| 시험 | `scripts/subsys_test.sh`, `tests/subsys/` | probe firmware와 qtest로 AP 역할을 하는 script |

**memory map.**

| 주소 | 크기 | 내용 | Exynos 2600 대응 |
|---|---|---|---|
| `0x0000_0000` | 16 MiB | flash0: boot ROM | iROM |
| `0x0100_0000` | 16 MiB | flash1: boot storage(flash로 부팅할 때만. UFS로 부팅하면 비어 있음) | 저장 장치의 boot 영역 |
| `0x0202_0000` | 224 MiB | secure RAM(변경 없음): 앞 2 MiB는 firmware, `0x0220_0000`부터 secure OS | iRAM. secure OS는 실제로는 DRAM |
| `0x0203_B000` | 0x57000 | APM0의 SRAM. AP의 두 world에서 모두 보임 | `esca_phy0_layer` SRAM |
| `0x0209_2000` | 0x8000 | ASM의 SRAM | `esca_app_layer` SRAM |
| `0x1000_0000` | 4 KiB | chip ID. `PRO_ID` = `0xE9965000` | `chipid@10000000` |
| `0x1020_0000` | 64 KiB | GICv3 distributor. ITS 자리는 `0x1024_0000`(쓰지 않음), redistributor는 `0x1026_0000`(0x140000) | `interrupt-controller@10200000` |
| `0x1084_0000` | 4 KiB | console UART. IP는 PL011 | `uart@10840000`(IP는 Samsung UART) |
| `0x1104_0000` | 4 KiB | secure UART(TF-A crash console) | `uart@11040000` |
| `0x1486_0000` | 64 KiB | PMU_ALIVE | PMU_ALIVE |
| `0x1490_0000` | 4 KiB | RTC_0 중 tick counter(+0x90, 32.768 kHz)만 | `timer_apm` |
| `0x14CB_0000`, `0x14D5_0000` | 4 KiB | mailbox AP ↔ ASM, AP ↔ APM0 | 모델이 정한 주소(아래) |
| `0x3800_0000` | 2 MiB | BLK_UFS: `D_TZPC_UFS` `0x3801_0000`, `SYSREG_UFS` `0x3802_0000`, UFS controller `0x3810_0000`부터(`ufs=on`일 때) | `ufs@38100000` |
| `0x1000_0000` ~ `0x3FFF_FFFF`, `0x6000_0000` ~ `0x6FFF_FFFF`의 나머지 | | 비어 있음: decode error(2026-12-26부터. 3절 "Bus error") | CMU 등 |
| `0x4000_0000` ~ `0x5FFF_FFFF` | | SoC에 없는 `virt` 장치: platform bus, RTC, fw_cfg, GPIO, secure GPIO(`0x420b_0000`), virtio-mmio(`0x4210_0000`), GICv2m(`0x4230_0000`), PCIe MMIO(`0x4400_0000`), I/O, ECAM | 2600이 비워 둔 범위 |
| `0x8000_0000` | | DRAM | DRAM |

**PMU_ALIVE register.**

| offset | 이름 | 근거 |
|---|---|---|
| `0x0190` | `SYSIP_DAT0`(reboot mode) | 2600 device tree(`reboot-cmd-offset`) |
| `0x0404` | `RST_STAT` | Exynos 공통 |
| `0x0800` ~ `0x080C` | `INFORM0` ~ `INFORM3` | 공통, `INFORM3`은 2600 source |
| `0x3C00` | `SYSTEM_CONFIGURATION`. bit 1이 software reset | 2600 device tree(`reboot-offset`) |
| `offset \| 0xC000`, `offset \| 0x8000` | bit 번호를 쓰면 그 bit를 set / clear | 2600 source(`pmucal_rae.c`) |
| `0x3500`, `0x3540`, `0x3580` | `APM0_CPU0`, `APM0_CPU1`, `ASM_CPU0`의 `CONFIGURATION`(bit 0: 1이면 실행). `STATUS`는 +4 | 모델이 정함. 같은 SoC의 `CHUB_CPU_CONFIGURATION` 방식 |

**interrupt와 CPU.**

- `virt` 장치는 번호를 유지하되 GICv2m 뒤의 SPI는 176 ~ 239, SMMU는 240으로 옮겼다. SoC 번호는 mailbox APM0 → AP 61, ASM → AP 62를 쓴다.
- AP의 CPU는 8개 그대로이고 affinity만 2600 방식이다(CPU n이 `0x<n>00`). EL3_Monitor의 core 번호 계산과 power domain 표(`tfa/plat/msoc/msoc_topology.c`), Hafnium manifest의 CPU 목록이 이를 따른다.
- SPI는 UFS가 있으면 928개다(UFS가 829번. QEMU patch `0014`), 없으면 256개다.

**sub-system.**

- **경계**: SRAM(memory region), window, interrupt 선, core별 run 선과 전원 선, clock. `backend` 속성은 `model`만 있다(외부 simulator 연결을 고를 자리).
- **내부 memory map**: SRAM이 0번지. SoC register는 AP 주소 + `0x9000_0000`(`0x1000_0000` ~ `0x3FFF_FFFF`), AP 주소 − `0x2000_0000`(`0x6000_0000`대). 2600 kernel의 `fvmap.c`가 firmware 쪽 주소를 AP 주소로 바꾸는 식에서 가져왔다.
- **core 기동**: AP가 SRAM에 image를 쓰고 PMU의 `CONFIGURATION` bit 0을 올리면 core가 SRAM의 vector table에서 시작한다. `STATUS`는 core의 실제 상태를 보여 주며 설정보다 조금 늦게 따라온다.
- **system reset**: PMU의 유지 register는 그대로이고 core의 run 제어만 풀린다(core는 reset 상태로 돌아간다).
- **모델이 정한 값**: core 종류(Cortex-M55), mailbox 주소(Exynos 2500 device tree의 값에 두 SoC의 always-on block 주소 차이 `0x0100_0000`을 더함), NVIC의 mailbox interrupt 번호(0), core의 속도 단계와 clock(512 MHz), run 제어 register.
- **아직 없는 것**: CMU와 DVFS, power gating, sleep. firmware와 kernel driver는 다음 절, core의 속도 단계는 그다음 절.

### ESCA v3: firmware, EPBL의 적재, kernel driver — 2026-12-20

**구성.** always-on sub-system 둘에 ESCA v3 방식의 firmware를 올렸다. EPBL이 image를 검증해 SRAM에 싣고 core의 reset을 푼다. kernel에서는 Galaxy S26 source의 ESCA v3 driver가 그대로 probe해 두 layer와 IPC를 주고받는다. 범위는 IPC 성립까지이고, plugin(DVFS, PMIC, thermal 등)은 표에 자리만 있다.

| 구성 요소 | 위치 | 내용 |
|---|---|---|
| firmware | `subsys/esca/` | 자체 작성. 같은 source를 PHY layer(APM0)와 APP layer(ASM)용으로 두 번 빌드(`scripts/esca_fw_build.sh`). image는 vector table로 시작하고 SRAM의 0번지에 실린다 |
| firmware와 driver가 공유하는 구조체 | `modules/esca/include/soc/samsung/esca/fw_header/` | vendor header 3개(`framework_v3.h`, `ipc_defs.h`, `common.h`). firmware는 `CONFIG_ESCA_FW`로, kernel은 그대로 빌드. 두 쪽의 field 위치는 `subsys/esca/layout_check.h`가 빌드 때 대조 |
| boot storage | `tfa/plat/msoc/include/msoc_boot0.h` | slot `esca_phy0`(128 KiB), `esca_app`(36 KiB). Exynos850의 `dram_train` 자리. 서명 형식은 다른 slot과 같다 |
| EPBL | `tfa/plat/msoc/msoc_epbl.c` | BL2가 돌아온 뒤 slot을 DRAM에 읽어 검증 → core를 reset에 두고 SRAM을 지운 뒤 image 복사 → PMU로 reset 해제 → firmware의 첫 log가 보일 때까지 대기(2초 넘으면 부팅 중단) |
| device tree | `machine/hw/arm/msoc.c` | `esca_phy0_layer`, `esca_app_layer` node(`s5e9965-esca.dtsi` 기준): SRAM, `initdata-base`, mailbox interrupt, PHY는 RTC tick과 `timer`, `log` |
| kernel driver | `modules/esca/` → `exynos-esca.ko` | vendor의 `esca_drv.c`, `esca_ipc_v3.c`, `esca_dbg.c`, `esca_plg.c`. vendor 전용 의존은 `msoc_compat.c`와 대체 header. 부팅 때 자동 적재(`AUTOLOAD=1`) |
| 시험 | `scripts/subsys_test.sh esca`, `scripts/ko_test.sh msoc_esca_test` | 앞의 것은 시험 머신에서 qtest가 driver와 같은 순서로 요청(53항목, 속도 단계 시험 4항목 포함). 뒤의 것은 기기에서 driver의 공개 함수로 요청 |

**console.** `EPBL: BL2 returned …` 뒤에 `SB: esca_phy0: signature OK …` → `EPBL: esca_phy0: firmware 'msoc-esca-v3 1.0 phy0' is running` → `esca_app`의 같은 두 줄이 나오고, 이어서 나머지 slot의 `SB:` 줄이 나온다.

**SRAM 배치.**

| | APM0 (PHY) | ASM (APP) | 근거 |
|---|---|---|---|
| SRAM 크기 | 0x57000 | 0x8000 | 2600 device tree |
| code와 firmware만 쓰는 data | 0 ~ 0x6FFF | 0 ~ 0x3FFF | 모델이 정함(PHY는 device tree의 dump node가 0x7000부터) |
| AP와 공유하는 data | 0x7000부터 | 0x4000부터 | 같음. driver는 이 범위 밖을 가리키는 pointer를 오류로 본다 |
| `struct esca_framework` | 0xE300 | 0x7D00 | 2600 device tree(`initdata-base`) |
| fvmap 자리 | 0x48A00 | — | 2600 device tree. 지금은 비어 있다 |

**IPC 한 번의 순서**(driver의 `esca_ipc_v3.c`와 firmware의 `ipc.c`).

1. AP: mailbox의 공유 register에 4 word를 쓰고 channel의 interrupt를 올린다(`INTGR1`).
2. firmware(mailbox interrupt): SRAM의 응답 객체(`struct ipc_resp`)에 요청을 옮기고, 반대 방향 register에 객체 주소와 `IRQ_RESPONDED`(`0x2AFE2AFE`)를 쓴다. AP는 이것을 10 µs 간격으로 기다린다.
3. firmware(PendSV): channel이 속한 plugin의 handler를 부르고 답을 응답 객체에 쓴다.
4. channel 종류에 따라:
   - 동기: `slave_responded`에 `0xE2CAE2CA`. `IPCF_IRQ`가 있으면 channel의 interrupt도 올린다(`INTGR0`).
   - queue(`IPCF_ASYNC`): 응답 객체를 channel의 queue에 넣고 interrupt. AP는 interrupt handler에서 queue를 비우고 callback을 부른다. queue는 양쪽이 `struct mplock`(둘 사이의 lock)으로 나눠 쓴다.
5. AP: 답을 읽고 `master_received`에 `0xA9A9A9A9`. firmware는 그 객체를 다시 쓴다.

channel 번호가 실제 channel 수 이상이면(FRAMEWORK 등 16번부터) 번호를 첫 word의 bit 20:16에 넣어 channel 0으로 보낸다.

**2600에서 가져온 것과 모델이 정한 것.**

| 2600 source에서 | 모델이 정함 |
|---|---|
| 구조체, handshake 값, plugin id, channel 번호, `initdata-base`, SRAM 크기, FRAMEWORK 명령의 bit(TEST 23, STOP 22, STOP_WDT 27) | 각 channel의 종류(동기 / interrupt 동기 / queue), 번호별 plugin 대응, queue 길이(8), 응답 객체 수(48) |
| mailbox register 배치(`INTGR` ~ `ISSR`) | 공유 register의 방향별 위치(AP로 `+0x100`, AP에서 `+0x110`), mailbox 주소 |
| 응답 시간 제한 = firmware의 `dl_warn_us` × 2 | 그 값 250 ms(제한 500 ms). core가 host thread라 host가 바쁘면 늦을 수 있어 넉넉히 둠 |
| | TEST 응답의 word 2(요청 번호), word 3(RTC tick), 시험용 알림 요청(`TEST_NOTIFY`), 없는 plugin에 대한 답(`ERR_NOPLUGIN`) |
| | STOP_WDT: watchdog 모델이 없어 PMU로 system reset을 요청 |

**vendor driver에서 바꾼 것.**

- `esca_plg.c`에서 FLEXPMU plugin에 clock 요청을 넘기는 함수 4개를 뺐다(firmware에 그 plugin이 없다).
- IPC timeout 뒤의 watchdog reset(`dbg_snapshot_expire_watchdog_with_msg`)은 `panic`이다.
- reboot 때 firmware를 멈추는 hook(`exynos_reboot_register_esca_ops`)은 reboot notifier에서 부른다. kernel이 두 layer에 STOP을 보낸 뒤 reset한다.
- 가져오지 않은 것: `esca_mfd_spmi.c`(PMIC), `esca_s2d.c`, `plugins/`.

**모델에서 고친 것.** core의 reset을 풀 때 그 core의 NVIC도 reset한다(QEMU는 NVIC를 머신 reset 때만 reset한다. 멈춘 firmware를 다시 올리면 PendSV가 active로 남아 요청을 처리하지 못했다). system reset 때 M core를 멈춘다(QEMU는 board가 요청하지 않으면 M-profile CPU를 머신과 함께 reset하지 않는다).

**알아 둘 한계.** M core가 lockup에 빠지면(예: vector가 모두 0인 image) QEMU가 `cpu_abort`로 끝난다. 실제 SoC에서는 그 core만 멈춘다.

### 속도 단계: sub-system core는 512 MHz — 2026-12-20

**구성.** core마다 속도 단계를 줄 수 있다. 단계 n의 core는 최고 속도의 1 / 2^n로 돈다. 최고 속도(host가 내는 속도)를 4 GHz라고 부르고, 단계의 이름은 아래와 같다. always-on sub-system의 core는 단계 3(512 MHz)에 고정했다. AP의 core는 단계 0 그대로다. 단계를 바꾸는 CMU와 DVFS는 아직 없다.

| 단계 n | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
|---|---|---|---|---|---|---|---|---|
| 이름 | 4 GHz | 2 GHz | 1 GHz | 512 MHz | 256 MHz | 128 MHz | 64 MHz | 32 MHz |

| 구성 요소 | 위치 | 내용 |
|---|---|---|
| QEMU patch | `patches/qemu/0012-*.patch` | CPU마다 `speed_shift`. `cpu_set_speed_shift()`로 정한다. multi-thread TCG에서만 동작 |
| sub-system | `machine/hw/arm/msoc_subsys.c` | 속성 `speed-shift`. core의 clock(SysTick의 기준)도 단계의 이름대로 512 MHz |
| 머신 option | `-machine msoc,subsys-speed-shift=n` | sub-system core의 단계(기본 3). 시험 머신에도 같은 option |
| 시험 | `scripts/subsys_test.sh esca` | firmware가 같은 loop를 단계 0, 1, 3과 기본값에서 돌려 걸린 시간을 비교 |

**방식.** core의 thread가 실행 구간마다 쓴 host CPU 시간을 재고, 그 (2^n − 1)배를 "돌지 않아야 하는 시간"으로 쌓는다. core가 쉬는 시간은 그대로 갚은 것으로 치고, 남은 것이 100 µs를 넘으면 다음 구간 전에 thread를 재운다. 돌고 있는 core는 main loop의 timer가 500 µs마다 thread로 불러들여 한 구간이 길어지지 않게 한다. 쉬는 core에는 비용이 없고, 단계 0인 core는 전과 같은 경로로 돈다.

**측정**(시험 머신, firmware의 busy loop를 firmware가 읽은 RTC tick으로).

| 단계 | 걸린 시간의 배율 |
|---|---|
| 1 (2 GHz) | 2.1 |
| 3 (512 MHz) | 6.4 ~ 7.6 |

기기(VM 구성)에서는 sanity가 통과하고, `scripts/ko_test.sh msoc_esca_test`의 loopback 1,000회 평균이 0.15 ms에서 0.5 ~ 0.8 ms가 됐다(최대 5.5 ms, timeout 0). 요청을 이어서 보내 core가 바쁜 상태가 되기 때문이다. 부팅 동안 sub-system core의 thread는 CPU 시간을 쓰지 않아(0초) 부팅 시간에는 개입하지 않는다.

**한계.**

- 명령어를 세지 않는다. 배율은 2^n 근처이고 정확하지 않다. guest 시간은 host 시간이므로 "같은 시간에 하는 일의 양"이 줄어드는 것이다.
- 100 µs보다 짧은 일(IPC 요청 하나의 처리)은 쉬던 core에서 바로 끝난다. 요청이 이어져 core가 바쁠 때 늦어진다.
- 한 구간(최대 500 µs)은 최고 속도로 돌고 그 뒤에 쉰다. 그보다 짧은 시간 단위에서는 속도가 고르지 않다.
- single-thread TCG(icount 포함)에서는 동작하지 않는다.

**같이 고친 것.** firmware가 STOP 요청에 답한 뒤에 interrupt를 꺼서, 답 직후에 온 요청을 받는 경우가 있었다. 최고 속도에서는 그 틈이 짧아 시험에 걸리지 않았고 단계 3에서 드러났다. 답하기 전에 끈다(`subsys/esca/ipc.c`).

### UFS: 부팅, RPMB, FMP — 2026-12-22, HW-wrapped key 2026-12-23

**구성.** 저장 장치를 virtio-blk에서 MSOC의 UFS로 바꿨다. iROM이 UFS의 boot unit에서 첫 이미지를 읽는 것부터 Android의 disk 셋, Trusty의 RPMB, `/data`의 암호화까지 모두 UFS controller를 지난다. 계획과 결정은 `reports/ufs_plan.md`.

```
iROM, EPBL (EL3)          LK (EL1)              GKI: ufs-exynos (EL2)            Trusty storage
  boot unit A / B           LU0 (boot, AVB)       sda, sdb, sdc    /data = f2fs + FMP   └ storageproxyd, /dev/sg1
        └───────────────────────┴──────────────────────┴───────────────────────────────────┘
                     BLK_UFS 0x3800_0000: 표준 HCI + MSOC register + FMP
```

| 구성 요소 | 위치 | 내용 |
|---|---|---|
| 표준 controller와 장치 | QEMU `hw/ufs`, `patches/qemu/0013` ~ `0018` | upstream v11.2.0의 것에 boot unit, MSOC용 hook, RPMB(`ufs-rpmb`), inline encryption(`crypto.c`)을 더함 |
| MSOC 부분 | `machine/hw/arm/msoc_ufs.c` | HCI vendor register, UniPro, PHY의 lock bit, FMP, `SYSREG_UFS`, controller의 DMA 속성(`D_TZPC_UFS`) |
| iROM, EPBL | `tfa/plat/msoc/msoc_ufs.c` | TF-A의 UFS driver 앞의 초기화와 boot unit 읽기. 어느 storage에서 읽을지는 PMU의 `OM_STAT`로 정함 |
| EL3_Monitor | `tfa/plat/msoc/msoc_sip_svc.c` | driver가 요청하는 FMP mode 설정(`SMC_CMD_FMP`), wrapping key가 있는지 답함(`SMC_CMD_FMP_KW_SYSREG`) |
| FMP TA | `trusty/app/fmp/` (Trusty) | 부팅마다 wrapping key를 만들어 FMP에 쓰고, `/data`의 wrapped key를 만들고 준비함. key 처리는 `fmp_kw.c`, Trusty 호출은 `main.c`와 `fmp_crypto.c` |
| LK | `bootloader/dev/ufs/` | polling driver. unit마다 `bio` 장치(`ufs0`, `ufs1`) |
| kernel | `modules/ufs_exynos/` → `ufs-exynos-core.ko` | Galaxy S26 source의 host driver, CAL, FMP. first-stage init이 적재. `sg.ko`는 RPMB용 |
| | `modules/fmp_kw/` → `fmp_kw.ko` | FMP TA의 client. UFS driver에 key 처리 함수 넷을 등록 |
| Android | `android/odm-trusty/`, `scripts/trusty_hals_build.sh`, `scripts/fstab_ufs.sh` | sdcard 줄과 `wrappedkey`를 넣은 fstab(`fstab.msoc.ufs`), RPMB 장치 선택, SELinux 규칙 |
| host | `scripts/qemu-wrap/`, `scripts/disk_sector_size.py` | `STORAGE_SELECT=ufs`, `BOOT_STORAGE_SELECT=ufs`가 기본. UFS는 sector가 4096 byte라 overlay 안의 GPT를 4K 기준으로 다시 씀 |

**unit.**

| unit | 내용 | host 파일 |
|---|---|---|
| LU0, LU1, LU2 | OS disk, persistent disk, sdcard | Cuttlefish의 overlay 셋 |
| LU4, LU5 | boot unit A, B(읽기 전용) | `build/msoc/boot0.img` |
| RPMB | 16 MiB. key, write counter, data | `<instance>/msoc_rpmb/ufs_rpmb.img` |

**부팅.** iROM이 link를 올리고(HS gear 5, 2 lane) boot unit에서 `fwbl1`, `epbl`을 읽는다. EPBL은 그 link를 이어받아 나머지 slot을 읽는다. slot의 배치와 서명은 flash와 같다. controller는 reset 뒤 secure 상태라서 DMA가 secure 내부 RAM에 닿고, 그동안 non-secure 쪽에서는 register에 접근할 수 없다. EPBL이 controller를 멈춘 뒤 `D_TZPC_UFS`의 bit를 1(non-secure)로 바꿔 넘긴다.

**RPMB.** Trusty의 storage app이 만든 frame을 `storageproxyd`가 `SECURITY PROTOCOL IN/OUT` 명령으로 RPMB unit에 보낸다. 장치는 HMAC-SHA-256과 write counter를 확인하고, key는 한 번만 쓸 수 있다. kernel의 SG_IO 허용 목록에 이 명령이 없어 `storageproxyd`에 `CAP_SYS_RAWIO`를 준다. Trusty 빌드는 virtio 구성과 같은 것을 쓴다(`STORAGE_RPMB_PROTOCOL := UFS`).

**FMP(표준 이름 ICE).** controller가 disk로 가는 data를 AES-256-XTS로 암호화하고 오는 data를 푼다. data unit은 4096 byte, key slot은 32개다.

`/data`의 key는 Android 17의 HW-wrapped key(fstab의 `wrappedkey`)다. 평문 key는 FMP TA와 FMP 안에만 있고, kernel은 암호화된 key(blob)만 다룬다. 설계와 검토는 `reports/fmp_wrapped_key_plan.md`.

```
vold ─ ioctl(generate, prepare) ─ blk-crypto ─ ufs-exynos ─ fmp_kw.ko ── TIPC ── FMP TA
                                                   │ blob의 앞 80 byte              │ wrapping key, IV (부팅마다 새로)
                                                   ▼                               ▼
                                          FMP: unwrap ─ key slot ◀──── 0x38021000 (쓰기 전용, secure만)
```

| blob | 크기 | 내용 | 유효 기간 |
|---|---|---|---|
| 저장용 | 64 byte | class key. TA가 device key에서 유도한 key로 암호화(AES-256-GCM). vold가 KeyMint key로 한 번 더 암호화해 `/metadata`와 `/data/misc/vold`에 보관 | 계속 |
| 부팅용 | 128 byte | XTS key(FMP가 풂)와 software secret(TA만 풂). AES-256-GCM-SIV | 그 부팅 |

1. TA가 시작하면서 wrapping key를 만들어 FMP에 쓴다. LK보다 먼저다.
2. driver가 `SMC_CMD_FMP`로 mode 0(HW-wrapped)을 고르고 wrapping key가 있는지 확인한다.
3. vold가 저장용 blob을 부팅용으로 바꿔 받아(`PREPARE`) dm-default-key(metadata)와 fscrypt(파일)에 넘긴다. fscrypt는 software secret을 TA에 요청해 key의 이름과 파일 이름 key를 만든다.
4. f2fs와 dm-default-key가 request에 blob과 data unit number(DUN)를 붙인다. driver가 blob을 FMP에 쓰면 FMP가 tag를 확인하고 푼 key를 slot에 넣는다. tag가 틀리거나 wrapping key가 없으면 거부하고, driver는 그 slot의 이전 key를 되돌린다.
5. 모델은 slot의 key로 data를 변환해 host 파일에 쓴다. guest memory의 원본은 그대로다. key가 없는 slot을 가리키면 `INVALID_CRYPTO_CONFIG`로 끝난다. controller가 reset되면 slot이 비고 kernel이 다시 넣는다. wrapping key는 system reset까지 남는다.

raw key(mode 1)는 비교용으로 남겼다: `MSOC_FMP_KEYS=raw scripts/ko_build.sh ufs_exynos` 뒤 `scripts/vendor_boot_build.sh`, `scripts/trusty_hals_build.sh`, 새 기기. key 방식이나 storage를 바꾸면 `/data`를 읽을 수 없어 기기를 새로 만들어야 한다.

FMP TA가 하는 일은 나중에 RoT sub-system으로 옮긴다. 그때 바뀌는 것은 `fmp_kw.c`가 도는 곳, `fmp_kw.ko`의 전송, wrapping key를 쓰는 경로, 저장용 key의 출처다.

**2600에서 가져온 것과 모델이 정한 것.**

| 2600 source, 표준에서 | 모델이 정함 |
|---|---|
| register 영역의 주소, SPI 829, driver가 쓰는 vendor register, FMP의 self-test와 `KEYVALID` | `D_TZPC_UFS`의 주소(Exynos850의 배치 규칙)와 bit 0의 뜻 |
| RPMB frame, crypto capability, key slot과 descriptor의 형식(JEDEC) | FMP mode register의 offset(`0xA000`), key slot 수(32) |
| wrapped key를 slot에 넣는 register(`SECUREKEY`, tag, 제어, 결과)와 blob의 배치 | wrapping key register(`0x38021000`), wrapping 알고리즘(AES-256-GCM-SIV) |
| SMC 번호와 인자 | PHY는 lock bit만. eye monitor, gear별 특성은 없음 |

**시험.** 기기 없이: `scripts/ufs_test.sh`(읽기와 쓰기, 동시 접근, hibernate, RPMB, 암호화. 암호화한 disk 이미지는 host에서 Python `cryptography`로 풀어 비교), `tests/fmp/fmp_regs_test.py`(wrapped key register), QEMU의 `ufs-test`(qtest), `scripts/msoc_tamper_test.sh`(boot unit 변조, `BOOT_STORAGE=flash`로 flash도). 기기에서: `scripts/regress.sh`, `tests/fmp/fmp_kw_device_test.py`(kernel의 key ioctl부터 FMP까지, host 구현과 비교), VTS `vts_kernel_encryption_test`.

**한계.**

- queue는 single doorbell 하나다. MCQ는 다음 단계다.
- 파일 이름의 암호화는 kernel이 한다. 그 key(software secret에서 유도)는 kernel memory에 있다. AOSP의 표준 동작이다.
- FMP TA가 같은 부팅에서 다시 시작하면 새 key를 준비하지 못한다(이미 slot에 든 key는 계속 쓴다). 전원 차단 뒤 wrapping key를 되살리는 기능은 없다.
- boot unit 선택(`bBootLunEn`)은 저장하지 않는다. QEMU가 다시 뜨면 A다.
- `D_TZPC_UFS`는 UFS 하나의 bit다. 세 가지 security domain은 정의가 정해지면 같은 자리에 넣는다.

### Bus error: external abort와 SError — 2026-12-25

**구성.** 아무것도 없는 주소에 접근하면 bus가 error 응답을 준다. QEMU는 A-profile CPU에서 이것을 모두 동기 external abort로 보고한다. `msoc`의 AP core는 SoC의 core처럼 보고한다(QEMU patch `0020`, 머신 옵션 `async-abort`, 기본 on).

| 접근 | 보고 |
|---|---|
| store (memory 종류와 무관) | 명령은 끝나고 SError가 pending. 쓴 값은 버려짐 |
| Device, Non-cacheable, Write-Through memory의 load | 같음. 읽은 값은 bus가 준 값(빈 주소는 0) |
| Write-Back Normal memory의 load, translation table walk, 명령 fetch | 그 명령에서 동기 abort |

- device register는 Device memory로 mapping하므로 register의 load와 store는 모두 SError다. MMU가 꺼져 있을 때의 data 접근도 Device memory다.
- SError는 `SCR_EL3.EA`, `HCR_EL2.AMO`·`TGE`가 정한 EL로 간다. `PSTATE.A`는 그 EL에서만 막고, 더 높은 EL로 가는 것은 막지 못한다. EL3에서는 `SCR_EL3.EA`가 1일 때만 받는다.
- `ESR_ELx`는 `0xbe000011`이다(EC `0x2f`, DFSC `0x11`, AET uncontainable). 주소는 남지 않는다.
- pending인 동안 `ISR_EL1.A`가 1이다. mask된 곳에서 `ESB`를 실행하면 `DISR_EL1`(`0x80000011`)로 옮겨지고 pending이 풀린다.
- Linux는 이 SError를 받으면 panic한다(`SError Interrupt on CPU0, code 0x00000000be000011`, `Kernel panic - not syncing: Asynchronous SError Interrupt`). 동기 abort는 `Internal error: synchronous external abort`다.

**빈 SFR 주소** (2026-12-26). SFR 영역(`0x1000_0000` ~ `0x3FFF_FFFF`, `0x6000_0000` ~ `0x6FFF_FFFF`)에서 모델이 없는 주소는 decode error로 응답한다. 전에는 0을 읽고 쓰기를 버렸다.

| master | 결과 |
|---|---|
| AP | 위 표와 같음(register 접근이므로 SError) |
| sub-system core (Cortex-M, window를 거친 접근) | 그 명령에서 BusFault. `CFSR` `0x8200`(`PRECISERR`, `BFARVALID`), `BFAR`는 core가 쓴 주소 |

- 접근은 QEMU의 `-d unimp`에 주소, 크기, secure 여부와 함께 남는다. ITMON 모델이 생기면 기록할 자리도 여기다.
- 머신 옵션 `empty-sfr=zero`는 전처럼 0을 읽게 한다. 모델이 없는 block을 건드리는 software를 처음 올릴 때 쓴다. 기본은 `error`.
- 지금 software 중 빈 SFR 주소를 건드리는 것은 없다: firmware부터 kernel의 init까지 `-d unimp` 기록 0건(UFS 부팅과 flash 부팅).
- `ufs=off`일 때의 BLK_UFS 자리는 그대로 0을 읽는다. EL3_Monitor가 block이 있는지 읽어서 확인한다.

**근거.**

| 출처 | 내용 |
|---|---|
| Arm Cortex-A720 TRM(102530, issue 04) "External aborts" | 동기: table walk, Inner·Outer Write-Back Normal memory의 load. 비동기: store 전부, 그 밖의 load, atomic 명령. Exynos 2600의 core(C1 계열)의 TRM은 읽지 못해 같은 계열의 이 규칙을 따름 |
| Arm system register 정의(2026-03 release) | `ESR_ELx`의 SError syndrome, `ISR_EL1.A`, `DISR_EL1`, `SCR_EL3.EA`, `HCR_EL2.AMO` |
| Galaxy S26 kernel source | 정책에 `el1_serror`가 따로 있음. CPU 오류 기록의 `SERR 0x12`를 "Error response from slave"로 해석(`debug-snapshot-utils.c`). bus의 기록은 ITMON driver가 panic 때도 출력 |
| 사용자 확인 (2026-12-25) | bus error는 external abort로 간다. sub-system 쪽 오류로 bus가 멈추면 별도 logic이 bus를 풀고 interrupt로 처리한다 |

**모델에 없는 것.**

- 함께 뜨는 ITMON interrupt와 그 기록(어느 master가 어느 주소에서). SError에는 주소가 없으므로 원인은 QEMU의 `-d int` log로만 보인다.
- 응답이 없는 slave의 timeout, sub-system core(M-profile)의 비동기 fault, CPU의 오류 기록(`ERR<n>STATUS`), `SCTLR_ELx.IESB`, `SCR_EL3.NMEA`.
- SoC에는 있고 모델에는 없는 block(CMU, GPIO, WDT 등)과 정말 빈 주소의 구분. 둘 다 decode error다. 있는 block 안의 쓰지 않는 offset은 block 모델이 정한다(대부분 0을 읽고 log에 남긴다).
- SError가 전달되는 때는 그 명령이 든 code block(QEMU의 실행 단위)의 끝이다. 실제 지연과는 다르다.

**시험.** sub-system core의 BusFault는 `scripts/subsys_test.sh`(probe firmware)가 본다. AP는 `scripts/serror_test.sh`(`tests/serror`, boot ROM 자리에서 도는 시험, 기기 없이). EL3에서 store와 load, mask와 해제, `ESB`, MMU를 켠 뒤 memory 종류별 load, EL1에서 낸 SError가 EL1·EL2·EL3로 가는 경우까지 13경우. 빈 SFR 주소 5곳의 store와 load, 있는 block(chip ID)의 load. `async-abort=off`에서는 동기 abort 3경우, `empty-sfr=zero`에서는 SFR 영역에 오류가 없고 그 밖의 빈 주소는 그대로 오류. 이어서 GKI kernel을 직접 띄워 module(`modules/msoc_buserr_test`)이 빈 주소에 접근하게 하고 kernel의 반응을 본다: Device memory의 store와 load는 SError panic, Write-Back mapping의 load와 `async-abort=off`의 store는 동기 abort(4경우).

## 4. 호스트 환경에서 확인된 사실과 우회 (WSL2)

모두 2026-12-10에 확인했다.

- **호스트 도구 아키텍처**: arm64 타깃의 `cvd-host_package`는 arm64 호스트용이다. x86_64 호스트에서는 x86_64 타깃의 호스트 패키지를 함께 받아야 한다. 번들 QEMU는 `bin/x86_64-linux-gnu/qemu/` 아래에 있다.
- **그룹**: `kvm`, `cvdnetwork`, `render` 그룹이 셸에 반영되지 않으면 `cvd`가 호스트 설정 오류로 거부한다. `sg`를 중첩해 실행한다.
- **`libasound.so.2`**: 번들 QEMU가 요구한다. `cf/hostlibs/root/`에 풀어 둔 것을 wrapper가 `LD_LIBRARY_PATH`로 넘긴다.
- **vsock**: WSL2 커널에 `CONFIG_VHOST_VSOCK`이 없어 `/dev/vhost-vsock`이 없다(`CONFIG_VHOST_NET`, `CONFIG_TUN`은 있다).
  - wrapper가 `-device vhost-vsock-pci-non-transitional,guest-cid=3`을 `vhost-user-vsock-pci-non-transitional` + `vhost_device_vsock` 데몬으로 바꾼다.
  - 호스트 → 게스트 연결은 unix socket에 `CONNECT <port>\n`을 보내고 `OK ...\n`을 받는 방식이다.
  - 게스트 리셋 후 데몬이 패킷을 전달하지 못하고, QEMU의 vhost-user-vsock은 재연결 chardev로 초기화되지 않는다. 그래서 wrapper는 `-no-reboot`를 넣고 게스트 재부팅마다 QEMU와 데몬을 함께 새로 띄운다. Cuttlefish가 보는 프로세스(wrapper)는 계속 살아 있다.
  - 이 우회는 `/dev/vhost-vsock`이 있으면 적용되지 않는다. 커스텀 WSL2 커널을 쓰면 걷어낼 수 있다.
- **upstream LK의 블록 계층 버그**: `lib/bio`의 기본 read/write가 byte offset을 32비트 `divpow2()`에 넘겨 4GB 이후 영역을 잘못 읽는다(OS 디스크는 17.5GB, `vendor_boot`가 16GB 뒤에 있다). `patches/lk/0001-bio-keep-64-bit-offsets-in-default-read-write.patch`로 고쳤다.
- **upstream LK의 단일 CPU arm64 `arch_spin_trylock()`** (2026-12-12): `WITH_SMP=0`일 때 lock 값을 쓰지 않고 성공을 돌려준다. wait queue의 timeout handler는 `timer_trylock_or_cancel()`로 `thread_lock`을 잡은 뒤 `spin_lock_held()`를 assert하므로, timeout으로 끝나는 대기(`event_wait_timeout()` 등)가 있으면 panic한다. 이 프로젝트의 LK는 단일 CPU 빌드다. 다른 architecture의 구현과 같게 고쳤다(`patches/lk/0008-arm64-take-the-lock-in-the-uniprocessor-spin_trylock.patch`). 기기에서는 fastboot 주소를 bootconfig에서 받아 timeout 대기가 없었고, 디스크 없이 단독 실행하면 fastboot의 DHCP 대기 10초 뒤에 나타난다(`plan.md` 4절). upstream은 `700da55`(2026-11-30)에서 arm, x86, m68k, mips의 같은 문제를 고치고 `kernel/test/spinlock_tests.c`를 넣었는데 arm64가 빠졌고, 같은 날 `49e9859`가 timeout handler에 `timer_trylock_or_cancel()`을 넣으면서 드러났다. patch는 그 commit의 hunk와 같은 세 줄이다. upstream master는 2026-12-12 현재 고정한 revision(`40e76e4`)과 같아 arm64 수정이 없다. upstream만으로도 재현된다: `qemu-virt-arm64-nosmp-test`에서 `ut spinlock_tests`가 실패하고 `ut all`이 같은 assert로 멈추며, patch를 적용하면 68개 case가 모두 통과한다(`logs/193_lk_upstream_nosmp_ut.log`).
- **sensors 채널** (2026-12-11): 호스트 `sensors_simulator`는 게스트 HAL이 한 번 붙은 뒤로 데이터 채널에 2초마다 값을 쓴다. 게스트가 재부팅하면 새 HAL이 포트를 열 때 데이터가 이미 밀려 있어 메시지 경계가 어긋나고, HAL이 멈춰 `boot_completed`에 도달하지 못하는 경우가 있다. wrapper가 `scripts/sensors_gate.py`를 이 채널 사이에 두고, QEMU 실행마다 게스트 HAL이 control 채널에 나타난 뒤 5초가 지나야 데이터를 넘긴다(메시지 단위). `config.sh`의 `SENSORS_GATE=0`으로 끌 수 있다. 적용 후 smoke test가 2회 연속 통과했다(`plan.md` 4절 "S3e"의 알아 둘 것 3번).
- **이 우회가 S3에 주는 영향**: 게스트 리셋이 "QEMU 프로세스 재시작"으로 바뀌어 있다. 리셋 동작을 직접 다루는 작업(리셋 벡터 ROM, warm reset 시 레지스터 유지 등)을 할 때는 이 점을 감안하거나 vsock 장치를 빼고 시험해야 한다.

## 5. 동작 시간과 측정 도구 (2026-12-13)

reset에서 Android 홈 화면까지의 시간을 구간별로 재고 줄였다. 기능은 바꾸지 않았다(단계, 서명 형식, 기기 구성, guest가 보는 CPU와 장치는 그대로다).

### 구간별 시간

host가 한가할 때(다른 작업이 CPU 1개 미만) 잰 값이다. 기기는 `adb reboot`부터, firmware는 단독 실행으로 쟀다. 이 표는 14:35까지의 측정이고 vCPU는 4개다. 그 뒤에 vCPU를 8개로 올리고 patch `0009`, `0010`을 넣었다: 아래 "CPU 수와 모든 CPU에 대한 flush".

| 구간 | 전 | 후 | 비율 | 기록 |
|---|---|---|---|---|
| firmware: 첫 출력 → `LK starts` (단독 실행 5회의 중앙값) | 3.55초 | 0.50초 | 1/7 | `logs/261_opt_fw_time.log` |
| 기기: reboot 명령 → `sys.boot_completed=1` | 268.6초 | 135.6 ~ 153.7초 (4회) | 1/1.7 ~ 1/2.0 | 전: `logs/254`. 후: `logs/247`, `260`, `265`, `266` |
| 기기: reboot 명령 → launcher가 focus를 가짐 | 413.6초 | 233.7 ~ 266.2초 | 1/1.6 ~ 1/1.8 | 같은 기록 |
| QEMU vCPU thread의 CPU 시간 (`sys.boot_completed`까지) | 750.9초 | 371.3 ~ 417.6초 | 1/1.8 ~ 1/2.0 | 같은 기록 |
| TIPC 왕복 (`scripts/ko_test.sh trusty`, 50회 평균) | 25.3 ~ 28.0 ms | 19.8 ms | | `logs/215`, `logs/226`, `logs/259` |
| smoke test 전체 (`scripts/s1_smoke.sh`) | 263초 | 166초 | 1/1.6 | `logs/225`, `logs/267` |

기기 구간을 변경별로 나누면 다음과 같다(`sys.boot_completed`까지 / launcher까지 / vCPU CPU 시간).

| 구성 | 시간 | 기록 |
|---|---|---|
| guest RAM이 파일, QEMU는 고치기 전 | 268.6초 / 413.6초 / 750.9초 | `logs/254_opt_reboot_original_qemu_file_ram.log` |
| guest RAM이 memfd, QEMU는 고치기 전 | 172.5초 / 319.4초 / 499.0초 | `logs/248_opt_reboot_qemu_original_memfd.log` |
| guest RAM이 memfd, QEMU patch `0003` ~ `0008` | 143.1초 / 259.2초 / 390.5초 | `logs/247_opt_reboot_qemu_opt2.log` |
| 같은 구성, 다른 작업이 가장 적었던 실행 | 135.6초 / 233.7초 / 371.3초 | `logs/266_opt_reboot_final_no_profiler.log` |

firmware 구간은 기기에서 0.4 ~ 0.5초다(첫 출력 → `LK starts`). 전체 시간의 거의 전부가 Android 구간이고, 이 구간은 TCG가 CPU를 다 쓰는 구간이라 동작을 유지하는 범위에서는 1/10이 되지 않는다(아래 "남은 시간").

### firmware

고치기 전에는 서명 검증 한 번이 약 0.3초였고(9번), 12.4 MiB인 `tzsw` hash에 0.3초가 더 들었다. guest 명령 수로는 EPBL이 90 %였고 그 안에서 SHA-512 block 함수, `memcpy`, `memset`이 대부분이었다(TF-A libc의 byte 단위 `memcpy`가 Mbed TLS의 SHA code에서 8바이트씩 200만 번 불렸다).

| 변경 | 파일 |
|---|---|
| SHA-384: 80 round를 펼치고 입력을 word로 읽는다. one-shot 함수 하나 | `tfa/plat/msoc/msoc_sha384.c` |
| ECDSA P-384 검증: 64비트 limb 6개, Montgomery 곱셈, complete addition formula(Renes-Costello-Batina), 4비트 window의 `u1*G + u2*Q` | `tfa/plat/msoc/msoc_p384.c` |
| `memcpy`: 정렬이 같으면 32바이트, 8바이트 단위로 복사 | `tfa/plat/msoc/msoc_memcpy.c` |
| Mbed TLS는 옵션으로(`MSOC_P384_IMPL=mbedtls`): `MBEDTLS_HAVE_ASM`, NIST 최적화, window 5, zeroize 생략을 켰다. 이 옵션으로는 0.64초 | `include/msoc_mbedtls_config.h`, `msoc_mbedtls_crypto.c`, `platform.mk` |

이미지 크기: EPBL 52,076 → 47,964바이트(slot 한도 77,296), `rom.bin` 46,584 → 38,136바이트. Mbed TLS 옵션의 EPBL은 72,556바이트다.

남은 0.5초의 내역(단독 실행): iROM 0.03초(검증 2번), EPBL 0.15초(검증 7번과 `tzsw` hash 0.09초), Hafnium 시작 → Trusty 시작 0.17초, Trusty 시작 → LK 시작 0.17초. 뒤의 둘은 guest 명령이 적고, QEMU가 code를 처음 번역하는 시간과 Hafnium·Trusty가 mapping마다 내는 broadcast TLBI(약 4천 번, 잠든 CPU 3개를 매번 깨운다)가 대부분이다.

검증 code의 시험: `scripts/fw_crypto_test.py`가 `msoc_sha384.c`, `msoc_p384.c`를 host용으로 빌드해(`tests/fw_crypto/driver.c`) hashlib, OpenSSL(python `cryptography`)과 비교한다. SHA-384는 FIPS 예 3개와 길이·정렬 수백 가지, ECDSA는 임의 key의 서명 수백 개와 값을 바꾼 입력·형식이 틀린 입력, Wycheproof의 `ecdsa_secp384r1_sha384_p1363_test.json` 280건(`scripts/src_fetch.sh wycheproof`)이다. `--backend mbedtls`는 같은 시험을 Mbed TLS 쪽에 한다(`logs/262_opt_fw_crypto_test.log`).

### guest RAM

Cuttlefish는 guest RAM을 instance 디렉터리의 4 GiB 파일로 준다(`memory-backend-file`, `share=on`, `prealloc=on`. vhost-user 장치가 공유 memory를 요구한다). ext4 위의 파일이라 host가 guest RAM을 계속 디스크에 쓰고(부팅 중 초당 수십 MiB), QEMU를 시작할 때마다 파일 전체를 먼저 건드린다. wrapper가 이 인자를 `memory-backend-memfd,size=…,share=on`으로 바꾼다(`QEMU_RAM=memfd`, 기본). 공유는 그대로이고 디스크에 쓰이지 않는다. `QEMU_RAM=file`은 Cuttlefish의 인자를 그대로 둔다.

### QEMU

Android 부팅 중 QEMU vCPU thread의 CPU 시간을 표본으로 보면(`scripts/qprof`) guest code를 실행하는 시간은 20 %쯤이고 나머지는 QEMU의 C code다. 고치기 전의 분포(재부팅 한 번, `sys.boot_completed`까지. `logs/233_opt_reboot_fw_memfd.profile.txt`):

| 몫 | 내용 |
|---|---|
| 17 % | soft TLB miss 처리(`tlb_fill_align`). 대부분 page table walk |
| 18 % | 간접 분기의 block 찾기(`helper_lookup_tb_ptr`). 그중 12 %는 jump cache에 없어서 hash table을 찾는 경로 |
| 7 % | pointer authentication helper |
| 6.5 % | `float32` min/max(guest 안 SwiftShader의 vector `FMAXNM`/`FMINNM`) |
| 9 % | vCPU thread의 바깥 loop(BQL, 다른 CPU가 맡긴 일, kick) |
| 4 % | block 번역(재부팅마다 QEMU가 새로 뜨므로 전부 다시 번역한다) |

TLB와 jump cache가 계속 비워지는 것이 앞의 두 줄의 원인이었다. 임시 counter로 센 값(재부팅 한 번, launcher까지):

- TLB에 entry를 넣은 횟수 4.2억, jump cache miss 7.5억(`logs/234_opt_reboot_qemu_asid.counters.txt`. 뒤의 값은 `logs/236` ~ `240` 끝의 `msoc` 줄).
- `SCTLR_EL1` 쓰기 중 key enable과 `TCF0`만 바뀐 것이 23만 번이고, QEMU는 그때마다 모든 TLB를 비웠다(`0005`).
- ASID 변경 110만 번(`CONFIG_ARM64_SW_TTBR0_PAN` 때문에 address space 전환 한 번에 쓰기가 세 번이다). 그때마다 모든 TLB를 비웠다(`0004`).
- 주소 범위 TLBI가 index·CPU별로 1,315만 번이고 그중 994만 번이 index 전체 flush로 바뀌었다. pKVM의 stage 2 block 때문에 모든 entry가 1 GiB page의 일부로 표시돼 있어서, user page 하나의 TLBI가 kernel의 TLB까지 비웠다(`0003`, `0006`).

patch 뒤에는 TLB에 entry를 넣은 횟수가 2.0억(kernel mode index는 1.8억 → 0.25억), `tlb_fill_align`의 몫이 9 %다.

`0003`의 판단 방법: TLB마다, 마지막 전체 flush 뒤에 들어온 page 주소들의 AND와 OR을 둔다. 두 값이 같은 bit는 모든 entry가 같은 값을 갖는 bit다. flush 범위의 주소들이 공통으로 갖는 상위 bit 중 하나라도 그 값과 다르면 그 TLB에는 범위에 든 entry가 없다. user 주소의 TLBI는 kernel mode의 TLB를, kernel 주소의 TLBI는 user의 TLB를 이 검사 하나로 지나간다. ASID 변경은 "bit 55가 0인 주소 전부"를 범위로 준다.

### CPU 수와 모든 CPU에 대한 flush (2026-12-13 오후)

vCPU를 4개에서 8개로 올렸다(사용자 결정: 나빠지는 것이 없으면 진행). 그대로 올리면 더 느려졌고, QEMU가 모든 CPU에 대한 TLB flush를 처리하는 방식을 고친 뒤에 빨라졌다.

**CPU 수가 정해지는 곳.**

| 곳 | 값 |
|---|---|
| TF-A 플랫폼(`platform_def.h`의 `PLATFORM_CORE_COUNT`) | 32 (cluster 2개 × 16). 그대로 |
| Hafnium(`MAX_CPUS`), Trusty(`SMP_MAX_CPUS`), Trusty partition의 execution context | 32. 그대로 |
| Hafnium manifest의 `cpus` node (`trusty/project/msoc-hafnium/tos_fw_config.dts`, `secure/testsp/tos_fw_config.dts`) | 4 → 8. 머신의 CPU가 그보다 적으면 남는 node는 쓰이지 않는다 |
| 머신의 GICv3 redistributor 영역 | 1 MiB, CPU 8개분. 이 머신의 상한이 8인 이유다 |
| `scripts/tfa_build.sh`의 `MSOC_CPUS` | 기본 8 (1 ~ 8). `build/msoc/machine.conf`에 적힌다. `MSOC_SECURE_OS=trusty` 구성만 4가 기본이자 상한이다(그 Trusty image가 CPU 번호를 cluster당 4개로 매긴다. `plan.md` 4절) |
| `scripts/s1_launch.sh`(`cvd create --cpus`), `msoc_tamper_test.sh`, `lk_run_standalone.sh`, `fw_time.py` | `machine.conf`의 값 |
| `scripts/qemu-wrap/config.sh`의 `QEMU_SMP` | 비교 측정용. 값을 주면 다음 guest 재부팅부터 QEMU를 그 수로 띄운다(기기는 그대로). 평소에는 비워 둔다 |

**그대로 8개로 올렸을 때** (QEMU는 patch `0009`까지. 한 기기를 `QEMU_SMP`로 번갈아 재부팅, `logs/276` ~ `279`):

| CPU | `sys.boot_completed`까지 | launcher까지 | vCPU thread의 CPU 시간 (그중 system) |
|---|---|---|---|
| 8 | 223.1초, 211.8초 | 398.4초, 378.3초 | 837초 (94), 776초 (140) |
| 4 | 188.6초, 195.1초 | 361.7초, 365.3초 | 516초 (26), 539초 (25) |

CPU를 늘렸는데 더 오래 걸리고 host CPU는 50 % 더 썼다. system time이 4 ~ 5배인 것이 단서였다.

원인은 QEMU가 "모든 CPU에 대한 flush"(`tlb_flush_*_all_cpus_synced()`)를 처리하는 방식이다. Arm의 `TLBI ...IS` 명령이 여기로 오고, Linux는 mapping을 바꿀 때마다 이 형태를 쓴다(Android 부팅 한 번에 수십만 번. 앞의 counter로는 index·CPU별 범위 flush가 1,315만 번이었고, TLBI 한 번이 index 5개 × CPU 4개에 간다). upstream QEMU는 이때 (1) 다른 CPU마다 work queue에 일을 넣고 thread를 깨우고, (2) 요청한 CPU 자신의 flush는 "safe work"로 넣는다. 그러면 모든 CPU가 `cpu_exec()`를 빠져나와 BQL을 잡고 queue를 비우고, 요청한 CPU가 exclusive section에서 자기 flush를 마칠 때까지 `cpu_exec_start()`에서 기다린다. TLBI 한 번에 모든 CPU가 한 번씩 서고, 잠든 CPU는 그 일로 깨어난다. CPU가 늘면 TLBI를 내는 쪽과 서야 하는 쪽이 함께 늘어난다.

**patch `0009`.** 실행 중이 아니고, 해당 TLB에 마지막 flush 뒤로 넣은 것이 없는 CPU에는 일을 보내지 않는다(`CPUTLBCommon.dirty`). 비울 것이 없는 CPU다. 꺼져 있는 CPU가 여기에 든다: Hafnium과 Trusty는 boot CPU만 도는 동안 broadcast TLBI를 4천 번쯤 내는데, 그때마다 나머지 CPU thread가 깨어났다. firmware 구간(첫 출력 → `LK starts`, 단독 실행): 4 CPU 0.50초 → 0.38초, 8 CPU 0.71초 → 0.41초. 이 patch가 없으면 CPU를 늘린 만큼 firmware 구간이 길어진다.

**patch `0010`.** multi-threaded TCG에서, BQL 없이 helper를 실행 중인 CPU가 낸 flush는 다음처럼 처리한다.

1. 요청한 CPU는 자기 TLB를 그 자리에서 비운다(한 CPU용 flush와 같다).
2. 다른 CPU마다 요청 목록(`tlb.c.rq_list`, spin lock 하나)에 요청을 넣는다. 그 CPU가 실행 중이면 `icount_decr.u16.high`를 세워 TB chain에서 나오게 한다(kick과 같은 방법).
3. 실행 중이던 CPU가 요청을 처리했거나(`rq_done`이 요청 번호에 닿음) 실행을 멈출 때까지 기다린다. 기다리는 동안 자기에게 온 요청을 처리하므로 두 CPU가 동시에 요청해도 서로 막히지 않는다.

CPU는 TB를 실행하지 않는 자리에서 자기 요청을 처리한다: TB 사이(`cpu_handle_interrupt()`), `cpu_exec_start()` 직후, `cpu_exec_end()` 직후, `cpu_exec_step_atomic()`. `cpu_exec()`를 나가지 않고 BQL도 잡지 않는다. 실행 중이 아닌 CPU는 깨우지도 기다리지도 않는다. 다시 실행하기 전에 처리한다.

안전한 이유는 접근 순서다. 요청하는 쪽은 "요청을 넣는다 → full barrier → `cpu->running`을 읽는다", 받는 쪽은 "`cpu->running`을 쓴다 → full barrier(`cpu_exec_start()`, `cpu_exec_end()`) → 요청 목록을 본다" 순서다. 그래서 요청하는 쪽이 상대를 실행 중으로 보고 기다리거나, 상대가 TB를 실행하기 전에 요청을 보거나 둘 중 하나는 반드시 일어난다. guest가 보는 것은 전과 같다: TLBI가 끝난 뒤에는 어떤 CPU도 예전 translation을 쓰지 않는다.

그 밖의 처리: 오래 실행하지 않는 CPU에 요청이 64개 쌓이면 "그 TLB 전체를 비움" 하나로 바꾼다. 기다리는 CPU가 `cpu_exec()` 밖에서 필요해지면(`exit_request`. 상대가 `start_exclusive()`나 `run_on_cpu()`로 이 CPU를 기다리는 경우) 기다림을 예전처럼 exclusive section에 넘긴다. single-threaded TCG, icount, record/replay, BQL을 잡은 호출은 예전 경로 그대로다.

**결과.** 같은 기기를 `QEMU_SMP`로 번갈아 재부팅했다.

| QEMU | CPU | `sys.boot_completed`까지 | launcher까지 | vCPU CPU 시간 (system) | 기록 |
|---|---|---|---|---|---|
| `0010` 넣은 빌드, 연달아 재부팅 | 8 | 163.4초, 150.3초 | 271.6초, 277.0초 | 670초 (48), 589초 (31) | `logs/280`, `282` |
| | 4 | 159.3초, 169.4초 | 315.5초, 309.1초 | 452초 (12), 482초 (10) | `logs/281`, `283` |
| 최종 빌드, 기기가 idle이 된 뒤 재부팅 | 8 | 105.4초, 105.2초 | 179.5초, 187.1초 | 404초 (30), 405초 (25) | `logs/290`, `292` |
| | 4 | 117.6초, 127.3초 | 216.9초, 194.0초 | 330초 (6), 369초 (7) | `logs/291`, `293` |

- patch `0010`은 CPU 4개일 때도 줄인다(같은 날 연달아 잰 값: 188.6 ~ 195.1초 → 159.3 ~ 169.4초).
- 최종 구성에서 8개는 4개보다 `sys.boot_completed`까지 14 %, launcher까지 11 % 짧다(idle에서 시작한 두 쌍의 평균 105.3초 대 122.5초, 183.3초 대 205.5초).
- smoke test 전체 143초(`logs/286`. 4개였을 때 166초), TIPC 왕복 11.9 ms(`logs/287`. 같은 빌드를 4개로 띄우면 16.0 ms, `logs/289`).

**8개로 올린 비용.**

- host CPU를 더 쓴다. 부팅 동안 vCPU thread의 CPU 시간이 16 % 많다(404초 대 349초). guest가 한가할 때 QEMU가 쓰는 CPU는 1.04개 대 0.88개다(60초 평균, `logs/287`, `logs/289`).
- guest의 `MemAvailable`이 30 MiB쯤 적다(2,725 MiB 대 2,758 MiB).
- 이 laptop에서는 thread 8개가 함께 바쁘면 thread 하나의 속도가 떨어진다(고정 loop를 8개 동시에 돌리면 하나만 돌릴 때의 1.6배가 걸렸다). 다른 작업이 CPU를 많이 쓰는 동안에는 8개의 이득이 줄 수 있다. 4개로 되돌리려면 `MSOC_CPUS=4 scripts/tfa_build.sh msoc` 후 기기를 새로 만든다.

**측정에서 확인한 것.** 이날 오후 host의 속도가 눈에 보이는 부하 없이 30 %쯤 오르내렸다. 같은 구성(4 CPU, patch `0008`까지)이 14시대에는 135.6 ~ 153.7초, 15시 반에는 190.5초였다(`logs/266`, `logs/270`). 부팅처럼 몇 분 동안 여러 core를 쓰는 일을 연달아 하면 느려지고, 10분쯤 쉬면 돌아온다(`logs/288`: 쉰 직후의 4 CPU 재부팅 114.3초). 그래서 구성 둘을 비교할 때는 (1) 같은 기기에서 번갈아 재부팅하고, (2) 매번 기기가 idle이 된 뒤에 시작한다. `scripts/boot_timeline.py`는 재부팅 전후에 고정 loop의 시간을 재서 적는다("host speed check"). 서로 다른 시간대에 잰 절대값끼리는 비교하지 않는다.

### 2026-12-17의 값

재부팅에서 `sys.boot_completed`까지(`logs/357_boot_time_and_tcg_multiply.log`, `logs/358_qemu_11.1.4.log`, vCPU 8개):

| 구성 | zygote 시작 | `sys.boot_completed` (빠른 쪽) | 느린 쪽 |
|---|---|---|---|
| TEE | 35초 | 107초 | 119 ~ 125초 |
| VM | 49초(줄이기 전 53초) | 123 ~ 129초(줄이기 전 128 ~ 131초) | 135 ~ 141초 |

부팅은 구성과 관계없이 두 무리로 갈린다. Android가 첫 activity(`FallbackHome`)를 overlay 설정 변경 때문에 다시 띄우는데, 첫 화면을 그리는 때와 겹치면 11초가 걸린다. 구성을 비교할 때는 zygote까지의 시간을 쓴다. VM 구성의 나머지 차이 14초는 VM이 KeyMint를 준비할 때까지의 대기(약 11초)와 `/data`의 key 처리다.

### 2026-12-24의 값

UFS, FMP의 HW-wrapped key, QEMU patch `0019`까지 넣은 구성. `scripts/regress.sh full --boots 3`의 재부팅 3회(최소 / 중앙값 / 최대):

| 구성 | zygote 시작 | `sys.boot_completed` | launcher |
|---|---|---|---|
| TEE | 36.6 / 36.7 / 36.9초 | 114 / 115 / 126초 | 187 / 190 / 192초 |
| VM | 45.1 / 45.7 / 48.6초 | 136 / 139 / 147초 | 203 / 203 / 213초 |

두 구성은 번갈아 재지 않았다. patch `0019`는 이전 QEMU와 번갈아 부팅해 차이가 없는 것을 확인했다(host 속도가 같을 때 launcher까지 이전 197, 201초, 수정 뒤 199초). host가 느린 때에는 같은 QEMU로도 launcher까지 509초가 걸렸다.

### 측정 도구

| 도구 | 하는 일 |
|---|---|
| `scripts/fw_time.py` | firmware만 띄워 console 줄마다 시각을 찍고 단계별 중앙값을 낸다. `--msoc DIR --qemu FILE --runs N` |
| `scripts/boot_timeline.py` | 떠 있는 기기를 `adb reboot`하고 console log로 단계별 시각을 낸다. 부팅 중에는 guest에 adb 명령을 보내지 않는다. QEMU의 CPU 시간과, 부팅 동안 host의 다른 작업이 쓴 CPU 수, 재부팅 전후의 host 속도(고정 loop의 시간)와 전원 상태를 함께 적는다. `--wait-quiet S`는 host가 한가해질 때까지 기다렸다가 시작한다 |
| `scripts/qprof/qprof.c`, `qprof_report.py` | `LD_PRELOAD`로 QEMU에 붙는 표본 profiler(이 host에는 `perf`가 없다). thread별 CPU 시간 timer로 PC와 짧은 call stack을 모은다. `QEMU_PROFILE=1`이면 wrapper가 붙이고 QEMU가 끝날 때 `build/qprof/dev.<pid>.<n>`에 쓴다. 보고서는 함수별 self, `--inclusive N`, `--under NAME`, `--from/--to`, `--exe FILE`(그 뒤 QEMU를 다시 빌드했을 때) |
| `scripts/qprof/qemu_info.py` | 떠 있는 기기의 QEMU monitor에 `info …`를 묻는다(`info jit`: TLB flush와 번역 통계) |
| `scripts/fw_crypto_test.py` | firmware의 SHA-384, P-384 검증을 host에서 시험 |
| `scripts/cpu_pcs.py` | QEMU gdb stub(`config.sh`의 `QEMU_GDB=<port>`)으로 CPU마다 EL과 PC를 표본으로 모은다. `--elf`를 주면 Trusty(TEE·VM, ASLR)의 PC를 VBAR_EL1로 위치를 맞춰 symbol로 낸다 |
| `scripts/lk_threads.py` | 같은 stub으로 떠 있는 Trusty kernel(TEE 또는 VM)의 thread 목록을 읽는다: 상태, 우선순위, 저장된 context의 backtrace. 구조체 offset은 ELF의 DWARF에서 |

### 남은 시간

고친 뒤의 분포(같은 기준, 최종 빌드. `logs/265_opt_reboot_final_profiled.profile.txt`): guest code 21 %, 간접 분기의 block 찾기 16 %(절반은 jump cache에 있을 때의 비용), 바깥 loop 12 %, TLB miss 10 %, pointer authentication 10 %, block 번역 7 %, register 접근 검사 3 %. `sys.boot_completed` 뒤 launcher가 뜰 때까지의 110초 남짓은 `system_server`, SystemUI, launcher가 CPU를 쓰는 시간이다(guest의 `ps` 누적: 각각 153초, 122초, 97초. composer와 SurfaceFlinger가 103초).

동작을 유지한 채로 더 줄일 수 있는 것은 QEMU 안의 일이고 각각 몇 %다(ASID별 TLB 보관, pointer authentication 계산의 cache, 간접 분기 경로). 큰 폭은 구성을 바꿔야 나온다. `plan.md` 5절 "동작 시간"에 후보와 근거를 적었다.

vCPU 8개, patch `0010`까지 넣은 빌드의 분포(`logs/297_cpu8_reboot_8cpus_profiled.profile.txt`): guest code 24 %, 간접 분기의 block 찾기 16 %, 바깥 loop 11 %, TLB miss 9 %, pointer authentication 9 %, block 번역 7 %, BQL을 놓을 때 다음 thread를 깨우는 일 6 %(interrupt 처리, MMIO, GIC register 읽기), register 접근 검사 4 %, 모든 CPU에 대한 flush에서 기다리는 시간 2 %. CPU가 8개가 되면서 BQL 다툼이 눈에 보이는 항목이 됐다. CPU를 더 늘리거나 8개에서 더 줄이려면 다음에 볼 곳이다.

