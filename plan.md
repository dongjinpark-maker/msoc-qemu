# plan.md — 커스텀 QEMU 모바일 SoC 프로젝트 계획과 진행 기록

> 이 파일은 세션이 끊겨도 사람이나 다른 AI agent가 이어서 작업할 수 있도록 쓴다.
> 작업을 진행할 때마다 4절 "진행 기록"과 5절 "현재 상태"를 갱신한다. 구조 설명은 `architecture.md`에 있다.
> 처음 읽는 agent는 6절 "이어서 작업하는 agent를 위한 안내"부터 읽어도 된다.
> 저장소를 처음 받아 부팅까지 가는 순서는 `README.md`에, 합치기 전 history의 요약은 `HISTORY.md`에 있다.

## 1. 배경과 목표

- **최종 목표**: 실제 모바일 SoC의 RTL에서 부팅에 필요한 블록과 RoT(Root of Trust) HW만 참조한 독자 QEMU 머신을 만들고, 그 위에서 Android(AOSP)를 빌드해 사용한다.
- **현재 단계의 목표(POC)**: AOSP를 빌드하지 않고, 사전 빌드 Android 이미지 + GKI 커널 + `.ko` 드라이버 조합으로 먼저 동작시킨 뒤, 부팅 관련 부분만 자체 QEMU 환경으로 옮긴다. 부팅에 쓰는 HW의 모델링(실제 SoC 블록, RoT)은 POC 이후로 미룬다.
- **사용자가 정한 순서 (2026-12-10)**:
  1. 기본 동작 확보 (Android home screen, adb, fastboot)
  2. `.ko` 개발 루프 확보 (GKI는 사전 빌드 사용)
  3. 부팅 관련 부분만 QEMU 환경으로 구축
  4. (후속) 부팅 HW 모델링, RoT

배경 조사는 `reports/Android QEMU 커스텀 SoC RoT 조사.md`에 있다(2026-12-09 작성, 문서와 소스를 읽은 결과이며 실제 빌드·부팅 검증은 없음). 조사 노트는 `research_notes/` 아래에 있다.

## 2. 제약

- **호스트**: Ubuntu 24.04.1 on WSL2 (kernel 5.15.167.4-microsoft-standard-WSL2), x86_64 20코어, RAM 15GB + swap 4GB, systemd 동작, `/dev/kvm` 있음.
- **디스크**: WSL 가상 디스크 여유는 약 890GB로 보이지만 실제 한도는 Windows C: 여유 약 570GB. Cuttlefish 기기 하나가 `/var/tmp/cvd/` 아래에 약 21GB를 쓴다.
- **AOSP 빌드 불가**: 공식 요건이 RAM 64GB라 이 노트북에서는 하지 않는다.
- **arm64 게스트는 TCG**: x86_64 호스트라 KVM을 쓸 수 없다. 콜드 부팅 약 5분 40초, 재부팅 약 2분 15초~2분 30초.
- **`sudo`는 비밀번호 필요**: agent가 패키지를 설치할 수 없다. 필요한 `sudo` 명령은 사용자에게 요청한다.
- **WSL2 커널에 `CONFIG_VHOST_VSOCK`이 없다**: `/dev/vhost-vsock`이 없어 Cuttlefish 기본 구성으로는 QEMU가 뜨지 않는다. wrapper로 우회한다(`architecture.md` 4절).
- **AOSP를 빌드하지 않는 동안의 구조적 제약**: Android가 보는 장치는 사전 빌드 Cuttlefish vendor 이미지가 기대하는 virtio 장치여야 한다. 바꿀 수 있는 것은 커널 이전 단계(QEMU 머신, ROM, 펌웨어 체인)와 새로 추가하는 장치 + 그 `.ko`뿐이다.

## 3. 단계별 계획

| 단계 | 목표 | 완료 기준 | 상태 |
|---|---|---|---|
| S0 | 호스트 준비 | Cuttlefish 호스트 패키지, QEMU 빌드 도구 설치 | 완료 (2026-12-10) |
| S1 | 기본 동작: 사전 빌드 Cuttlefish arm64를 stock QEMU `virt`에서 부팅 | home screen 화면 캡처, `adb shell`, `fastboot` 동작 | **완료 (2026-12-10)** |
| S3a | upstream QEMU를 소스 빌드해 Cuttlefish의 QEMU를 교체 | 같은 Android가 자체 빌드 QEMU로 부팅, smoke test 통과 | **완료 (2026-12-10)** |
| S3b | upstream LK 단독 bring-up | 자체 빌드 QEMU에서 LK shell 진입 | **완료 (2026-12-10)** |
| S3c | U-Boot를 LK로 교체 (EL3 없이). Exynos 부팅 흐름을 upstream LK에 이식 | LK가 boot image를 로드해 Android home screen까지 | **완료 (2026-12-10)** |
| S3d | Exynos 단계 구조의 EL3 체인: iROM → BL1 → EPBL → BL2 → EL3_Monitor → LK | 체인을 거쳐 Android 부팅 | **완료 (2026-12-10)** |
| S3e | 자체 머신 타입 `msoc`: Exynos 참조 메모리 맵과 reset vector | 새 머신에서 TF-A → LK → Android 부팅, smoke test 통과 | 완료 (2026-12-11) |
| S3f | raw offset 이미지 배치(`boot0`)와 단계 간 서명 검증. 서명 형식은 Exynos의 cslv(CodeSigner Lite Version) 참조, 알고리즘은 ECDSA P-384 | 서명된 이미지로 부팅, 변조 시 거부 확인 | 완료 (2026-12-11. P-384 전환은 같은 날) |
| S4 | secure OS 자리에 Trusty (Exynos의 TZSW/LDFW 자리. TF-A의 BL32) | Trusty가 올라온 상태로 Android 부팅 | **완료 (2026-12-11)** |
| S5 | EL2 사용: non-secure는 pKVM(커널을 EL2로 진입), secure는 Hafnium(S-EL2)을 올릴 수 있게 준비 | 커널이 EL2에서 시작해 pKVM 초기화. secure 쪽은 Hafnium이 S-EL2에서 partition을 올린 상태로 Android 부팅 | **완료 (2026-12-11)**. Trusty를 Hafnium의 partition으로 올리는 구성도 같은 날 동작 |
| S2 | `.ko`와 test program을 넣는 구조 (2026-12-11 사용자 결정으로 재개: "간단하게 Linux와 Android에서 test app와 ko를 넣을 수 있는 구조") | 직접 만든 모듈이 Android에서 로드되고 test program이 통과 | **완료 (2026-12-11)** |
| 보류 | RoT placeholder: RPMB 모델로 lock state와 rollback index 저장 (2026-12-11 사용자 결정으로 미룸) | — | 보류 |
| 후속 | 실제 SoC 부팅 블록과 RoT 모델링, TEE, AOSP 빌드 | 별도 계획 | 범위 밖 |

### S2 세부 (2026-12-11 완료)

처음 계획은 Kleaf DDK workspace였으나, `repo`와 Bazel 없이 kernel의 Kbuild로 out-of-tree 빌드하는 쪽으로 했다. 구성은 `architecture.md` "S2", 결과는 4절.

- 맞춘 대상: 이미지의 kernel `6.18.32-android17-5-g7db742ad9d16-ab16041044-4k`. `ab16041044`는 Android kernel build ID가 맞고, 그 빌드의 산출물(`.config`, `vmlinux.symvers`, manifest)을 `ci.android.com`에서 받을 수 있다.
- 서명 없는 vendor module: 로드된다. KMI symbol list 안의 symbol만 쓸 수 있다(`CONFIG_TRIM_UNUSED_KSYMS`, `CONFIG_MODULE_SIG_PROTECT`).
- 부팅 때 자동 로드는 S2에서는 하지 않았고, 같은 날 뒤에 vendor ramdisk 경로로 넣었다(4절 "module을 부팅 때 자동 로드"). 시험용 module은 그대로 `adb`로 넣고 `insmod`한다.

### S3 세부 (2026-12-10 사용자 결정 반영)

사용자 결정: S2는 뒤로 미루고 S3를 먼저 한다. 부트로더는 U-Boot 대신 **LK 기반**으로 바꾸고, 부팅 시퀀스는 **Exynos를 참조**해 조정한다.

**Exynos 단계와 POC 대응.** 근거는 공개 문서인 U-Boot의 E850-96(Exynos850) 보드 문서다. POC 쪽은 S3d에서 이 대응대로 구성해 부팅을 확인했다(secure OS 자리는 비어 있다). 2026-12-12에 사용자가 순서와 표기를 확인했다: iROM → BL1 → EPBL → BL2(non-secure) → EL3_Monitor → LK. 아래 표와 `msoc` 체인의 문서, 페이지, console은 이 표기를 쓴다(`architecture.md` 1절 "부팅 단계의 이름").

| Exynos850 단계 | 역할 (공개 문서 기준) | POC에서의 대응 |
|---|---|---|
| iROM (`0x0`) | reset 직후 실행, boot device에서 BL1 로드 | ROM 영역의 TF-A BL1 (EL3 reset). BL1과 EPBL을 올리고 검증한 뒤 EL3에서 BL1으로 jump한다 |
| BL1 (`fwbl1`) | ROM의 소프트웨어 부분 | 4 KiB block. EPBL로 jump만 한다 (2026-12-12) |
| EPBL | 다음 단계 로드 | EL3에서 도는 TF-A BL2. BL2를 올려 검증하고 non-secure EL1에서 실행한 뒤, EL3_Monitor, secure world, LK를 올리고 검증해 EL3_Monitor로 jump한다 (2026-12-12) |
| BL2 (non-secure) | CMU, DRAM 초기화, 후속 이미지 로드 | 4 KiB block. non-secure EL1에서 돌고 SMC로 EPBL에 돌아간다. clock, DRAM 초기화는 QEMU에서 불필요해 할 일이 없다. 후속 이미지 로드는 EPBL이 한다 (2026-12-12) |
| EL3_Monitor | EL3 monitor (PSCI, SMC) | TF-A BL31 |
| LDFW / TZSW | secure payload, TEE | TF-A의 BL32 자리. TEE 단계에서 채움 |
| LK (`bootloader`) | fastboot, AVB, kernel 로드 | LK (TF-A의 BL33) |

- Exynos850은 eMMC `boot0`에 raw offset으로 이미지를 둔다(`fwbl1` @0x0, `epbl` @0x18, `bl2` @0xb0, `bootloader` @0x438, `el3_mon` @0x1438, 512바이트 블록 단위). POC는 처음에는 flash의 FIP로 시작하고, 필요하면 이 배치를 흉내 낸다.

**LK 코드 기반 (2026-12-10 결정).** 사용자 확인: Exynos 코드 사용 권한 있음. 방침: Exynos 버전을 바로 쓸 수 있으면 그대로 쓰고, 안 되면 upstream LK에 Exynos 내용을 추가한다. 아래 평가 결과 **upstream LK + Exynos 부팅 흐름 이식**으로 간다.

Exynos850 LK 평가 (`src/lk-exynos`, `gitlab.com/Linaro/96boards/e850-96/lk`, branch `linaro-e850-96-android-t`, commit `9b5a6ce`, 2023-06-07):

| 항목 | 확인 결과 |
|---|---|
| LK core 시점 | upstream 2016-11 시점에서 분기. 이후 upstream 커밋은 cherry-pick 2건뿐. Samsung 개발은 2017~2023 (약 1,000 커밋) |
| Android 지원 | boot image v3/v4, `vendor_boot`, `init_boot`, bootconfig, A/B, AVB, fastboot(USB). Android T 기준 |
| 실보드 타깃 `erd3830` 빌드 | 저장소에 든 Linaro GCC 4.9.4로 `-Werror`를 풀면 빌드됨 (`lk.bin` 360KB). `build.config`가 지정한 toolchain은 `aarch64-elf-5.3.0`이고 저장소에 없음 |
| QEMU 타깃 `qemu-virt-a53-test` 빌드 | 실패. 공용 코드(`lib/libc/printf.c`)가 `platform/sfr.h`를 포함해 Exynos 플랫폼 없이는 빌드되지 않음 |
| QEMU에서 필요한 드라이버 | PCI와 virtio-pci 없음(virtio-mmio만), GICv2만. Cuttlefish 디스크는 virtio-pci이고 vendor ramdisk에 `virtio_mmio.ko`가 없어 디스크를 mmio로 바꿀 수도 없음 |
| 부팅 흐름의 플랫폼 결합 | `app/exynos_main`(1,783줄), `lib/fastboot`(1,135줄) 등이 `platform/sfr.h`, `platform/smc.h`, `platform/ldfw.h`, PMIC, charger, DSS, RPMB, USB gadget에 직접 의존. `platform/exynos3830`만 25,696줄 |

결론: 지금의 `virt` 기반 환경에서는 Exynos 버전을 그대로 쓸 수 없다. upstream LK(`src/lk`, commit `40e76e4`, 2026-12-02)를 기반으로 하고 Exynos의 부팅 흐름을 이식한다. upstream에는 PCI ECAM, virtio-pci, virtio block, GPT, GICv2/v3이 이미 있다.

- 이식 대상(약 3,700줄): `app/exynos_main`(부팅 흐름), `lib/fastboot`, `lib/ab_update`, `lib/lock`, `lib/recovery`, `lib/bootimage`, `lib/fdtapi`. libavb는 AOSP 최신본을 쓴다.
  - 실제로 소스를 읽어 보니 `erd3830` 빌드에서 `lib/ab_update`, `lib/recovery`, `lib/bootimage`는 컴파일되지 않고, A/B는 꺼져 있으며(항상 slot A), misc의 BCB는 읽지 않는다(reboot mode는 PMU 레지스터). 그래서 이식한 것은 `app/exynos_main`의 세 파일이고, A/B와 reboot mode는 Cuttlefish가 쓰는 AOSP 형식으로 새로 썼다. 구조와 대응표는 `architecture.md` "S3b~S3c".
- Exynos 전용 호출(SMC/LDFW, PMIC, key, display, RPMB)은 얇은 플랫폼 계층으로 분리해 QEMU에서는 stub으로 두고, SoC 모델이 생기는 대로 채운다.
- 수정하지 않은 `erd3830` `lk.bin`은 나중에 QEMU 머신이 Exynos850 블록을 모델링할 때 시험 펌웨어로 쓸 수 있다(HW 모델링 단계).
- `src/lk-exynos`에는 `engine.mk`의 `-Werror`를 `WERROR=0`으로 끌 수 있게 한 로컬 수정이 있다(`patches/lk-exynos/`). 빌드: `make erd3830 WERROR=0 ARCH_arm64_TOOLCHAIN_PREFIX=$PWD/compiler/gcc/linaro/4.9.4-2017.01/bin/aarch64-linux-gnu-`.
- **주의**: Exynos 소스에는 Samsung proprietary 문구가 있다. 이식한 네 파일(`bootloader/app/exynos_main/exynos_main.c`, `boot/cmd_boot.c`, `boot/cmd_scatter_load_boot.c`, `bootloader/lib/fastboot/fastboot_cmd.c`)은 그 문구를 그대로 달고 프로젝트 git에 들어 있다. 이 저장소를 사외로 내보내기 전에 공개 가능 여부를 확인해야 한다.

**S3e 이후 방향 (2026-12-11 사용자 결정).** 순서: (1) 자체 머신 타입, 서명 검증은 Exynos에서 쓰는 cslv를 참조 → (2) BL32에 Trusty → (4) EL2를 켜서 non-secure는 pKVM, secure는 Hafnium이 동작할 수 있게 준비. (3) RPMB 모델은 미룬다.

- **cslv**: Samsung의 서명 도구 CodeSigner Lite Version. 옵션이 sign type, key type, key index, rollback count다. 공개 Exynos850 LK의 `platform/exynos3830/include/platform/secure_boot.h`에 같은 필드의 서명 구조가 있다: `SB_V40_SIGN_FIELD` = `rp_count`, `sign_type`, `key_type`, `key_index`(각 32비트) + 서명 512바이트(RSA-4096 또는 ECDSA r/s 68바이트씩), 합 528바이트. 부트로더는 `SMC_CMD_CHECK_SIGNATURE`로 EL3_MON에 검증을 맡긴다. 이 구조를 기준으로 삼는다. cslv 도구 자체와 `sign_type` 값의 정의, padding 방식은 공개 자료에서 확인하지 못했다(사용자 확인 필요). 2026-12-11 추가 결정: cslv의 P-384 옵션을 쓴다(없으면 P-256). 구현은 ECDSA P-384 / SHA-384, `sign_type 3`(4절 "서명 알고리즘을 ECDSA P-384로").
- **머신 구현 방식**: QEMU `virt`의 코드를 재사용한다. `virt`의 메모리 맵 테이블을 machine class에서 바꿀 수 있게 패치하고(`patches/qemu/`), 자체 머신은 별도 파일(`hw/arm/msoc.c`)에서 테이블과 SoC 전용 장치를 정의한다. DTB 자동 생성, GIC, PCIe, secure memory를 그대로 쓸 수 있어 Android 쪽이 계속 부팅된다. SoC 블록 모델이 늘어나면 `virt` 의존을 걷어내는 것을 다시 검토한다.
- **메모리 맵 기준**: 공개 Exynos850 값. iROM `0x0`, iRAM `0x02020000`, GIC `0x12a01000`/`0x12a02000`, UART `0x13820000`, PMU `0x11860000`, DRAM `0x80000000`. 2026-12-11 추가 결정: GIC는 v3를 쓴다. GICv3 배치는 공개 gs101 DT 값(GICD `0x10400000`, GICR `0x10440000`)이고, Exynos850의 GIC-400 배치는 `gic-version=2` 옵션으로 남아 있다.

**단계별 메모.**

- S3a: QEMU `v11.1.0`을 `src/qemu`에 받아 `build/qemu`에서 `aarch64-softmmu`만 빌드한다(둘 다 git 제외). wrapper의 `QEMU_REAL`로 연결한다. `libfdt-dev`가 없어 `--enable-fdt=internal`을 쓴다.
- S3b: `gcc-aarch64-linux-gnu` 13.3은 설치됨(2026-12-10). upstream LK는 C++ 소스가 있어 `g++-aarch64-linux-gnu`가 추가로 필요하다(`cc1plus` 없음으로 빌드 실패 확인). 빌드: `make qemu-virt-arm64-test ARCH_arm64_TOOLCHAIN_PREFIX=aarch64-linux-gnu-`.
- S3c: 완료. U-Boot가 하던 일(BCB/slot 선택, `boot`/`vendor_boot`/`init_boot` 로드, persistent disk의 bootconfig 병합, `androidboot.*` 추가, AVB, fastboot)을 LK에서 한다. fastboot는 IPv4 TCP라서 호스트 주소가 U-Boot 때와 다르다(`tcp:192.168.98.3:5554`).
- S3d: 완료. 구성과 맞춰야 했던 점(PSCI conduit, `-cpu max` feature, EL2)은 `architecture.md` "S3d".
- S3e: Cuttlefish는 `-machine virt,gic-version=2,...`를 넘기므로 wrapper에서 `-machine`을 바꾼다. bootconfig의 `androidboot.boot_devices=4010000000.pcie`는 PCIe ECAM 주소에 묶여 있다.

## 4. 진행 기록

2026-12-14에 이 절을 줄였다. 단계마다 결과, 알아 둘 것(다시 겪지 않으려고 남기는 것), 남은 것, 근거 log만 둔다. 날짜별로 무엇이 바뀌었는지는 `HISTORY.md`, 구조와 수치는 `architecture.md`에 있다. 측정표, 시험 반복 기록, 그때그때의 기기 상태는 뺐다. 줄이기 전의 문서와 log 전부는 작업한 PC의 `build/git-history-2026-12-14.bundle`에 있다(git에는 없다).

### 2026-12-10 — S0, S1: 사전 빌드 Android를 QEMU로

- **결과**: Cuttlefish arm64 이미지(Android 17, build 17174557, kernel `6.18.32-android17-5-g7db742ad9d16-ab16041044-4k`)가 `cvd`와 QEMU(TCG)로 부팅한다. adb, fastbootd, 부트로더 fastboot, 재부팅을 `scripts/s1_smoke.sh`가 한 번에 본다(`logs/10_fastboot_test.log`, `logs/shots/s1_home_final.png`).
- **알아 둘 것**:
  1. `cvd fetch`에 arm64 target만 주면 host 도구도 arm64용으로 온다. `--host_package_build=17174557/aosp_cf_x86_64_only_phone-userdebug`를 같이 준다(`scripts/s0_fetch.sh`, `logs/02_cvd_fetch_x86host.log`).
  2. 번들 QEMU는 `libasound.so.2`를 찾는다. `sudo` 없이 `cf/hostlibs/`에 풀어 쓴다.
  3. 패키지 설치 전에 열린 shell에는 group이 없다. `scripts/s1_launch.sh`가 `sg kvm` → `sg cvdnetwork` → `sg render`를 겹쳐 쓴다.
  4. WSL2에는 `/dev/vhost-vsock`이 없다. wrapper가 vsock 장치를 vhost-user로 바꾸고 `vhost_device_vsock`을 띄운다. Cuttlefish의 adb 주소(`127.0.0.1:6520`)는 쓰지 못하고 `scripts/vsock_tcp_proxy.py`의 `127.0.0.1:6620`을 쓴다.
  5. guest가 reset하면 vsock daemon이 패킷을 전달하지 못한다. daemon만 다시 띄우는 것은 실패했다. wrapper가 `-no-reboot`로 돌리고 guest 재부팅마다 QEMU와 daemon을 함께 새로 띄운다.
- **확인하지 않은 것**: guest → host 방향 vsock을 쓰는 Cuttlefish service(modem simulator 등), `fastboot flash`(Cuttlefish 기기에서).

### 2026-12-10 — S3a, S3b: 자체 빌드 QEMU와 upstream LK

- **결과**: QEMU 11.1.0을 source에서 빌드해 같은 Android를 부팅했다. upstream LK(`40e76e4`)를 그 QEMU에서 단독 부팅했다(`logs/17_lk_standalone.log`, `logs/18_lk_disks.log`).
- **알아 둘 것**: Ubuntu의 `aarch64-linux-gnu-gcc`는 bare-metal toolchain이 아니라 LK 빌드에 `HAVE_MREMAP=0`과 `-mno-outline-atomics`가 필요하다(`scripts/lk_build.sh`). LK shell 명령은 `-append 'lk.autorun=<cmd>;poweroff'`로 넣는다. 단독 실행용 disk는 기기의 `os_composite.img`, `persistent_composite.img`를 `build/dev/`에 sparse 복사해 만든다.

### 2026-12-10 — S3c: LK로 Android 부팅, fastboot

- **결과**: U-Boot 자리에 LK(upstream + `bootloader/` overlay)를 넣어 부팅했다. AVB(libavb)는 `boot`, `init_boot`, `vendor_boot`를 검증하고 vbmeta digest가 U-Boot 때와 같다. A/B metadata, recovery(fastbootd) 부팅, LK fastboot(TCP)가 동작한다(`logs/20_lk_android_standalone.log`, `logs/21_s3c_launch.log`, `logs/28_lk_fastboot_standalone.log`).
- **알아 둘 것**:
  1. upstream LK `lib/bio`가 byte offset을 32비트 함수에 넘겨 16 GB 뒤의 partition이 0으로 읽혔다(`patches/lk/0001`).
  2. LK app의 `.stack_size`는 `.flags = APP_FLAG_CUSTOM_STACK_SIZE`가 있어야 적용된다. 없으면 stack이 4 KB라 libavb에서 죽는다.
  3. LK가 secondary CPU를 켜 두면 kernel의 PSCI `CPU_ON`이 실패한다. 프로젝트는 `WITH_SMP := 0`이다.
  4. LK fastboot의 host 주소는 `tcp:192.168.98.3:5554`다(Cuttlefish의 6520 proxy는 guest의 IPv6로 붙어 LK에 닿지 않는다).
  5. host tap이 보내는 패킷은 checksum이 partial이다. LK virtio-net이 이를 검증된 것으로 다루지 않아 TCP가 붙지 않았다(`patches/lk/0004`). 평소 부팅에서는 LK가 network를 올리지 않는다(`patches/lk/0003`).
- **남은 것**: lock 상태의 동작(`get_lock_state()`가 항상 unlocked), rollback index 저장, slot B 부팅, sparse image flash, `erase`.

### 2026-12-10 — S3d: EL3 체인 (`virt`)

- **결과**: TF-A BL1 → BL2 → BL31 → LK(BL33) → kernel로 부팅하고 smoke test를 통과했다(`logs/26_tfa_lk_standalone.log`, `logs/27_s3d_launch.log`).
- **알아 둘 것**: TF-A 아래에서 LK의 PSCI는 SMC여야 한다(`patches/lk/0002`). `-cpu max`의 feature를 TF-A가 EL3에서 열어 주지 않으면 kernel이 undefined instruction으로 죽는다(`scripts/tfa_build.sh`의 `FEATURES`).
- **관찰**: 기기가 LK fastboot에서 오래 머문 뒤 QEMU를 강제로 재시작했더니 다음 부팅이 `ISensors::initialize()`에서 멈췄다. 원인은 아래 S3e의 sensors 채널이다. fastboot에서 나올 때는 `fastboot reboot`나 `continue`를 쓴다.

### 2026-12-11 — S3e: 자체 머신 `msoc`, sensors 채널

- **결과**: QEMU 머신 `msoc`(Exynos850을 참고한 memory map, chip ID, PMU의 reset 관련 register)에서 부팅한다(`logs/32_msoc_standalone.log`, `logs/34_msoc_reset_standalone.log`, `logs/33_s3e_launch.log`).
- **알아 둘 것**:
  1. `TYPE_VIRT_MACHINE`의 하위 type은 `.interfaces = aarch64_machine_interfaces`가 있어야 머신 목록에 나온다.
  2. LK의 GIC driver는 4 KiB distributor에서 panic했다(`patches/lk/0005`). bootconfig의 `androidboot.boot_devices`와 `earlycon` 주소는 LK가 DTB에서 읽어 고친다.
  3. **sensors 채널**: host의 `sensors_simulator`는 HAL이 한 번 붙은 뒤로 data 채널에 계속 쓴다. guest가 재부팅하면 새 HAL이 밀려 있는 data의 중간부터 읽어 멈추고 `sys.boot_completed`가 서지 않는다. wrapper가 `scripts/sensors_gate.py`를 사이에 두어 HAL이 붙은 뒤부터 메시지 단위로 넘긴다(`logs/40_s3e_smoke_pass.log`). 원인 추정을 증명하지는 않았다.
- **미수정 관찰**: slot metadata가 기본값일 때 LK가 fastboot에 들어가기 전에 slot a의 tries를 줄인다. 단독 실행에서 fastboot 뒤 `reboot`하면 slot b를 한 번 골랐다가 돌아온다. Cuttlefish 기기에서는 나타나지 않는다.

### 2026-12-11 — S3f: boot storage와 서명 검증, P-384

- **결과**: FIP 없이 boot ROM이 boot storage(`boot0.img`)의 고정 slot에서 이미지를 읽어 서명을 확인한다. 서명은 ECDSA P-384 / SHA-384가 기본이고(`MSOC_SIGN_ALG`, 다른 값 `rsa4096`), 변조 시험이 `scripts/msoc_tamper_test.sh`에 있다(`logs/37_msoc_signed_standalone.log`, `logs/38_msoc_tamper_test.log`, `logs/69_p384_standalone.log`). 사용자 결정: "cslv는 P384 사용하는 option, 없으면 P256", "GIC는 v3".
- **알아 둘 것**: TF-A는 alignment check를 켜고 돈다. libavb가 공개키를 32비트 word로 읽어 ROM에서 alignment fault가 났다(키 배열을 8바이트 정렬로). TF-A QEMU 플랫폼이 이미 정의한 hook은 link의 `--wrap`으로 감쌌다. key는 `build/msoc/keys/<알고리즘>/`에 있고 git에 없다.
- **근거가 약한 것**: `sign_type`/`key_type` 값, 서명 범위, `r | s` 배치와 hash는 프로젝트가 정했다. cslv의 실제 동작과 다를 수 있다.

### 2026-12-11 — S5 (non-secure): kernel을 EL2에서, pKVM

- **결과**: LK가 EL2 그대로 kernel에 넘기고 pKVM이 초기화된다(`logs/47_s5_standalone.log`, `logs/49_s5_pkvm_smoke_pass.log`).
- **알아 둘 것**:
  1. pKVM은 GICv2 host를 거부한다. `msoc`의 기본을 GICv3로 했다. TF-A의 `QEMU_USE_GIC_DRIVER`는 우리 `platform.mk`에서 `override`로 줘야 한다.
  2. pKVM이 초기화된 뒤 `pkvm_iommu_temp.ko`가 로드되면 panic한다. LK가 EL2 handoff일 때 `kvm-arm.protected_modules=`를 넣는다.
  3. LK가 LPI를 켠 채 넘기면 kernel이 경고한다. `msoc`의 MSI controller를 GICv2m으로 해서 LPI를 쓰지 않는다. GICv2m의 SPI는 edge여야 한다(`patches/lk/0007`).
  4. firmware와 머신의 GIC 버전이 어긋나면 출력 없이 멈춘다. firmware 빌드가 `build/msoc/machine.conf`에 머신 옵션을 적고 wrapper와 단독 실행 script가 그것을 읽는다.

### 2026-12-11 — S4: Trusty를 BL32로

- **결과**: Trusty(`generic-arm64`)가 TF-A의 Trusty dispatcher 아래에서 뜨고 Android가 부팅한다(`logs/52_s4_trusty_standalone.log`, `logs/67_s4_smoke.log`). 이 구성에는 FF-A가 없어 Linux의 Trusty driver와 통신하지 못한다.
- **알아 둘 것**: dispatcher 구성에서는 SME를 뺀다(`sme=off`). BL31에 `PLAT_XLAT_TABLES_DYNAMIC=1`이 필요하다. dispatcher가 platform의 SMC 범위까지 가져가 Trusty가 `SM_ERR_PANIC`만 돌려줬다(`patches/tfa/0001`). 이 구성의 Trusty image는 CPU를 cluster당 4개로 세므로 CPU는 4개까지다.

### 2026-12-11 — S5 (secure): Hafnium을 S-EL2에

- **결과**: `MSOC_SECURE_OS=hafnium` 구성에서 Hafnium(SPMC)이 test partition(`secure/testsp`)을 올리고 Android가 부팅한다(`logs/58_s5_hafnium_standalone.log`, `logs/62_s5_hafnium_smoke.log`).
- **알아 둘 것**:
  1. Hafnium의 `rules.mk`가 `$(PATH)`를 따옴표 없이 쓴다. WSL의 `PATH`에 든 Windows 경로 때문에 빌드가 깨진다. `scripts/trusty_build.sh`가 그런 경로를 뺀다.
  2. TF-A의 partition package 생성기는 Poetry와 Python `fdt`를 요구한다. 설치하지 않고 `scripts/tfa_build.sh`가 규칙 파일(`sp_gen.mk`)을 직접 쓴다.
  3. package 안에서 image가 `0x4000` 밀려 Trusty의 page table이 64K 정렬이 아니게 된다. `MMU_IDENT_SIZE_SHIFT=29`.
  4. Hafnium이 normal world의 SVE 상태를 저장하려면 TF-A에 `ENABLE_SVE_FOR_SWD=1`이 필요하다.
  5. **부트로더에서 `FFA_VERSION`을 부르면 pKVM 초기화가 깨진다**(`kvm: Failed to init hyp memory protection`). Hafnium은 첫 FF-A 호출 뒤 version을 바꾸지 못하게 한다. LK에서 FF-A 호출을 뺐고, 6절의 작업 규칙으로 남겼다.

### 2026-12-11 — S2: kernel module과 test program

- **결과**: 사전 빌드 GKI에 맞는 module을 kernel의 Kbuild로 out-of-tree 빌드한다(`scripts/kernel_fetch.sh`, `ko_build.sh`, `app_build.sh`, `ko_test.sh`). sample `msoc_test`가 기기에서 chip ID를 읽고 ioctl을 왕복한다(`logs/82_ko_test.log`). 사용자 결정: "간단하게 Linux와 Android에서 test app와 ko를 넣을 수 있는 구조 만들고 test 확인. 이후 FF-A".
- **알아 둘 것**: Kconfig는 host 도구에 따라 설정을 바꾼다(`pahole`은 버전만 답하는 대역을 뒀고, Rust는 꺼진 채다. 달라진 설정이 Rust 관련뿐임을 확인했다). modpost가 요구하는 `protected_module_names_list`는 GKI module 목록으로 만든다. vermagic은 localversion 파일로 원래 빌드와 맞춘다. host tool의 libelf, libdw는 `sudo` 없이 `src/kernel/hostlibs`에 풀어 쓴다.

### 2026-12-11 — FF-A: normal world에서 secure partition 호출

- **결과**: kernel tree의 `arm_ffa` driver를 수정 없이 vendor module로 빌드했다(GKI는 `CONFIG_ARM_FFA_TRANSPORT`가 꺼져 있다). test partition과 direct request, memory sharing, 양방향 notification이 동작한다(`logs/87_ffa_test.log`, `logs/103_ffa2_test.log`, `logs/110_hf213_ffa_test.log`).
- **알아 둘 것**: pKVM은 `FFA_MEM_SHARE`와 `FFA_MEM_RECLAIM`을 직접 처리하고 나머지는 SPMC로 넘긴다. partition은 공유받은 normal world memory를 stage 1에서 NS bit를 세워 map해야 한다. retrieve 요청에 instruction access를 지정하면 `INVALID_PARAMETERS`다.
- **확인하지 않은 것**: `FFA_MEM_LEND`, 여러 fragment의 share, per-vCPU notification, 32-bit direct request, 여러 CPU의 동시 호출.

### 2026-12-11 — Trusty를 Hafnium의 partition으로

- **결과**: `MSOC_SECURE_OS=hafnium MSOC_SP=trusty` 구성에서 Trusty가 Hafnium의 partition으로 뜨고, Android의 raw FF-A client(`msoc_trusty_test`)가 CPU마다 Trusty를 부른다(`logs/98_trustysp_standalone_recheck.log`, `logs/115_trustysp_device_test.log`, `logs/118_trustysp_device_smoke.log`). 구현과 단독 확인은 별도 session이 했고 이 session에서 다시 돌려 확인했다.
- **바꾼 것**: Trusty의 Hafnium interrupt driver는 공개 `main`에 없어 release branch의 commit 2건을 옮겼다(`patches/trusty-external-lk/`). Hafnium을 v2.13 기반(`fd7ddc01`)으로 올렸다(`scripts/trusty.lock`).
- **알아 둘 것**:
  1. **빌드 디렉터리의 낡은 생성 파일**: Hafnium revision을 바꾼 뒤 같은 디렉터리에 빌드하면 `offsets.h`가 그대로 남아 secondary CPU가 올라오지 못했다(`logs/109b_hf213_testsp_device_console_1cpu.log`). `scripts/trusty_build.sh`가 빌드마다 다시 만든다.
  2. Trusty는 normal world가 CPU를 줄 때만 돈다. `FFA_RUN`을 해 주는 driver가 뜨기 전에는 Trusty의 thread가 깨어나지 않는다.
  3. standard call 전에 API version을 협상한다(`SMC_FC_API_VERSION`, 5). 협상 없이 부르면 Trusty가 상한을 1로 잠근다.
  4. 별도 session이 요청 밖에서 더한 것 둘(`trusty/project/msoc-selftest`, `scripts/ffa_gdb_ping.py`)은 확인의 근거로 쓰여 남겼다.

### 2026-12-11 — kernel의 Trusty driver와 TIPC

- **결과**: AOSP의 Trusty driver(`kernel/common-modules/trusty` `753a37b7`)를 vendor module 넷으로 빌드했고, Android의 program이 `/dev/trusty-ipc-dev0`으로 Trusty의 AVB app과 통신한다(`logs/133_trusty_driver_test.log`, `logs/162_recheck_trusty_fresh.log`). 사용자 결정: "진행하자".
- **바꾼 것**: driver patch(`patches/kernel-trusty-modules/0001`: probe 중의 schedule receiver callback, scheduler state를 넘겨받을 때 모든 CPU에 nop. 추적 `logs/130_trusty_driver_probe_trace.txt`), Trusty 쪽 backport(`patches/trusty-trusty-kernel/0001`: `FFA_MSG_WAIT`에서 RX buffer 유지), LK가 device tree에 Trusty node를 넣는다. 로드 순서는 `trusty-ipc`가 `trusty-virtio`보다 먼저다.
- **driver를 올려 둔 채 십수 초 뒤 기기가 멈추던 문제 — 원인은 QEMU**: QEMU 11.1.0의 TCG는 `STXR`이 실패한 뒤의 `WFE`에서 CPU를 재운다. LK의 spin lock이 그 경로를 타고, Hafnium이 interrupt를 막고 있어 깨어나지 못했다. upstream QEMU `5a050f59`를 backport했다(`patches/qemu/0002`. 상태 `logs/140_lockup_hung_guest_state.log`, 재현 `logs/143_wfe_microtest.log`, 고친 뒤 `logs/163_recheck_soak.log`, `logs/167_recheck_smoke_full.log`). 실마리는 멈춘 CPU의 QEMU thread가 host CPU 시간을 쓰지 않는다는 것이었다.
- **미해결**:
  - driver를 내릴 수 없다. `rmmod trusty_virtio`가 NULL pointer로 panic한다(`logs/169_recheck_rmmod.log`). `modules/trusty/module.conf`의 `KEEP=1`을 유지한다.
  - **여러 client의 연속 요청에서 응답 유실**: AVB app에 client 4개가 응답을 받자마자 다음 요청을 보내면 일부가 응답을 받지 못한다(`logs/170_recheck_parallel_clients.log`). 응답 뒤 5 ms를 쉬면 모두 끝난다. AVB app의 buffer 구조 때문으로 추정하고 추적하지 않았다. KeyMint·Gatekeeper를 함께 쓴 60건에서는 나오지 않았다(`logs/310_tee_hals_parallel_use.log`).
  - `msoc_trusty_test`(raw client)는 같은 FF-A device에 bind하므로 Trusty driver와 한 부팅에서 함께 쓸 수 없다.
- **확인하지 않은 것**: `trusty-log`, AVB 외의 TIPC app(KeyMint 등은 아래), 수 시간 단위의 동작.

### 2026-12-11 — module을 부팅 때 자동 로드, Codex 리뷰 반영

- **결과**: `scripts/vendor_boot_build.sh`가 vendor ramdisk에 fragment(`msoc_dlkm`)를 붙인 `vendor_boot`와 다시 서명한 vbmeta를 `build/android`에 만든다. first-stage init이 FF-A module 2개와 Trusty module 4개를 kernel 시각 4초대에 올린다(`logs/173_autoload_smoke_full.log`, `logs/176_autoload_soak.log`, `logs/183_review_console_three_boots.log`). 사용자 결정: "Trusty driver 자동 로딩 진행".
- **알아 둘 것**: cvd 1.57.15는 `--vendor_boot_image`를 단독으로 받지 않는다. product 디렉터리를 link로 만들어 넘긴다. 실패한 생성은 `cvd fleet`에 "Boot Failed"로 남으니 `scripts/s1_stop.sh`로 지운다. 자동 로드 기기에서는 `msoc_trusty_test`를 쓸 수 없다(`MSOC_AUTOLOAD=0`으로 만든 기기에서).
- **Codex 리뷰** (사용자 결정 2026-12-12: "codex astra 6.3과 리뷰해보자", "의미 있고 도움이 되는 것은 반영하자". `gpt-6.2-astra`로 실행, 원문 `logs/177_codex_review.md`): 지적 10건을 code와 대조해 모두 반영했다. 핵심은 (1) vbmeta 비교가 `pipefail` 때문에 아무것도 걸러내지 못했고, (2) 낡음 검사가 재료의 일부만 봤다는 것이다. 지금은 재료 전체를 `inputs.txt`에 적고 `--check`(0 사용 가능 / 2 다른 firmware용 / 1 낡거나 섞임) 한 곳에서 판단하며, set은 옆 디렉터리에 다 만든 뒤 rename으로 바꾼다. 기기 없이 도는 시험이 `scripts/vendor_boot_test.sh`다(`logs/178_vendor_boot_test.log`).
- **확인하지 않은 것**: locked 상태의 AVB, `vendor_dlkm` 경로, module 병렬 로드 설정.

### 2026-12-12 — overview 페이지, LK trylock 수정

- **overview**: Boot Explorer(`overview/index.html`)와 SoC 실습(`overview/lab/`)은 사용자가 Codex로 따로 만든 것을 이 session에서 code와 log에 대조하고 고쳤다. `vendor/`의 three.js r160과 Pretendard 1.3.9는 공개 배포본과 sha256이 같다. claude.ai의 artifact는 `scripts/overview_artifact.py`가 만든 게시본으로 올린다(slug `d290fd12-eb50-4ce6-8c94-bf5a22b5af4f`, 공개 범위 owner. 마지막 게시 2026-12-12).
- **LK: 단일 CPU arm64의 `arch_spin_trylock()`**: `WITH_SMP=0`일 때 lock 값을 쓰지 않고 성공을 돌려줘서, timeout으로 끝나는 대기가 있으면 `spin_lock_held(&thread_lock)` assert로 죽는다. 디스크 없는 단독 실행에서 fastboot의 DHCP 대기로 드러났다(`logs/185_lk_trylock_assert_repro.log`). `patches/lk/0008`로 고쳤다. upstream이 2026-11-30에 다른 architecture를 고친 commit(`700da55`)과 같은 세 줄이고, upstream만으로 재현해 upstream의 test로 확인했다(`logs/193_lk_upstream_nosmp_ut.log`).
- **결정** (사용자): 이 patch는 upstream에 보내지 않는다. upstream이 arm64를 고치면 `src/lk` revision을 올릴 때 뺀다.

### 2026-12-12 — MSOC 단계 구조: iROM → BL1 → EPBL → BL2 → EL3_Monitor

사용자 지시로 네 번에 걸쳐 바꿨다. 지금 구조는 `architecture.md` 1절 "부팅 단계의 이름"과 S3f에 있다.

1. **이름**: iROM = TF-A BL1, EL3_Monitor = TF-A BL31. console도 같은 이름이다(`patches/tfa/0002`).
2. **BL1**: 다음 단계로 jump만 하는 4 KiB block(`tfa/plat/msoc/stage_stub.S`).
3. **EPBL**: EL3에서 도는 TF-A BL2(`BL2_RUNS_AT_EL3=1`). 뒤의 이미지를 모두 올리고 검증한다. iROM은 `fwbl1`과 `epbl`만 검증한다.
4. **BL2**: non-secure EL1에서 도는 초기화 단계(`bl2_dummy.S`, 172바이트. 이 환경에는 DRAM 초기화가 없어 한 줄을 내고 돌아온다). EPBL이 ERET으로 들여보내고 BL2는 SMC(`MSOC_SMC_BL2_DONE`)로 돌아온다.

- **검증**: 변조 시험 22건(정상 1, 거부 14, 단계의 역할 7. `logs/219_nsbl2_tamper_test.log`), 실행 trace(`logs/208_stub_exec_trace.log`, `logs/216_epbl_exec_trace.log`), 기기 smoke(`logs/225_nsbl2_smoke_again.log`).
- **알아 둘 것**: 이 QEMU는 `SCR_EL3.EA`가 1이어도 lower EL의 synchronous external abort를 EL3로 보내지 않는다. secure RAM을 읽는 시험 block은 EL1에서 멈춘다.
- **Exynos와 남은 차이**: BL1은 jump만 하고 EPBL의 검증은 iROM이 한다. BL2는 할 일이 없다. 단계 사이의 인자와 SMC 번호는 실제 Exynos와 대조하지 않았다(프로젝트가 정한 값).

### 2026-12-13 — 동작 시간 줄이기

사용자 지시: 기존 동작을 모두 유지하면서 전체 동작 시간을 1/10으로. 1/10에는 못 미쳤다. 수치와 원인 분석은 `architecture.md` 5절.

- **결과** (CPU 4개): firmware 3.55초 → 0.50초(`logs/261_opt_fw_time.log`), reboot → `sys.boot_completed` 268.6초 → 135.6초(`logs/254_opt_reboot_original_qemu_file_ram.log`, `logs/248_opt_reboot_qemu_original_memfd.log`, `logs/266_opt_reboot_final_no_profiler.log`).
- **바꾼 것**: firmware에 자체 SHA-384, P-384 검증, `memcpy`(Mbed TLS는 `MSOC_P384_IMPL=mbedtls`로 남김. host 시험 `logs/262_opt_fw_crypto_test.log`). guest RAM을 memfd로(`QEMU_RAM=memfd`. file일 때는 host가 4 GiB를 계속 disk에 썼다). QEMU patch `0003` ~ `0008`(upstream에 없는 프로젝트 patch).
- **알아 둘 것**:
  1. 부팅 중인 guest에 adb 명령을 1초마다 보내면 그것만으로 부팅이 2배 느려진다. `scripts/boot_timeline.py`는 `sys.boot_completed`까지 guest를 건드리지 않는다.
  2. host의 다른 작업이 CPU를 여러 개 쓰면 부팅이 2배까지 느려진다. 도구가 그 양을 적는다.
  3. wrapper가 sensors gate를 시작하자마자 신호를 보내 gate가 죽은 적이 있다(부팅이 끝나지 않음). 첫 실행에서는 보내지 않게 했다.

### 2026-12-13 — vCPU 8개

사용자 결정: vCPU 8개는 나빠지는 것이 없으면 진행한다. guest 그래픽을 host에서 그리기(gfxstream), boot animation 끄기, pointer authentication 빼기는 기존 동작이 달라지므로 하지 않는다.

- **결과**: 8개가 4개보다 빠르다. 번갈아 잰 값: 8개 105.4 / 179.5초, 105.2 / 187.1초, 4개 117.6 / 216.9초, 127.3 / 194.0초(`sys.boot_completed` / launcher. `logs/290` ~ `293`). smoke 143초(`logs/286_cpu8_smoke_8cpus.log`), TIPC 11.9 ms(`logs/287_cpu8_ko_test_trusty_8cpus.log`), 변조 시험 22건(`logs/294_cpu8_tamper_ecdsa_8cpus_final_qemu.log`).
- **그대로 올리면 느려졌다**: QEMU가 `TLBI ...IS`마다 모든 CPU를 세워서다. `patches/qemu/0009`(쉬고 있는 CPU에는 flush를 보내지 않음), `0010`(CPU를 세우지 않고 flush)으로 고쳤다.
- **알아 둘 것**: 이 host는 부하가 없어도 시간대에 따라 속도가 30 %쯤 달라진다. 비교는 같은 기기에서 번갈아, 매번 idle이 된 뒤에 한다. `MSOC_SECURE_OS=trusty`(S4) 구성은 CPU 4개까지다(`logs/299_cpu8_other_configs.log`). 되돌리려면 `MSOC_CPUS=4 scripts/tfa_build.sh msoc` 후 기기를 새로 만든다.

### 2026-12-13 — KeyMint와 Gatekeeper를 Trusty에서

사용자 지시: Android의 KeyMint와 Gatekeeper가 Trusty에서 동작하도록 고친다. 구성과 한계는 `architecture.md` 3절 "KeyMint, Gatekeeper, secure storage를 Trusty로".

- **결과**: KeyMint HAL, Gatekeeper HAL, `storageproxyd`가 Trusty의 app과 TIPC로 통신한다. PIN 등록과 확인, 재부팅 뒤 PIN으로 user storage 열기까지 된다(`scripts/trusty_hals_test.sh --reboot` 19항목, `logs/311_tee_trusty_hals_test.log`). 부팅 시간은 host HAL일 때와 차이가 없다(`logs/314`, `317`, `318`, `321`).
- **AOSP 빌드 없이 한 방법**: HAL 실행 파일은 Trusty tree에 있는 Android prebuilt에서 꺼낸다. odm partition만 다시 만들어 넣는다(`scripts/trusty_hals_build.sh`, `android/odm-trusty/`). `cvd --secure_hals`로 VINTF를 맞추고 같은 이름의 service를 odm에서 먼저 정의한다. SELinux 정책은 그대로 두고 label만 더한다. RPMB는 wrapper가 띄우는 host의 mock(`rpmb_dev`)이다.
- **알아 둘 것**:
  1. `cvd`는 `host_keymint_insecure`를 받지 않는다. `host_keymint_secure`, `host_gatekeeper_secure`를 쓴다.
  2. RPMB port는 `/dev/vport14p1`이다(Cuttlefish의 virtio device가 열넷이고 우리 것이 그 뒤에 붙는다).
  3. `/odm/bin`의 program은 vendor 쪽 library만 본다. 빠진 library 여섯을 odm에 넣었다. `/data`에서 손으로 돌릴 때는 system library가 보여 드러나지 않는다.
  4. `storageproxyd`가 없으면 첫 부팅이 `vdc cryptfs encryptFstab`에서 출력 없이 멈춘다(`vold`의 `deleteAllKeys` → KeyMint app이 storage를 기다림).
- **남은 차이**: RoT 정보를 bootloader가 아니라 Android의 HAL이 넘긴다(bootloader는 FF-A를 부르지 않는다는 규칙 때문). hwkey와 hwrng는 fake다. attestation key와 ID는 넣지 않았고 attestation은 시험하지 않았다. 기기 안의 factory reset도 시험하지 않았다.

### 2026-12-13 — 저장소 정리: 공개하지 않음, GitHub에는 비공개 backup

- **결정** (사용자): 이 저장소는 공개하지 않는다. GitHub에는 비공개 저장소로 backup만 한다. history는 하나로 합친다.
- **공개를 검토한 결과**: 이식한 네 파일(`bootloader/app/exynos_main/exynos_main.c`, `boot/cmd_boot.c`, `boot/cmd_scatter_load_boot.c`, `bootloader/lib/fastboot/fastboot_cmd.c`)과 `patches/lk-exynos/`에 Samsung의 배포 금지 문구가 있다. license 파일이 없다. key나 token은 없다.
- **이름**: 공개를 전제로 `exynos_main`과 `lk-exynos`의 이름을 바꿨다가 되돌렸다(되돌린 뒤 변조 시험 `logs/326_names_back_tamper.log`).
- **history**: 2026-12-13에 commit 38개를 하나로 합쳤고(요약 `HISTORY.md`), 2026-12-14에 그 뒤의 commit도 다시 하나로 합쳤다. tag는 없다. 합치기 전의 history는 작업한 PC의 `build/git-history-2026-12-13.bundle`, `build/git-history-2026-12-14.bundle`에 있다(git 밖).

### 2026-12-13 — 다른 경로의 새 clone에서 재현

사용자 지시: git만 받아서 재현할 수 있게 script의 경로 고정을 없애고, clone부터 부팅까지 돌려 빠진 단계를 찾는다. WSL의 disk가 커지는 것은 최소로 한다.

- **결과**: script가 자기 위치에서 저장소를 찾는다. 다른 경로의 clone에서 받기 → 빌드 → 부팅 → 시험(`trusty_hals_test.sh --reboot` 19항목, smoke, `ko_test.sh trusty`)을 통과했다. 단계별 출력의 요약은 `logs/330_repro_from_clone.log`. 순서는 `README.md`.
- **찾아서 고친 것**:
  1. `rpmb_dev`가 `src/trusty` 안의 `libc++.so`를 경로로 가리켰다. `scripts/trusty_build.sh`가 `host_tools/lib`에 복사하고, `rpmb_dev`가 뜨지 않으면 wrapper가 이유를 log에 남긴다.
  2. cvd는 넘겨받은 vbmeta image를 처음 쓸 때 그 자리에서 64 KiB로 늘린다. build가 처음부터 64 KiB로 만든다.
- **실제로 받은 것과 아닌 것**: `src_fetch.sh`와 `trusty_fetch.sh`(21 GB)는 빈 디렉터리에서 받았다. kernel source와 clang(6.3 GB)은 기존 것을 공유했고 고정한 commit이 서버에 있는 것만 확인했다. Android 이미지는 cvd의 cache에서 나왔다.
- **확인하지 못한 것**: host 패키지 설치, 다른 PC나 다른 OS, 지금 구성 이외의 firmware 구성.
- **WSL disk**: Windows 쪽 `ext4.vhdx`가 124.6 GiB에서 142.7 GiB로 커졌다. 지운 자리가 바로 다시 쓰이지 않는다. 큰 tree를 받았다 지우는 일은 그만큼의 증가로 본다. 줄이려면 `wsl --shutdown` 뒤 관리자 `diskpart`에서 `select vdisk file="<ext4.vhdx 경로>"`, `attach vdisk readonly`, `compact vdisk`, `detach vdisk`.

### 2026-12-14 — 부팅 시간 확인과 `cvd start`

- **부팅 시간**: reboot → `sys.boot_completed` 105.9초, launcher 183.6초(`logs/335_boot_speed_reboot.log`). 12-13과 같다.
- **`cvd start`는 기기를 만들 때의 flag를 기억하지 않는다.** flag 없이 부르면 기본값으로 다시 조립하고(CPU 4개, cvd에 든 QEMU, host의 KeyMint) instance 디렉터리의 `msoc_rpmb/`(RPMB data)를 지운다. 이번에는 그 QEMU가 뜨지 못해 1초 만에 실패했다(`logs/334_boot_speed_cvd_start.log`). 올릴 때는 같은 flag를 준다:

  ```
  cvd start --vm_manager=qemu_cli --qemu_binary_dir=$PWD/scripts/qemu-wrap --cpus=8 --memory_mb=4096 \
    --report_anonymous_usage_stats=n --secure_hals=oemlock,host_keymint_secure,host_gatekeeper_secure
  ```

  (`sg kvm` / `cvdnetwork` / `render` 아래에서.) 확인하지 않은 것: 같은 flag로 올렸을 때 userdata와 RPMB가 이어지는지(이번에는 `--resume=false`로 새로 시작했다), 그때도 `os_composite.img`(17 GiB)를 다시 쓰는지(이번에는 다시 썼다). 확실한 길은 `scripts/s1_stop.sh` 후 `scripts/s1_launch.sh`다.

### 2026-12-14 — 문서와 저장소 정리

사용자 요청으로 한 일을 한곳에 적는다.

- **`README.md`**: 처음 받아서 부팅까지 가는 순서. 쓴 뒤 다른 agent에게 script와 대조시켜 고쳤다(변조 시험은 QEMU 빌드 뒤에, `src/trusty`는 지우지 않는다 등).
- **`HISTORY.md`**: 2026-12-13에 합치기 전의 commit 38개를 단계별로 줄인 것.
- **이름**: 문서와 log에 사용자 이름을 남기지 않는다(home 경로는 `~/` 또는 `/home/user`). commit 작성자의 e-mail은 남아도 된다(사용자 결정).
- **HTML**: Boot Explorer를 KeyMint 이후의 상태로 고쳤고(headless Chromium으로 확인), 발표 자료 `overview/briefing/`을 내용 변경 없이 저장소에 넣었다(`node overview/briefing/check.cjs` 통과). artifact는 같은 날 게시본을 headless로 확인한 뒤 다시 게시했다.
- **줄인 것** (사용자 요청 "과하다고 한 부분 2개 정리"): 이 절을 760줄에서 지금 분량으로 줄였다. `logs/`는 문서, 페이지, script가 가리키는 것만 남겼다(339개 21 MB → 114개 8.7 MB. 끊어진 참조는 없다). 그 뒤 commit을 다시 하나로 합쳤다.
- **알려진 것**: `scripts/src_fetch.sh`는 Wycheproof 파일을 branch의 URL에서 받는다(SHA-256 확인). upstream이 파일을 바꾸면 마지막 단계에서 실패하고, 받은 파일이 남아 다시 돌려도 실패한다. 부팅까지의 순서에는 영향이 없다.
- **확인하지 못한 것**: `README.md`의 순서를 새 clone에서 처음부터 다시 돌리는 것, 새 설치의 Ubuntu에서 패키지 목록만으로 되는지, Windows의 실제 browser에서 페이지를 여는 것, 발표 자료의 예제 실험 재실행(Icarus Verilog가 이 host에 없다).

### 2026-12-14 — CTS의 Keystore module

- **결과**: CTS 17_r3의 `CtsKeystoreTestCases` 1,969개 중 통과 1,302, 실패 63, 해당 없음 603(StrongBox가 없는 기기라서 598), 무시 1. 59분 걸렸다(`logs/336_cts_keystore_module.log`). 실패 63개는 세 가지다.
  1. ML-DSA 49개: Android 17의 keystore2가 ML-DSA key를 KeyMint로 넘기고 `UNSUPPORTED_ALGORITHM`이 돌아온다. HAL과 app 둘 다 ML-DSA를 모른다. ML-DSA(`Algorithm::ML_DSA`)는 KeyMint interface V5(Android 17)에서 들어왔는데, odm의 HAL은 Trusty prebuilt(build 13220976, Android 16)의 V4다. stock의 `rust_cf_remote` HAL은 V5다. app 쪽 `src/trusty/system/keymint`(공개 `main`의 마지막 commit, 2025-02-21)에도 ML-DSA가 없다.
  2. attestation 13개: attestation key가 없다(`OUT_OF_KEYS_PENDING_INTERNET_CONNECTIVITY`). 이 구성은 key를 Google의 server에서만 받는다(`remote_provisioning.tee.rkp_only=1`).
  3. 화면으로 잠금을 푸는 시험 1개: log에서는 잠근 뒤 14초에 PIN 확인이 성공했지만 시험은 풀리지 않았다고 끝난다. 다시 돌려도 같다. 느린 화면 때문으로 본다(시험 소스로 확인하지는 않았다).
- **알아 둘 것**:
  1. VTS는 공개 배포본이 없다. 이 build의 CI branch에는 기기 target만 있고 `target_files`에도 VTS binary가 없다. CTS는 `dl.google.com`에 있다(29.5 GiB).
  2. `scripts/cts_fetch.sh`가 실행 도구와 module만 골라 받는다(약 250 MiB, `build/cts`). `scripts/cts_run.sh`가 돌린다. 묶음의 `cts-tradefed`는 heap 24 GB의 ATS console을 띄우므로 쓰지 않는다.
  3. Tradefed는 익명 사용 통계를 Google로 보낸다. `DISABLE_CLEARCUT=1`로 끈다(script에 있다). 끄기 전의 첫 실행(목록만 뽑기)에서 한 번 나갔다.
  4. 기기 정보 수집과 사전 조건 검사는 건너뛴다. module 하나의 결과이고 기기의 CTS 결과가 아니다.
- **남은 것**: (2026-12-15에 해결, 아래 절) ML-DSA를 되게 하려면 세 가지가 다 Android 17 세대여야 한다. (1) `platform/system/keymint`의 `android17-qpr2-release`(ML-DSA commit 14개), (2) `trusty/app/keymint`의 Android 17 branch, (3) BoringSSL: 지금 것은 `MLDSA65_*`의 일부만 있고 새 코드가 쓰는 `MLDSA87_*`, `MLDSA65_prehash_*`가 없다. 그리고 V5 HAL이 필요하다. Trusty prebuilt에는 더 새 빌드가 없고(2025-03의 13220976이 마지막), 기기 빌드의 `rust_cf_guest_trusty_nonsecure` APEX에는 실행 파일이 없다. HAL은 AOSP 밖에서 직접 빌드해야 한다. Gatekeeper만 보는 공개 시험은 찾지 못했다. PIN을 Gatekeeper에 등록하고 그 인증으로 key를 쓰는 시험은 이 module 안에서 통과했다(`CipherTest`의 auth-bound 시험들, `testKeyguardLockAndUnlock`).

### 2026-12-15 — Trusty를 Android 17 release로, KeyMint V5 HAL

사용자 지시: CTS에서 실패한 ML-DSA를 되게 한다("A를 끝까지"). 구성과 이유는 `architecture.md` 3절 "Trusty를 Android 17 release로, KeyMint V5 HAL".

- **결과**: CTS `CtsKeystoreTestCases` 통과 1,350, 실패 15(전 1,302 / 63). ML-DSA 실패 49개가 없어졌다. 남은 실패는 attestation key가 없는 14개(`testMlDsaAttestation`이 여기로 옮겨 왔다)와 화면 잠금 해제 1개다(`logs/337_a17_cts_keystore_module.log`). 기기는 4분 16초에 부팅했고, `trusty_hals_test.sh --reboot` 19항목, `s1_smoke.sh`(재부팅 108초), `ko_test.sh trusty`(왕복 7.8 ms, 전 11.9 ms), 서명 변조 시험 22건이 통과했다(`logs/338_a17_device_checks.log`).
- **바꾼 것**: Trusty tree 전체를 tag `android-17.0.0_r2`로(`scripts/trusty.lock`, toolchain clang `r596125`, Rust 1.96.0, AOSP 배치). LK와 Trusty kernel의 patch 셋은 release에 들어 있어 뺐다. KeyMint HAL은 Android 17 소스에서 AOSP 빌드 없이 만든다(`scripts/keymint_hal_fetch.sh`, `scripts/keymint_hal_build.sh`, `android/keymint-hal/`). `aidl`도 release 소스에서 빌드한다(`scripts/aidl_build.sh`).
- **알아 둘 것**:
  1. release의 Hafnium은 partition을 `x0 = 0`으로 시작한다. Trusty가 기본(`X0_MEMSIZE`)이면 console이 켜지기 전에 멈추고, Hafnium에는 `SMC 0x3c000000 attempted` 반복만 보인다. project에 `ARM64_BOOT_PROTOCOL := STATIC`과 `MEMBASE`/`MEMSIZE`/`KERNEL_LOAD_OFFSET`을 준다.
  2. release의 Trusty는 SMCCC TRNG가 없으면 panic한다. EL3_Monitor에 TRNG 서비스를 켜고(entropy는 `RNDR`, RoT 모델이 들어갈 자리) Hafnium manifest의 `smc_whitelist`로 넘긴다.
  3. release의 Hafnium은 SPMD가 보내는 `FFA_INTERRUPT`도 normal world의 FF-A 호출로 보고 버전을 고정한다. LK가 AVB를 하는 동안 Trusty timer가 오면 pKVM의 `FFA_VERSION 1.2`가 거절되고 pKVM이 뜨지 못한다. `patches/trusty-external-hafnium/0002`.
  4. tree의 prebuilt `aidl`은 release보다 새것이라 Trusty의 AIDL C++ 출력이 컴파일되지 않는다.
  5. 재부팅 직후에는 Trusty 왕복이 96 ms까지 늘었다. guest load가 2 아래로 내려간 뒤 잰다.
- **남은 것**: attestation(14개)은 시험용 attestation key를 넣는 일로 이어진다. S4 구성(Trusty dispatcher)은 Android 17 tree로 빌드하지 않았다. (같은 날 해결, 아래 절) Gatekeeper HAL과 `storageproxyd`가 Android 16 prebuilt인 것, `src/trusty`의 이전 git object와 `prebuilts/rust` 1.82, `build/trusty-hafnium-a16`.

### 2026-12-15 — Gatekeeper HAL과 `storageproxyd`도 Android 17로, 잠금 해제 시험

사용자 지시: Android 16 prebuilt로 남은 둘과 CTS의 잠금 해제 실패를 먼저 한다. 쓰지 않는 빌드 결과와 이전 git object를 지워 6 GB를 확보한다. 구성은 `architecture.md` 3절 "Trusty를 Android 17 release로" 끝 문단.

- **결과**: Gatekeeper HAL과 `storageproxyd`를 Android 17 소스에서 AOSP 빌드 없이 만든다(`scripts/gatekeeper_storage_build.sh`, 5초). 기기에서 쓰는 library가 `libbinder_ndk`, `liblog`, `libdl`, `libc`뿐이라 odm에 넣던 Android 16 library 여섯을 뺐다. 새로 만든 기기에서 `trusty_hals_test.sh --reboot` 19항목 통과, CTS Keystore module은 전과 같은 통과 1,350, 실패 15다(`logs/339_a17_gatekeeper_storage_and_unlock_test.log`).
- **잠금 해제 시험**: Trusty 쪽 문제가 아니다. 시험은 PIN과 Enter를 보낸 뒤 5초 안에 잠금이 풀리기를 기다린다. 그런데 SystemUI는 frame 하나에 평균 2~4초, 입력 하나에 3~8초가 걸린다. 그래서 잠금이 늦게 풀리거나 PIN 숫자가 빠진 채 Enter가 처리된다. PIN 확인(Gatekeeper 포함)은 0.85~1.33초다. animation을 끄거나 해상도를 반으로 줄여도 실패했다. guest의 화면을 host에서 그리지 않는 한(2026-12-13 결정으로 하지 않음) 이 기기에서는 통과하지 않는다.
- **정리**: `build/trusty-hafnium-a16`(2.0 GB)과 `src/trusty/prebuilts/rust`(1.82, 2.4 GB)를 지웠다. `src/trusty`에서는 대부분이 쓰이지 않는 object인 pack만 다시 만들었다(1.4 GB 확보, 다시 쓴 양 약 0.1 GB). 모두 약 5.8 GB다. 쓰이지 않는 object가 0.5 GB 더 있지만, 그 pack 넷(`prebuilts/misc` 등)은 2.9 GB를 다시 써야 해서 두었다.
- **알아 둘 것**:
  1. `trusty_hals_test.sh`의 SELinux 검사는 `dmesg`만 봤다. logd의 auditd가 뜬 뒤의 거부는 logcat에만 있어서 놓쳤다. 이제 둘 다 본다. `storageproxyd`의 거부 셋은 알려진 것으로 둔다: GSI 표시 검사, `fs_ready` property(Android 16판도 같았다), Android 17판의 vold 조회(거부되면 이전처럼 `/proc/mounts`를 본다). stock 정책은 바꾸지 않는다.
  2. Android 17에서 `fs_mgr`는 `system/core` 밖(`platform/system/fs/fs_mgr`)으로 옮겨졌다.
  3. Soong의 전역 flag(C `gnu23`, C++ `gnu++23`, 경고 예외)를 주지 않으면 `libbase`가 컴파일되지 않는다.
- **남은 것**: attestation(14개). S4 구성은 Android 17 tree로 빌드하지 않았다.

### 2026-12-15 — security VM 계획의 P0, P1a, P2: hypervisor 속성, pvmfw, VM과 TEE 사이

사용자 지시: "pKVM이 pVM으로 security VM을 띄우는 것을 조사하고, 지원 계획 세우자"(계획: `reports/pkvm_security_vm.md`). 결정: KeyMint는 VM으로, pvmfw는 P1a로 시작, 이미지와 launcher는 Android 표준(같은 문서 7절).

- **P0**: LK가 kernel을 EL2로 넘길 때 bootconfig에 `androidboot.hypervisor.{version=pkvm, vm.supported=1, protected_vm.supported=1}`를 넣는다(`board_add_hypervisor`, AVF `docs/abl.md`). 새로 만든 기기에서 `vm info`가 "Both protected and non-protected VMs are supported."
- **P1a**: `scripts/pvmfw_build.sh`가 이 Android build의 `pvmfw.bin`에 설정 데이터(v1.0)를 붙인다. DICE handover는 open-dice(Trusty tree)로 공개 시험 UDS 위에 한 층을 만든다(`android/pvmfw/dice_handover.c`, Android profile, Ed25519, mode debug). root로 `hypervisor.pvmfw.path`를 가리키면 `vm run-microdroid --protected`가 pvmfw의 AVB 검증("Successfully verified a debuggable payload")을 거쳐 "Hello Microdroid"까지 가고, microdroid_manager가 pvmfw가 넘긴 DICE로 payload DICE를 만든다. kernel 1 byte를 바꾸면 pvmfw가 거부한다("Failed to verify the payload"). 기록: `logs/340_pvmfw_dev_path.log`.
- **P2** (같은 날): Trusty test VM(`vm-arm64-test-userdebug`)을 AOSP 규칙대로 서명해 ELF로 만들고(`scripts/trusty_vm_build.sh test`), `vm run --tee-services guest_ffa_tee_service`로 띄워 Android에서 vsock으로 시험한다(`scripts/trusty_vm_test.sh`). VM → pKVM guest FF-A → EL3 → Hafnium → Trusty SP(0x8001)의 virtio-msg device 경로로 TEE의 AuthMgr-BE, device state, hwcrypto, secure storage, TIPC 시험 server에 닿는다. 다섯 묶음 88개 모두 통과, 그 뒤 TEE HAL 시험도 통과(`logs/341_trusty_test_vm.log`). 플랫폼(pKVM, Hafnium, firmware) 수정은 필요 없었다. TEE에 TIPC 시험 server TA를 넣었고, test VM의 vintf TA가 쓰는 `platform/test/vts-testcase/hal`을 `scripts/trusty.lock`에 더했다(Trusty manifest는 2025-03에 멈춰 이 repo가 없다).
- **알아 둘 것**:
  1. `hypervisor.pvmfw.path`는 system 쪽 build.prop만 정할 수 있다(`system_internal_property_type`). vendor·odm에서는 안 된다. P3에서 `system_ext`를 다시 만들 때 넣고, 그때까지는 부팅마다 root로 `setprop`한다.
  2. P0 뒤로 Android 17의 AppSearch가 자체 VM(`isolated_storage_service_vm`, 일반 VM, 96 MiB, 1 vCPU)을 띄운다. `sys.boot_completed` 10초 뒤에 시작해서 처음 3분 반에 CPU 1분, 그 뒤로는 0.4 %, RSS 99 MB다. launcher 시간에 미치는 영향은 번갈아 재지 않았다.
  3. `nohup`으로 띄운 `vm`(su)은 뒤에 root로도 `kill`이 EPERM이었다(SELinux 거부 기록 없음, 원인 미확인). `trusty_vm_test.sh`는 VM을 자기 shell의 자식으로 두고 끝에 멈춘다.
  4. AOSP의 `gen_signed_vm_assembly_file.sh`는 `xxd -c 0 -i <file>` 출력에 기대는데, host의 xxd는 C 선언을 붙여 조립되지 않는다. 같은 section 내용을 `.incbin`으로 만든다.
  5. 처음 TEE를 다시 빌드할 때 기기를 먼저 멈추지 않아, 기기가 쓰는 `host_tools/lib/libc++.so`가 빌드 중에 다시 쓰였다. 그 기기는 곧바로 지우고 새로 만들었다.

### 2026-12-15 — security VM P3: KeyMint·Gatekeeper를 security VM으로

결정(사용자): KeyMint는 VM으로, 이미지와 launcher는 Android 표준. 계획과 진행은 `reports/pkvm_security_vm.md` 5절 P3.

- **빌드**(모두 AOSP 빌드 없이, Android 17 release 소스): payload `scripts/trusty_vm_build.sh security`, launcher와 `system_ext` KeyMint HAL `scripts/security_vm_android_build.sh`(Rust), TEE hwcrypto HAL `scripts/hwcrypto_hal_build.sh`(C++, 기기의 vendor libbinder와 platform libc++ ABI). 이미지 `scripts/trusty_hals_build.sh vm`: `system_ext`를 ext4로 다시 만들고(원래 파일 159개의 소유자·권한·label이 기기와 같음, `logs/344`) `vbmeta_system`을 다시 서명, odm에 VM의 서비스 선언(accessor)과 hwcrypto HAL, launcher를 `/data` 전에 시작하는 init 파일. 띄우기: `MSOC_TRUSTY_HALS_OUT=$PWD/build/android-secvm scripts/s1_launch.sh`(Cuttlefish의 KeyMint·Gatekeeper package 선택을 `none`으로).
- **결과**(`logs/345_security_vm_device.log`): 부팅 완료. VM이 TEE에 DICE로 인증되고 accessor 여섯을 낸다. `trusty_hals_test.sh`의 KeyMint(키 생성, 서명·검증)와 Gatekeeper(PIN 설정, 맞는 PIN, 틀린 PIN, RPMB 기록) 항목 통과. 동시 사용 시험에서 멈춘다(아래 2).
- **고친 것**:
  1. LK: Cuttlefish가 bootconfig의 `key:=value`(덮어쓰기)를 원래 줄보다 앞에 쓰면 kernel이 bootconfig 전체를 버려 recovery로 부팅한다. LK가 덮어쓰기를 풀어 한 번만 쓴다.
  2. 정책: Cuttlefish의 `system_ext` 정책에는 AOSP 참조 기기(`device/generic/trusty`)의 규칙 일부가 없다(VM의 FF-A, KeyMint accessor 등록, keystore·gatekeeperd·KeyMint HAL이 launcher를 부르는 것). CIL로 더하고 hash를 다시 써서 init이 부팅 때 정책을 컴파일한다(약 6.5초). 참조 기기에 없는 것 하나: servicemanager가 KeyMint HAL을 되부르는 것.
  3. `/data`의 metadata 암호화 키를 vold가 keystore·KeyMint로 지킨다. init은 `/data`를 올리는 동안 서비스 시작 요청을 처리하지 않으므로, VM이 그 전에 떠 있어야 한다. launcher를 `post-fs`에 띄운다(porting guide는 KeyMint를 쓰지 않는 FBE를 전제한다).
  4. VM KeyMint의 `deleteAllKeys`가 새 기기에서 secure deletion 파일이 없다고 영원히 다시 시도했다. TEE판처럼 없는 파일은 지운 것으로 본다(`patches/trusty-trusty-user-app-keymint`).
  5. Gatekeeper의 auth token 키는 TEE hwcrypto의 shared secret이다. keystore가 `ISharedSecret/hwcrypto`로 맞추므로 TEE hwcrypto HAL이 필요했다.
- **동시 사용 멈춤**(`logs/346_security_vm_concurrent_hang.log`): KeyMint·PIN을 여러 줄 함께 돌리면 VM의 vCPU 하나가 계속 돌고 요청이 멈췄다. FF-A notification(VM↔TEE poll)과는 관계가 없었다. QEMU gdb stub(`QEMU_GDB`, `scripts/cpu_pcs.py`, `scripts/lk_threads.py`)으로 VM thread와 virtqueue, host vhost-vsock 값을 읽어 보니, VM↔Android vsock(virtio PCI)의 TX 알림이 RX queue 주소로 가서 사라졌다. Trusty virtio crate의 `notify(&self)`가 RX·TX thread에서 함께 불리며 공유 register `queue_select`를 쓰기 때문이다. queue별 offset을 설정 때 읽어 두게 고쳤다(`patches/trusty-external-rust-android-crates-io`, Linux와 같은 방식). 재현 부하(KeyMint 다섯 줄 + PIN 두 줄)가 고치기 전에는 첫 회에 멈췄고 고친 뒤에는 10회 통과.
- **`--reboot` 시험** 통과: 재시작 뒤 잠긴 사용자를 PIN이 연다(VM의 KeyMint·Gatekeeper 상태가 RPMB로 남는다).
- **부팅 시간**(`logs/348_security_vm_boot_time.log`, 번갈아 재부팅): TEE 109.3·109.0초, VM 138.3·152.7초. 차이는 부팅 때 정책 compile(+6초)과 VM 시작·`/data` 대기(+17초)가 대부분. KeyMint 5회 TEE 5.7초, VM 9.3 ~ 11.0초.
- **CTS Keystore**: VM 구성에서 KeyMint 연산 하나가 0.25초쯤이라 모듈 전체가 몇 시간 걸려 81분에서 멈췄다(남은 log의 약 400개 실패 없음). 연산 지연을 줄인 뒤 다시.
- **다음**: `reports/pkvm_security_vm.md` 6절 "다음 단계": P3 정리(virtqueue 순서, busy-wait, 정책 precompile, 연산 지연과 CTS) → P4(Secretkeeper, VTS) → P1b → P5.

### 2026-12-16 — security VM P3 정리, P4 VTS 시작

사용자 지시: "P3, P4를 끝까지 진행하자". 결과와 남은 것은 `reports/pkvm_security_vm.md` 6절.

- **재부팅이 가끔 recovery로**(`logs/349_security_vm_boot_wait_policy.log`): VM KeyMint가 boot 값을 받기 전에 vold가 `/data` 키를 읽으면 실패한다(AOSP에도 신호 없음, TODO b/357821690). HAL이 값을 보낸 뒤 `trusty.security_vm.keymint.ready`를 세우고 init이 late-fs 전에 기다린다. `storageproxyd`는 post-fs로 당긴다(없으면 VM KeyMint가 준비되지 못해 init이 영원히 기다렸다).
- **정책 precompile**: host `secilc`(`scripts/secilc_build.sh`)로 odm의 `precompiled_sepolicy`를 다시 만든다. stock 정책을 바이트까지 재현하는 것을 빌드마다 확인. init 1→2단계 9초 → 2.5초.
- **virtqueue 순서**(crate patch `0002`), **crate 복사본** 687 MB → 38 MB(link).
- **VTS**(`scripts/vts_build.sh`, `vts_run.sh`, `logs/350_vts_security_hals.log`): 공개 VTS가 없어 소스에서 빌드. SecureClock 2/2, SharedSecret 7/7(1개는 VSR 27Q2 이상 전용으로 skip), Gatekeeper 14/14.
- **VTS 보정**(`logs/350`): RKP는 loader DICE 인증서에 security version과 RKP VM marker를 넣어 15개 → 8개 실패(남은 8개는 release의 open-dice가 쓰는 profile "android.18"이 vendor API 202604의 허용 범위 android.14~16 밖). KeyMint는 release처럼 frozen 빌드(V5를 보고)로 맞추고 VM TA가 V5를 받는다(`patches/trusty-hardware-interfaces/0001`, `trusty-trusty-user-base/0001`, `trusty-trusty-user-app-keymint/0002`). AuthTest timeout 2개는 Gatekeeper verify가 secure storage 쓰기로 약 5초 걸려서다. SecureClock은 왕복 지연(50~130 ms)이 허용치 100 ms 근처라 가끔 실패.
- **동시 사용 중 멈춤 둘**(`logs/351`): Hafnium IPI 목록 경쟁으로 panic(`patches/trusty-external-hafnium/0003`). 고친 뒤 VM→TEE vsock의 TX 버퍼를 TEE가 쓰지 않아 85분 멈춘 일이 한 번 있었다(원인은 TEE 안, 미확정). VM driver가 500 ms마다 다시 알리고 log를 남긴다(crate patch `0003`). 그 뒤 15라운드 통과, 경고 0.
- **KeyMint VTS 멈춤**(`logs/352`): VM KeyMint TA의 연결 한도 5(포트 5개 공용)에 걸려 RkpAttestation 테스트가 RKP 연결을 기다렸고, Linux가 timeout 뒤 RST 없이 다시 시도한 요청이 VM vsock에 쌓여 30분 뒤 VM kernel heap이 바닥나 panic. 한도 16(`patches/trusty-trusty-user-app-keymint/0003`), TIPC가 10초 안에 받지 않은 요청은 VM과 TEE의 vsock이 정리한다(`patches/trusty-external-trusty-lk/0001`).
- **Secretkeeper**: 선언하면 virtmgr가 Microdroid VM에 rollback 보호를 넘기고 VM은 bootloader가 pvmfw reference DT에 넣은 Secretkeeper 키를 요구한다. TA 키는 부팅마다 새로 만들어지므로 bootloader가 TA에 물어야 하는데, 이 플랫폼의 bootloader는 FF-A를 부르지 않는다(4절 S5의 5번). 그래서 P1b(bootloader의 pvmfw 적재)와 함께 한다.

### 2026-12-17 — security VM P4 마무리: TEE 정지, CTS·VTS 비교, 호출 시간

- **TEE 영구 정지**(`logs/353`): VM 구성 CTS가 두 번, 부팅 후 약 1.8시간에 멈췄다. Hafnium이 FFA_NOTIFICATION_INFO_GET으로 보고한 vCPU는 그 vCPU가 interrupt를 받기 전에는 다시 보고하지 않는데, Trusty는 interrupt를 받지 않고 대기로 돌아갈 수 있다. 대기에 들어갈 때 다시 보고하게 고쳤다(`patches/trusty-external-hafnium/0004`). 그 뒤 CTS 9시간 25분 동안 정지 없음.
- **비교**(`reports/pkvm_security_vm.md` 5절 P4 결과): CTS Keystore VM 1,344 / 21, TEE 1,350 / 15. 같은 15건에 더해 시간 제한 6건(고정 5). VTS는 기능상 실패가 두 구성이 같거나 각자의 미설치 항목(TEE: attestation ID, VM: AuthTest 시간)이다. TEE 구성의 RKP avf는 pvmfw가 없어 멈춘다(P1b에서 해결).
- **호출 시간**(`logs/354`, `scripts/security_vm_lat_trace.sh`, `vcpu_time.py`): key blob을 여는 호출 266 ms 중 107 ms가 userdebug payload의 DEBUG 줄 하나(UART, 글자마다 crosvm까지 exit 2회), 103 ms가 TEE hwcrypto와 VM의 10 ms poll 대기. 12-16 기록의 "DEBUG log는 드러나지 않는다"는 틀렸다.

### 2026-12-17 — security VM P1b: bootloader가 pvmfw를 pKVM에, DICE·Secretkeeper key는 TEE에서

사용자 지시: "1번 진행하자"(P1b). 설계와 결과: `reports/pkvm_security_vm.md` 5절 P1b, 기록 `logs/355`.

- **pvmfw**: LK가 `pvmfw` 파티션을 AVB로 검증해 `0x9a000000`(2 MiB)에 두고 설정 데이터 v1.2를 붙여 `reserved-memory`로 pKVM에 넘긴다. `hypervisor.pvmfw.path`와 odm의 pvmfw 이미지는 뺐다.
- **DICE**: LK 안에서 open-dice로 pvmfw 인증서를 만든다(`bootloader/lib/dice`, Ed25519는 ring crate의 C 코드). 출발점은 TEE hwbcc의 CDI다.
- **TEE 세션**: AOSP `ql-tipc`를 FF-A 1.2로 고쳐 부팅마다 한 번(56 ms): hwbcc DICE, Secretkeeper key, hwbcc 권한 회수, 정리. 6절의 부트로더 FF-A 규칙을 이것으로 바꿨다.
- **Secretkeeper**: TEE에 TA, odm에 HAL(두 구성). key는 pvmfw reference DT로. Microdroid가 비밀을 Secretkeeper에 저장한다.
- **고친 것**: Trusty의 호환 VM(client 0)과 host VM 충돌(`patches/trusty-trusty-kernel/0001`), reference DT의 RoT(VM KeyMint가 DT에서 받고 HAL의 `vm_rot_nonsecure` 끔), unlocked 기기의 verified boot key(`trusty-trusty-user-app-keymint/0004`), Secretkeeper HAL을 필요할 때 시작, TEE의 sample TA 4개 제외(boot storage slot 12.5 MiB).
- **시험**: 두 구성 모두 `scripts/pvmfw_test.sh`(Microdroid, Secretkeeper, 변조 거부)·`trusty_hals_test.sh` 통과. VM 구성 KeyMint attestation VTS 통과, RKP VTS는 12-16과 같은 8건 실패(profile). TEE 구성 RKP는 avf가 멈추지 않고 6건 실패(manufacturer 5건, AVF와 TEE KeyMint의 UDS 비교 1건: sample hwbcc가 chain을 주지 않음).

### 2026-12-17 — security VM P5a·b·c: TEE KeyMint의 RoT, attestation provisioning

사용자 지시: "P5a, P5b, P5c 까지 진행하자." 설계와 결과: `reports/pkvm_security_vm.md` 5절 P5, 기록 `logs/356`.

- **RoT**: LK의 TEE 세션이 KeyMint TA에 `SetBootParams`·`ConfigureBootPatchlevel`을 보낸다(`ql-tipc` keymaster, `patches/trusty-external-trusty-bootloader/0002`). TEE용 vendor HAL은 nonsecure 없이 빌드한다. 세션 97 ~ 109 ms.
- **provisioning**: AOSP 도구(`scripts/attestation_tools_build.sh`, VM용 `keymint_provisioning_tool`)와 AOSP test keybox. `scripts/attestation_provision.sh`, 기기당 한 번, 넣은 뒤 재부팅(두 구성 모두). VM의 ID는 Android 17 설정대로 system_ext HAL이 넣는다.
- **RKP-only 해제**: odm `build.prop`에 `remote_provisioning.tee.rkp_only=0`(RKP 서버 없음).
- **시험**: TEE 구성 KeyMint VTS 실패 0(전 3), RKP 2(전 6), CTS Keystore 1,362 / 3(전 1,350 / 15; 남은 attestation 2건은 locked 기기 조건). VM 구성 KeyMint attestation VTS 0 실패, RKP는 P1b와 같은 8건(profile), CTS attestation class 3개 24 / 2(TEE와 같음). `scripts/trusty_hals_test.sh --reboot` 두 구성 통과(TEE 구성에 bootloader RoT 항목 추가).
- **남은 것(P5d)**: DICE의 뿌리와 lock 상태를 RoT 블록 모델로.

### 2026-12-17 — 점검, 부팅 시간, QEMU의 곱셈 오류

사용자 지시: "지금까지 진행내용 확인, 간단한 오류 발견하면 바로 수정", "부팅 시간 측정하고, 최적화 여부 탐색", "문서 update". 기록 `logs/357`.

- **QEMU 계산 오류**(`patches/qemu/0012`): v11.1.0의 TCG가 "1 × 값"의 상위 64비트를 틀리게 냈다. 부팅 뒤 `mediaextractor`가 몇 분 동안 crash를 되풀이한 원인이다. upstream 수정 4개를 backport했다. 확인은 `scripts/tcg_mul_check.c`.
- **VM 구성 부팅**: zygote까지 52.8 → 49.0초, `sys.boot_completed` 129.5 → 124.7초(빠른 쪽 평균). VM console의 16550A FIFO 사용(`patches/trusty-trusty-kernel/0002`, 글자당 0.69 → 0.43 ms), launcher를 `early-fs`에 시작. KeyMint 5회 6.8 ~ 8.0초(12-15: 9.3 ~ 11.0초).
- **부팅 시간은 두 무리로 갈린다**: 구성과 관계없이 zygote → 완료가 74 ~ 79초 또는 86 ~ 90초다. Android가 첫 activity를 overlay 설정 변경 때문에 다시 띄우는데, 시점이 겹치면 11초가 걸린다(사전 빌드 framework의 경쟁). 비교는 zygote까지로 하고, 완료 시각은 같은 무리끼리 본다.
- **provisioning 정정**: VM 구성도 넣은 뒤 재부팅해야 한다. TA가 인증서 chain을 처음 읽은 것으로 계속 쓰기 때문이다. keybox의 EC key는 software fallback의 것과 다르다(`logs/356` 6절을 바로잡음).

### 2026-12-19 — security VM의 KeyMint 호출 시간

사용자 지시: VM 구성의 호출 지연을 줄이고, 성능에서 더 줄일 수 있는 것을 찾아서 진행. 기존 동작이 깨지면 안 된다. 기록 `logs/361_security_vm_call_time.log`, 측정 `scripts/security_vm_perf.sh`.

- **원인** (12-17 기록의 `createOperation` 한 번): VM console이 글자마다 crosvm까지 나감(66 ms), VM의 virtio-msg driver가 TEE가 packet을 받을 때까지 TEE가 쓸 CPU에서 돌며 기다림(응답마다 8 ~ 17 ms), Trusty kernel이 exception마다 ID register를 읽어 hypervisor로 trap(TEE 485회, VM 150회), TEE console이 글자마다 SMC(172회), VM이 vsock buffer마다 page를 공유했다 해제(hypercall 69회, TRNG 34회).
- **한 것**: VM console을 virtio-console로 한 줄씩, ID register는 한 번만 읽음, TEE console은 SMC 하나에 24자, 공유 page 재사용, driver는 기다리는 동안 1 ms씩 잠. Trusty patch 7개(`patches/README.md`). log 내용과 양은 그대로다.
- **결과**: `createOperation` 195 → 121 ms(TEE 구성 11.7 ms), VM 시작 뒤 첫 연결 승인 7.4 ~ 8.4 → 4.8 ~ 5.1초, VTS KeyMint 2시간 2분 → 23분(실패 2 → 0: 시간 제한 두 건). VM 구성 부팅은 zygote까지 49.0 → 44.1초, `sys.boot_completed` 124.7 → 118.3초(빠른 쪽 평균), launcher 204 ~ 208 → 190 ~ 197초. TEE 구성은 zygote 34.9초로 그대로다.
- **생긴 문제와 수정**: 재부팅 한 번이 끝나지 않았다. AuthMgr-BE는 연결을 넘기려고 HAL을 부르고 HAL은 client를 처리하는 중에 BE를 부르는데, 둘 다 thread가 하나다. VM이 빨라지면서 KeyMint TA의 첫 hwcrypto 요청과 Gatekeeper 연결의 handover가 겹쳤다(12-18에는 0.7초 떨어져 있었다). BE가 HAL을 2초까지만 기다리고 실패를 돌려주면 FE가 다시 요청한다(`patches/trusty-trusty-user-app-authmgr/0001`, `trusty-frameworks-native/0001`). 겹침을 일부러 만든 build에서 4회 모두 다시 요청해 부팅했다. 최종 build의 부팅 13회 중 1회 겹쳤고, 2.2초 뒤 다시 요청해 승인됐다.
- **남긴 것**: BE가 HAL을 아예 기다리지 않는 handover(유지하는 세션 + oneway)는 BE와 HAL 사이 protocol이 바뀌어 하지 않았다. TEE의 timer trap(호출당 156회), VM↔TEE의 10 ms poll은 그대로.
- **회귀**: 두 구성 모두 `trusty_hals_test.sh --reboot`, VTS(KeyMint 313 통과·실패 0, Gatekeeper, SharedSecret), VM 구성의 `pvmfw_test.sh`, `trusty_vm_test.sh` 통과. RKP는 전과 같은 8건, SecureClock은 전처럼 간헐 실패(11회 중 3회).

### 2026-12-19 — 회귀 시험 묶음 `scripts/regress.sh`

사용자 지시: 회귀 시험과 반복 부팅 감시를 한 번에 돌리는 script, full 말고 빠르게 확인하는 크기도.

- **크기**: `sanity`(2분, 재부팅 없음: 이번 부팅의 console log, KeyMint 호출 10회와 중앙값 상한, `trusty_hals_test.sh`, launcher), `full`(VM 구성 35분, TEE 구성 20분: 재부팅 뒤 PIN 해제, `pvmfw_test`, `trusty_vm_test`, VTS 5종 추가), `boots [n]`(재부팅마다 시간, 완료와 launcher, log, KeyMint key 하나. 끝나지 않는 부팅은 log를 남기고 멈춤). `--launch vm|tee`는 그 구성으로 device를 새로 만든다.
- **세지 않는 실패**: RKP는 구성별로 알려진 목록(VM 8, TEE 2)과 비교해 새 실패만, SecureClock은 3회 중 1회 통과면 통과.
- **확인**: 두 구성에서 `full` 통과(VM 34분 42초, TEE 23분 32초), 상한을 낮춘 실패 경로, 제한 60초로 만든 멈춘 부팅 경로.
- **본 것**: 막 부팅한 device는 약 5분 동안 바빠서 호출 시간이 두 배까지 나온다(VM 구성 214 ms, TEE 31 ms). 호출 시간을 재기 전에 guest의 load average가 1.5 아래로 내려오기를 기다린다.

### 2026-12-18 — AuthMgr의 연결 승인 기록

사용자 지시: AuthMgr가 개입해 Trusted HAL의 첫 요청이 들어가는 과정을 같은 방식으로 기록하고 page로. 기록 `logs/360_authmgr_connection_trace.log`.

- **방법**: 실행 중인 device에서 security VM을 다시 시작해 기록한다(`scripts/rtrace/run_authmgr.sh`, `rtrace_app vmboot`). 1단계는 AuthMgr-FE가 시작할 때만 실행하기 때문이다. 세 번 반복.
- **결과**: FE ↔ BE 통신은 1단계(VM 부팅, 92 ~ 232 ms)와 2단계(TA가 Trusted HAL 연결을 새로 열 때, 689 ~ 991 ms)에만 있다. BE가 연결을 HAL에 넘기면서 client sequence number를 주고, HAL은 이후 그 번호로 BE에 조회한다. KeyMint TA의 storage 연결은 VM 시작 뒤 첫 `begin`에서 열려, 그 `createOperation`은 1.9초가 걸린다(평소 약 235 ms). page `overview/authmgr/`.
- **본 것**: 2단계 시간의 대부분은 VM의 log 출력이다(첫 `createOperation`에서 FE 554 ms, KeyMint TA 608 ms). 손대지 않았다.
- **주의**: 기록 뒤 keystore2를 다시 시작한 상태가 되므로 device를 재부팅한다.

### 2026-12-17 — KeyMint 서명 왕복의 EL별 기록

사용자 지시: Android 시험 앱 → VM KeyMint → TEE까지 갔다 오는 과정을 함수 단위·EL별로, WebGL page로. 기록 `logs/359_keymint_round_trip_trace.log`.

- **도구**: QEMU TCG plugin(`scripts/rtrace`, wrapper의 `QEMU_PLUGIN`), keystore2를 NDK binder로 부르는 시험 앱, 기호를 붙이는 `analyze.py`. 서명 연산 구간만 기록한다.
- **결과**: TEE를 호출하는 것은 begin뿐이다. KeyMint TA가 TEE에 RPC 5회를 보내 root KEK를 받는다(`deriveDicePolicyBoundKey` 2회, `deriveKey` 1회, descriptor 조회 2회). VM의 FF-A direct request는 모두 virtio-msg 알림이고 data는 공유 메모리의 virtqueue에 있다. page `overview/roundtrip/`.
- **정정**(같은 날, `logs/359` §6): "VM이 FF-A로 TEE의 답을 가져간다"는 틀렸다. page를 component × EL 배치와 호출 표로 다시 만들었다.
- **본 것**: VM KeyMint의 DEBUG log 한 줄이 글자마다 VM 밖으로 나가 기록상 createOperation의 28%. 손대지 않았다.

### 2026-12-17 — QEMU v11.1.4, patch 정리

사용자 지시: "QEMU v11.1.4로 올리자. 모두 확인되면 github 올리는 patch도 정리하고 알려줘". 기록 `logs/358_qemu_11.1.4.log`.

- **QEMU**: v11.1.0 → v11.1.4. `patches/qemu/0011`, `0012`는 그 version에 들어 있어 뺐다. 나머지 10개는 내용이 같고 새 기준으로 다시 만들었다. `0002`는 v11.2.0에만 있어 남긴다.
- **시험**: 변조 시험, smoke, Trusty driver, pvmfw(두 구성), HAL(두 구성), VTS, TEE 구성 CTS Keystore 1,362 / 3. 실패는 v11.1.0 때와 같은 것뿐이다.
- **patch 정리**: 목록 `patches/README.md`(기준 version, upstream 상태). 설명이 없던 14개에 이유를 적었다. 소스를 다시 받는 script가 이미 patch된 tree에서 멈추던 것과, 다른 version의 소스에 patch를 얹으려던 것을 고쳤다(`scripts/src_fetch.sh`).

### 2026-12-15 — QEMU: store-release 뒤의 load-acquire 순서 (`patches/qemu/0011`)

위 조사에서 VM의 virtqueue code가 Release store 뒤 Acquire load에 기대는 것을 보고 시험했다. Arm은 `STLR` 뒤의 `LDAR`을 순서대로 보이게 한다(RCsc). QEMU translator는 store 앞에만 barrier를 두어, x86 host에서 C11 `seq_cst` store buffering 시험(`scripts/sb_litmus.c`)의 금지된 결과가 200,000회 중 114,336회 나왔다. upstream에 같은 보고(issue #4872)와 수정 series(2026-11 target-arm.next)가 있어 그 방식대로 store 뒤에 full barrier를 더했다. 고친 뒤 0회(`logs/347_qemu_store_release_ordering.log`). C·C++·Rust의 `seq_cst` atomic과 unlock 뒤 lock 순서가 이것에 기댄다.

### 2026-12-20 — memory map을 Exynos 2600 기준으로, always-on sub-system 뼈대 (M0 ~ M2)

사용자 지시: "M2까지 자동 진행하자". 계획 `reports/subsystem_apm_plan.md`(7절에 진행과 계획에서 달라진 것), 기록 `logs/362_msoc_exynos2600_map_subsys.log`, 구성 `architecture.md`.

- **한 것**: `msoc`의 주소를 Exynos 2600 기준으로(GIC, UART, PMU_ALIVE, chip ID, `virt` 장치는 `0x4000_0000`대), AP CPU의 affinity를 `0x<n>00`으로, APM0(M55 2개)과 ASM(M55 1개), mailbox 2개, tick counter, PMU의 core run 제어. QEMU patch `0011`.
- **결과**: 두 구성에서 sanity 통과, 부팅 시간은 전과 같은 범위(VM 구성 launcher 195 ~ 200 s, 전 200 ~ 210 s). reset 상태의 M core는 부팅 시간에 영향 없음.
- **알아 둘 것**: Hafnium의 make는 `-D` 값이 바뀌어도 다시 compile하지 않는다(object를 지우고 build). 주소를 옮긴 뒤에는 `-d unimp` log로 예전 주소를 쓰는 곳을 찾는다. 기준 SoC를 바꾸면 시험 program의 기대값(`msoc_test`의 chip ID)과 `overview/lab` 기록도 같이 바꾼다.
- **시험**: `scripts/subsys_test.sh`(시험 머신 40항목), `--full`(전체 머신 42항목).
- **남은 것**: M3(ESCA v3 firmware)부터는 사용자 확인 뒤. SPI 256개 한계는 RoT 단계에서.

### 2026-12-20 — ESCA v3: firmware, EPBL의 적재, kernel driver (M3 ~ M6)

사용자 지시: "M3 부터 Android Home 까지 이어서 진행하자". 계획 `reports/subsystem_apm_plan.md`(7절), 기록 `logs/363_esca_v3_firmware_driver.log`, 구성 `architecture.md`.

- **한 것**: ESCA v3 firmware(`subsys/esca`, 두 layer), boot storage slot 2개와 EPBL의 검증·적재·reset 해제, device tree node, vendor ESCA v3 driver를 GKI module로(`modules/esca`, 부팅 때 적재), 시험 module과 program.
- **결과**: 두 구성에서 Android Home, sanity 통과(IPC 시험 포함). IPC 왕복 평균 약 150 µs, timeout 0. 부팅 시간은 전과 같은 범위(VM 구성 launcher 194 ~ 198 s).
- **알아 둘 것**: QEMU는 M core와 그 NVIC를 머신 reset 때만 reset한다(core는 board가 요청해야). sub-system의 reset 선은 모델이 직접 처리한다. `exynos-esca.ko`는 내리면 안 된다(notifier가 남는다. `module.conf`의 `KEEP=1`). vendor_boot set을 다시 만들면 `build/android-trusty`, `build/android-secvm`도 다시 만든다.
- **시험**: `scripts/subsys_test.sh esca`(49항목, 속도 단계 시험이 더해진 뒤 53항목, 기기 없이), `scripts/ko_test.sh msoc_esca_test`(기기, sanity에 포함), 변조 시험 26건. kernel module을 기기 없이 보려면 `ANDROID_SET=<vendor_boot set> scripts/lk_run_standalone.sh`.
- **남은 것**: plugin(DVFS부터), 속도 단계, RoT sub-system(시작 전에 인터뷰).

### 2026-12-20 — sub-system core를 512 MHz 단계로

- **한 것**: core별 속도 단계(QEMU patch `0012`, 1 / 2^n). sub-system core 3개는 단계 3(512 MHz) 고정, AP core는 최고 속도 그대로. 머신 option `subsys-speed-shift`. 구조와 한계는 `architecture.md` 3절.
- **결과**: 같은 busy loop가 단계 1에서 2.1배, 단계 3에서 6.4 ~ 7.6배. 기기(VM 구성) sanity 통과. IPC loopback 평균은 0.15 ms → 0.5 ~ 0.8 ms(연속 요청), timeout 0.
- **부팅 시간**: zygote까지 43 ~ 48 s로 같다. launcher까지는 6회 191 ~ 237 s(중앙값 208 s)로 직전 측정(194 ~ 198 s)보다 길었는데, 측정 중 host에서 다른 세션이 돌았고 교대 측정은 하지 않았다. sub-system core의 thread는 부팅 동안 CPU 시간 0초라 속도 단계가 개입하지 않는다.
- **찾은 것**: firmware가 STOP에 답한 뒤에 interrupt를 꺼서 답 직후의 요청을 받던 순서 문제. 속도를 낮추자 시험에서 드러났다. 답하기 전에 끄도록 고쳤다.

### 2026-12-22 — storage를 UFS로: 부팅, RPMB, FMP (1 ~ 4단계)

사용자 지시: "4번단계까지 계획을 다시 세우고, astra와 한번 리뷰하고, 구현 시작하자. Android Home이 뜰때까지 진행하는 거다." 계획과 단계별 진행 `reports/ufs_plan.md`, 구성 `architecture.md` 3절.

- **한 것**: MSOC의 UFS block(`msoc_ufs.c`, QEMU patch `0013` ~ `0017`), iROM부터 UFS boot unit으로 부팅, LK의 UFS driver, Galaxy S26의 host driver와 FMP를 GKI module로, disk 셋과 Trusty RPMB를 UFS로, `/data` 암호화를 FMP의 key slot으로(raw key).
- **결과**: Android Home까지 뜬다. storage 전부가 UFS이고 virtio-blk는 없다.
  - 두 구성 모두 `regress.sh sanity` 통과(KeyMint createOperation 중앙값 TEE 11.3 ms, VM 99.8 ms). PIN은 재부팅 뒤에도 유지된다(`trusty_hals_test.sh --reboot`). 변조 시험은 UFS와 flash에서, `STORAGE_SELECT=virtio`는 TEE 구성에서 통과.
  - 부팅(TEE 구성, 재부팅에서 launcher까지): UFS + FMP 183 ~ 190초, UFS + software 암호화 188 ~ 227초, virtio 183 ~ 188초(각 3회). zygote까지는 36.5 ~ 38.2 / 36.2 ~ 39.1 / 34.9 ~ 37.2초. VM 구성은 launcher까지 198 ~ 207초.
  - 암호화한 순차 쓰기 / 읽기(kernel만 띄운 시험): FMP 1,042 / 1,084 MiB/s, guest의 software 324 / 358 MiB/s.
  - 한도를 넘은 측정: VM 구성의 새 기기에서 첫 KeyMint 측정이 170.8 ms(한도 170)였다. 바로 이어 잰 120회의 중앙값은 111 ~ 128 ms다. 12-22 밤에는 KeyMint 580 ms(TEE), key 5개에 111초, FMP를 켠 부팅만 60초 느린 결과가 있었다. host에서 다른 작업이 끝난 뒤에는 번갈아 재부팅 6회, key 400개로도 재현되지 않았다. 원인을 따로 확인한 것은 아니다.
- **알아 둘 것**: UFS는 sector가 4096 byte라 wrapper가 overlay의 GPT를 다시 쓴다. RPMB 명령은 `CAP_SYS_RAWIO`가 필요하다. kernel은 HCE를 올리기 전에 key slot을 쓰므로 slot은 HCE가 내려갈 때 지운다. virtio로 돌아가려면 `config.sh`의 `STORAGE_SELECT=virtio`.
- **시험**: `scripts/ufs_test.sh`(기기 없이), `scripts/msoc_tamper_test.sh`(UFS와 flash), `scripts/regress.sh`.
- **남은 것**: 없음. 정리(6단계)는 2026-12-24에 끝냈고, MCQ와 queue별 SPI(5단계)는 선택 항목으로 미뤘다(`reports/ufs_plan.md` 7절).

### 2026-12-23 — FMP의 HW-wrapped key: Trusty의 FMP TA, AOSP `wrappedkey`

사용자 지시: "wrapping key를 설정하는 부분은 Trusty에 FMP TA를 만들어서 수행하자. 이건 결국은 RoT로 옮길거야", "HW-wrapped key 동작은 AOSP 표준에 따르도록 하자". 계획과 검토(Astra 6.3, Fable 5.2) `reports/fmp_wrapped_key_plan.md`, 구성 `architecture.md` 3절.

- **한 것**: FMP의 unwrap과 wrapping key register(`msoc_ufs.c`, `msoc_fmp_siv.c`, QEMU patch `0018`), FMP TA(`trusty/app/fmp`), TIPC client(`modules/fmp_kw`), UFS driver의 key 생성·준비 함수, `wrappedkey` fstab(`fstab.msoc.ufs`). 다른 root of trust는 그대로다.
- **결과**: 두 구성 모두 Home까지 뜨고, `/data`의 metadata key와 파일 내용 key의 평문이 normal world에 없다.
  - guest의 normal world RAM 4 GiB에서 slot에 든 key 4개를 검색: wrapped 0건(TEE, VM 구성 각각), 같은 검색이 raw key에서는 16건.
  - VTS `vts_kernel_encryption_test` 27개 통과. HW-wrapped 시험(`TestHwWrappedKey`, `kHwWrapped` 4개, `TestHwWrappedKeyCorruption`)이 실행됐다. 건너뛴 6개는 이전 방식(`wrappedkey_v0`)용이다.
  - `regress.sh sanity` 두 구성 통과, PIN을 건 재부팅 3회씩 정상.
  - 부팅(TEE 구성, 재부팅 3회): launcher까지 wrapped 187 ~ 192초, raw 180 ~ 194초. zygote까지 36.5 ~ 37.0초, 36.3 ~ 37.4초. 차이를 말할 수 없는 범위다.
  - TA 없는 firmware: `FMP has no wrapping key: -11`을 남기고 recovery로 간다. `STORAGE_SELECT=virtio`는 이전과 같이 부팅한다.
- **알아 둘 것**: 파일 이름 key는 kernel memory에 있다(AOSP의 표준 동작). storage 종류나 key 방식을 바꾸면 기기를 새로 만들어야 한다. `sda`, `sdb`의 순서는 부팅마다 다를 수 있어 시험은 unit 번호로 disk를 찾는다. Trusty project의 app 목록만 바꾸면 make가 다시 link하지 않으므로 `lk.elf`를 지우고 빌드한다.

### 2026-12-24 — 전체 회귀 시험과 QEMU의 dirty 표시 수정

- **찾은 것**: CTS 중 `rkpdapp`이 native crash. 메모리 시험(`tests/mem/memstress.c`)을 만들어 보니 swap된 page에 이전 내용이 돌아왔다. `FEAT_S1PIE`에서 clean page를 읽을 때 만든 TLB entry가 쓰기도 허용해 dirty 표시가 빠지는 QEMU의 문제다(수정 전 v11.1.4에서도 재현). `rkpdapp`의 crash가 이것 때문이라는 것은 경로가 맞는다는 추정이다.
- **한 것**: QEMU patch `0019`. `regress.sh`에 메모리 시험과 native crash 확인 추가. monitor의 `info cpus`가 sub-system core에서 QEMU를 abort시키던 것 수정(`msoc.c`), ESCA 속도 시험은 세 번 중 가장 짧은 값으로 비교.
- **결과**: 기기의 메모리 시험(40초)에서 잘못된 page가 211개에서 0개. Host 시험, 두 구성의 `regress.sh full`과 재부팅 3회, TEE 구성의 CTS Keystore(통과 1,362, 실패 3은 모두 알던 것) 통과. VTS 결과는 수정 전과 시험별로 같다.
- **VM 구성의 CTS Keystore**: 3시간 12분, 통과 1,359, 실패 6(12-17: 9시간 25분, 1,344 / 21). 3건은 TEE 구성과 같고 3건은 시간 제한이다: `importLargeNumberOfKeys_success_EC`, `_RSA`(4분에 1,200개 중 1,039, 999개), `testKeyguardLockAndUnlock`(단독으로 3회 중 2회 통과). `testLongMsgKat`은 46분 12초로 통과했지만 제한이 50분이라 host가 느리면 다시 실패할 수 있다.
- **속도**: 이전 QEMU와 번갈아 부팅해 차이 없음(host 속도가 같을 때 launcher까지 197, 201초와 199초).
- **알아 둘 것**: host가 몇 분씩 2 ~ 3배 느려질 때가 있다(WSL 안의 부하는 없었고 원인은 모른다). 그때 재부팅 중 Trusty가 1초 제한을 넘겨 panic하고(`unable to shutdown tx thread: -13`) 기기가 멈춘 적이 한 번 있다. 시간을 비교할 때는 host 속도를 함께 잰다.

### 2026-12-25 — bus error를 SError로 (QEMU patch `0020`)

사용자 지시: "ARM의 최신 ARMv9 manual도 확인해보자. 확인되면 SError 추가 진행하자." 구성과 근거는 `architecture.md` 3절 "Bus error".

- **확인한 것**: Cortex-A720 TRM은 store 전부와 Write-Back이 아닌 memory의 load를 비동기 external abort로 적는다. device register는 읽기도 SError다. Galaxy S26 source는 SError와 ITMON을 함께 다룬다.
- **한 것**: QEMU에 물리 SError(pending 상태, route와 mask, `ISR_EL1.A`, `ESB`와 `DISR_EL1`)와 CPU 속성 `async-ext-abort`. `msoc`의 AP core는 기본으로 켠다(머신 옵션 `async-abort`).
- **결과**: `scripts/serror_test.sh` 통과(SError 13경우, `async-abort=off` 2경우). host 시험 통과: sub-system 41건과 53건, 변조 32건(수정 전후의 QEMU 모두), UFS 시험. firmware부터 Android init까지의 단독 부팅에 bus error 0건(`-d int`): 정상 동작에서는 새 code가 하는 일이 없다.
- **기기 회귀 시험** (2026-12-26 새벽, 한가한 host): 두 구성의 `regress.sh sanity`가 **전 항목 통과**했고, patch로 느려지지 않았다.
  - KeyMint `createOperation` 중앙값: TEE 11.4 ms(한도 25), VM 107.3 ms(한도 170). `trusty_hals_test`: 18항목, 20항목 통과.
  - 수정 전 QEMU(`build/qemu-ab/old`)와 번갈아 3번씩 재부팅, 중앙값(전 → 후). TEE: `sys.boot_completed` 125.6 → 114.2초, launcher 189.8 → 189.3초. VM: 152.0 → 127.3초, 223.7 → 212.9초. 3회의 흩어짐이 커서(VM 수정 전 launcher 211 ~ 254초) 빨라졌다고 보지는 않는다. 12번 모두 console log에 timeout, panic, 연결 거절이 없다.
  - 2026-12-25에는 host가 4 ~ 5배 느려(사용자의 GPU 작업) KeyMint 호출 시간, `trusty_hals_test` 2항목, VM 구성의 vsock 연결 거절과 binder `TIMED_OUT`가 나왔다. 수정 전 QEMU에서도 같았고, 한가한 host에서는 하나도 나오지 않는다.
  - **알아 둘 것**: host 속도는 고정 작업을 thread 1개와 8개로 잰 값을 함께 적는다. `sum(range(20_000_000))`이 한가할 때 170 ~ 210 ms와 260 ~ 420 ms, 느린 날 355 ms와 570 ~ 2,035 ms였다. `regress.sh`를 `timeout`으로 감싸면 제한에 걸릴 때 adb proxy도 함께 끝난다(`scripts/s1_adb_connect.sh`로 다시 띄운다). `boot_timeline.py`는 재부팅 전에 기기를 10초 제한으로 한 번만 확인하므로, 연달아 재부팅할 때는 기기의 load가 내려간 뒤에 시작한다.
- **Linux에서 확인** (같은 날): GKI kernel에서 module `msoc_buserr_test`가 빈 주소에 접근. Device memory의 store와 load는 `SError Interrupt ... code 0xbe000011`로 panic, Write-Back mapping의 load와 `async-abort=off`의 store는 `synchronous external abort`(`serror_test.sh`의 Linux 부분, 4경우 통과).
- **남은 것**: ITMON 모델과 S26의 ITMON driver(SError와 함께 뜨는 interrupt, 주소 기록), 응답 없는 slave의 timeout. 순서는 사용자와 정한다.

### 2026-12-26 — 빈 SFR 주소의 error 응답

사용자 지시: "빈 SFR 주소의 error 응답만 먼저 진행하자." 구성은 `architecture.md` 3절 "Bus error"의 "빈 SFR 주소".

- **한 것**: SFR 영역에서 모델이 없는 주소가 decode error로 응답한다(전에는 0). AP는 SError, sub-system core는 BusFault. 머신 옵션 `empty-sfr=zero`가 전의 동작이다.
- **결과**: `serror_test.sh`, `subsys_test.sh`(47항목, `esca` 53항목), 변조 32건, UFS, FMP register 시험 통과. firmware부터 kernel의 init까지 빈 SFR 접근 0건. 두 구성의 기기가 부팅하고 `regress.sh sanity`의 기능 항목이 통과했다.
- **시간 항목**: 낮에는 host가 바빠 KeyMint `createOperation`(TEE 36.8 ms, VM 799 ms)과 TEE 구성의 세 loop 동시 사용이 실패했다. 밤에 한가한 host에서 다시 돌려 TEE 구성은 모두 통과했다(12.0 ms). VM 구성은 175.3 ms로 한도(170)를 넘었고, 새 기기로 한 번 더 돌린 sanity는 119.9 ms로 통과했다.
- **변경 전후 비교**(VM 구성, 재부팅마다 QEMU를 바꿔 각 3회, 10회씩 잰 묶음의 중앙값): 전 113.8 ms(12묶음, 109.9 ~ 120.1), 후 116.0 ms(첫 부팅까지 16묶음, 109.1 ~ 171.9). 차이는 부팅끼리의 편차 안이다. 짧은 kernel 부팅의 CPU 시간도 같다(4.34초와 4.38초).
- **남은 의문**: 후의 16묶음 중 2묶음이 168.3과 171.9 ms였다. 바로 앞뒤 묶음은 정상이고 host도 한가했다. 변경 전에도 같은 크기의 값이 있었으므로(12-22 175.8 ms, 12-23 170.8 ms) 이 변경의 영향으로 보지 않으나 원인은 모른다. 10회 한 번으로 판정하는 sanity는 이 때문에 가끔 한도를 넘는다.

## 5. 현재 상태와 다음 할 일

- **다음 작업**: 사용자와 정한다. UFS 작업은 2026-12-24에 끝났다(MCQ는 선택 항목). 제안은 RoT sub-system(시작 전 인터뷰: 세 security domain의 bit 정의, 범위)이 먼저이고, 그 밖에 sub-system 계획의 순서(`reports/subsystem_apm_plan.md` 4절)에 CMU 모델과 DVFS(속도 단계 자체는 있고 sub-system core는 512 MHz 고정), power gating, sleep이 있다. APM sub-system은 2026-12-20에 IPC 성립까지 끝났다(4절). 조사는 `reports/subsystem_apm_findings.md`.
- **현재**: S1, S2, S3a~S3f, S4, S5 완료. normal world의 FF-A 호출(direct request, memory sharing, notification), Trusty를 Hafnium의 partition으로, kernel의 Trusty driver와 TIPC, Trusty driver의 부팅 때 자동 로드(2026-12-12 Codex 리뷰 반영), Android의 KeyMint와 Gatekeeper가 Trusty의 app을 사용하는 것까지 동작한다. 2026-12-15부터 Trusty tree와 HAL 셋(KeyMint V5, Gatekeeper, `storageproxyd`)이 모두 Android 17 release이고, CTS Keystore module은 TEE 구성에서 통과 1,362, 실패 3, VM 구성에서 통과 1,359, 실패 6이다(2026-12-24). security VM 구성(pKVM pVM의 KeyMint·Gatekeeper)은 P0 ~ P4, P1b, P5a ~ P5c까지 끝났다. CPU는 8개, GIC는 v3, 서명은 ECDSA P-384가 기본이다. 저장 장치는 UFS이고(2026-12-22), Trusty의 storage는 UFS의 RPMB를, `/data` 암호화는 FMP를 쓴다. 예전 기록에 나오는 tag(`s1-done` 등)는 저장소에 없다.
- **기기 구성**: `scripts/qemu-wrap/config.sh`: `QEMU_SELECT=built`, `BOOTLOADER_SELECT=tfa`, `MACHINE_SELECT=msoc`, `STORAGE_SELECT=ufs`, `BOOT_STORAGE_SELECT=ufs`, `SENSORS_GATE=1`, `QEMU_RAM=memfd`, `QEMU_PROFILE=0`, `QEMU_SMP=`(비움), `RPMB_MOCK=1`(virtio 구성에서만 쓰임). CPU는 8개(`build/msoc/machine.conf`의 `MSOC_CPUS=8`). `msoc`는 boot ROM(`build/msoc/rom.bin`) + ECDSA P-384로 서명된 boot storage(`build/msoc/boot0.img`)로 부팅하고(iROM → BL1 → EPBL → BL2 → EL3_Monitor → LK), kernel은 EL2에서 시작해 pKVM을 초기화한다. secure world는 firmware를 빌드할 때 고른다.

  | `scripts/tfa_build.sh msoc` 앞에 주는 값 | secure world | 비고 |
  |---|---|---|
  | `MSOC_SECURE_OS=trusty` | EL3_Monitor + Trusty (S-EL1) | S4. FF-A 없음 |
  | `MSOC_SECURE_OS=hafnium` | EL3_Monitor(SPMD) + Hafnium (S-EL2) + test partition (S-EL1) | S5. FF-A 시험용(`scripts/ko_test.sh msoc_ffa_test`) |
  | `MSOC_SECURE_OS=hafnium MSOC_SP=trusty` | EL3_Monitor(SPMD) + Hafnium (S-EL2) + Trusty (S-EL1 partition) | **지금 `build/msoc`와 실행 중인 기기의 구성** (2026-12-11). `build/android`의 이미지가 있으면 Trusty driver가 부팅 때 올라오고, `build/android-trusty`까지 있으면 KeyMint와 Gatekeeper가 Trusty의 app을 쓴다(실행 중인 기기가 이 상태다. `MSOC_TRUSTY_HALS=0 scripts/s1_launch.sh`면 stock HAL). Android에서 `scripts/ko_test.sh trusty`(Trusty driver, TIPC). `scripts/ko_test.sh msoc_trusty_test`(raw FF-A client)는 driver와 함께 쓰지 못하므로 `MSOC_AUTOLOAD=0`으로 만든 기기에서 돌린다 |
  | (없음) | EL3_Monitor만 | S3f까지의 구성 |

  값을 바꾸면 기기를 내린 뒤 다시 빌드하고 다시 띄운다. `MACHINE_SELECT=virt`로 바꾸면 S3d 구성이다.
- **기기 상태** (2026-12-27 00:44): 기기를 내렸다. QEMU patch `0020`의 기기 회귀 시험은 두 구성 모두 통과했다(4절 2026-12-25). 빈 SFR 변경 뒤의 `regress.sh sanity`도 두 구성에서 통과했다. VM 구성의 KeyMint 시간은 한 번 한도를 넘어 변경 전후를 비교했고 차이가 없었다(4절 2026-12-26). 비교용으로 수정 전 QEMU binary가 `build/qemu-ab/old`에 있다(`build/qemu/`에 복사해 이름을 바꿔 넣고 재부팅하면 그 QEMU로 뜬다). 이미지 셋은 둘 다 wrapped key용이라 다시 빌드하지 않고 띄울 수 있다.
  - VM 구성(`build/android-secvm`): `MSOC_TRUSTY_HALS_OUT=$PWD/build/android-secvm scripts/s1_launch.sh`
  - TEE 구성(`build/android-trusty`, 기본): `scripts/s1_launch.sh`
  - 새 기기마다 `scripts/attestation_provision.sh` 뒤 `adb reboot`. 내릴 때 상태를 남기려면 `cvd stop`, 올릴 때는 만들 때와 같은 flag를 준 `cvd start`(4절 "부팅 시간 확인과 `cvd start`").
- **동작 시간** (2026-12-13): reset → 홈 화면이 약 414초에서 234 ~ 266초가 됐다. 더 줄일 후보와 예상은 다음과 같다. 1 ~ 4는 guest가 보는 구성이 바뀌므로 사용자가 정한다. **사용자 결정(2026-12-13): 3은 나빠지는 것이 없으면 진행, 1·2·4는 기존 동작이 달라지므로 하지 않는다.** 그 뒤의 값은 `sys.boot_completed`까지 104 ~ 116초, 홈 화면까지 177 ~ 187초다(처음 268.6초, 413.6초). 2026-12-17의 값과 두 무리로 갈리는 이유는 4절 같은 날짜.
  1. guest 그래픽을 host에서 그리기(`--gpu_mode=gfxstream_guest_angle_host_swiftshader` 계열). 지금은 guest 안의 SwiftShader가 TCG 위에서 화면을 그린다. `sys.boot_completed` 뒤 launcher가 뜰 때까지의 110초가 대부분 SystemUI와 launcher의 시작이고, composer와 SurfaceFlinger도 부팅 동안 CPU 100초를 쓴다. 우리 QEMU 빌드에 rutabaga(gfxstream) 지원을 넣어야 하고(Cuttlefish 호스트 패키지에 library는 있다) 동작 여부는 해 봐야 안다. 가장 큰 폭이 기대되는 항목이다.
  2. boot animation 끄기(`--enable_bootanimation=false`). 부팅 동안 animation을 그리는 CPU가 빠진다.
  3. vCPU 4 → 8. **했다**(4절 "vCPU 8개"). 그대로 올리면 느려져서 QEMU의 flush 경로를 같이 고쳤다.
  4. `-cpu max`에서 pointer authentication 빼기(`QEMU_CPU_OVERRIDE`). QEMU CPU 시간의 9 %가 그 helper다. guest가 보는 CPU 기능이 바뀐다.
  5. QEMU 쪽 추가 작업(guest가 보는 것은 그대로). 2026-12-26에 가능성만 확인했다. 몫은 부팅 중 vCPU CPU 시간의 profile(`logs/297`), 줄어드는 폭은 (a)만 잰 값이고 나머지는 추정이다.

     | 후보 | 지금의 몫 | 예상 | 난이도 |
     |---|---|---|---|
     | (a) 빌드 option: LTO, PGO, hardening flag 셋과 QOM cast 검사 끄기, `x86_version=3`. 지금은 `-O2`뿐 | QEMU의 C code 약 70 % | LTO까지 6 %, PGO까지 11 % (짧은 kernel 부팅의 CPU 시간, 번갈아 5회의 최소값) | 낮음. 두 빌드 모두 host 시험 통과 |
     | (b) pointer authentication: 주소 parameter(`aa64_va_parameters`)와 trap 검사 결과를 CPU별로 보관 | 약 10 %, 그중 PAC 계산은 2 % | 3 ~ 5 % | 중간. 계산값 cache는 효과가 작다 |
     | (c) jump cache를 4,096 → 16,384 entry | miss 경로 6 %(찾기 46억 번의 11 %가 miss) | 2 ~ 3 % | 낮음. 전체 비우기 비용이 함께 는다 |
     | (d) user TLB를 ASID별로 보관 | TLB miss 9 %와 (c)의 절반. TLB 채우기의 87 %가 user 쪽 | 3 ~ 5 %, 상한 8 % | 높음. TLBI와 dirty 처리가 보관된 TLB에도 가야 한다 |
     | (e) register 접근 검사(`access_check_cp_reg`)의 hash 찾기 없애기 | 3 % | 1 ~ 2 % | 낮음 |
     | (f) BQL 다툼(GIC register, interrupt) | 6 % | 2 ~ 4 % | 높음 |
     | (g) guest RAM(memfd)에 huge page: `shmem_enabled`를 `advise`로. QEMU는 이미 `MADV_HUGEPAGE`를 부른다 | 보이지 않음 | 모름 | 낮음. host의 sudo 필요 |

     권하는 순서는 (a), (c), (b)이고 (d)는 그 뒤에 VMID별 보관(VM 구성)과 함께 본다. 효과는 host가 한가할 때 기기 부팅으로 잰다.
  6. firmware 0.5초를 더 줄이기: `tzsw` hash에 SHA-512 명령 쓰기, base point의 table을 미리 만들어 두기, Hafnium·Trusty가 내는 broadcast TLBI에서 잠든 CPU를 깨우지 않게 QEMU 고치기. 0.35초쯤이 한계로 보이고 전체 시간에는 영향이 없다.
- **실리콘 이식 준비**: `python3 overview/lab/probe.py`로 현재 모델을 확인한다(기록은 같은 곳의 `observed.txt`, `firmware.txt`). 목표 RTL과 비교할 때는 레지스터가 응답해도 클록·리셋과 실제 출력의 선행 조건을 따로 확인한다.
- **요약**: [프로젝트 요약](overview/brief/index.html)(2026-12-15, 12-16에 security VM 구성 추가, 12-20에 Exynos 2600 memory map과 always-on sub-system, 12-23에 UFS와 FMP, 12-24에 전체 회귀 시험 결과 반영). 전문가가 한 장으로 볼 수 있게 구성, 주요 성과, 해결한 이슈, 현재 한계, 다음 단계만 담았다. 사용자 지시: "Overview의 자료는 너무 장황하다". claude.ai에는 따로 artifact로 게시했다(아래 6절 `overview/`). 예전 자료(Boot Explorer, 발표 자료 `briefing/`, SoC 실습 페이지, 그 게시 script와 artifact)는 같은 날 지웠다(사용자 지시: "기존 자료는 삭제하자"). git의 `dfde1f1`까지 남아 있다.
- **다음에 할 수 있는 일** (순서는 사용자와 정한다):
  1. Trusty driver 위의 다음 단계: `trusty-log`(Trusty log를 kernel log로), 여러 client 동시 사용에서의 응답 유실 원인 확인(4절. KeyMint·Gatekeeper·storage를 함께 쓰는 시험에서는 나오지 않았다). KeyMint / Gatekeeper는 2026-12-13에 Trusty로 옮겼다. attestation provisioning과 bootloader가 넘기는 RoT는 2026-12-17에 했다(4절 P5a·b·c).
  2. RoT placeholder: RPMB로 lock state와 rollback index 저장(RPMB 자체는 2026-12-22에 UFS 모델 안에 생겼다).
  3. test partition과 Trusty를 함께 올리는 구성(partition 2개). 지금은 firmware를 다시 빌드해 둘 중 하나를 고른다.
  4. 부팅 관련 HW 블록 모델(원래 목표의 다음 단계). BL1(`tfa/plat/msoc/stage_stub.S`, jump만 한다)과 BL2(`tfa/plat/msoc/bl2_dummy.S`, 할 일 없이 돌아간다)에 실제 일(BL1의 EPBL load와 검증, clock·PMIC·DRAM 초기화)을 넣는 것도 여기에 묶는다.
  5. pKVM pVM으로 security VM(Trusty in pVM: KeyMint·Gatekeeper·AuthMgr-FE) 띄우기. 조사와 단계별 계획은 [reports/pkvm_security_vm.md](reports/pkvm_security_vm.md)(2026-12-15, 사용자 지시 "pKVM이 pVM으로 security VM을 띄우는 것을 조사하고, 지원 계획 세우자"). 그날 `cvd_1`에서 속성만 runtime에 넣고 u-boot를 일반 VM, pVM(pvmfw 없이), pVM + guest FF-A로 띄워 셋 다 정상 종료를 확인했다(기록은 그 문서 4절). 계획 순서: P0 부팅 속성 → P1a pvmfw(개발 경로) → P2 VM↔TEE(virtio-msg over FF-A, Hafnium) → P3 security VM(placeholder trusted HAL) → P4 TEE trusted HAL → P1b·P5 bootloader pvmfw 적재와 RoT(4번과 같은 축). P5d(DICE의 뿌리, lock 상태)만 남았다.
- **사용자에게 확인할 것**:
  - cslv의 P-384 옵션이 쓰는 실제 `sign_type`/`key_type` 값, hash, `r`/`s` 배치, 서명 범위, padding 방식. 지금은 공개 헤더의 필드 배치만 따르고 나머지는 프로젝트에서 정했다(`tfa/plat/msoc/include/msoc_secure_boot.h`).
  - Trusty 소스 tree가 `src/trusty`에 26 GB를 차지한다(2026-12-15에 Android 17 release로 올리고 정리한 뒤).
- **알려진 미해결 관찰**: Trusty driver는 내릴 수 없다(4절 "kernel의 Trusty driver와 TIPC"). LK가 fastboot에 들어가기 전에 slot의 tries를 줄인다. metadata가 새것인 단독 실행에서 fastboot → reboot을 하면 다음 부팅이 한 번 slot b를 고른다. sensors gate(`scripts/sensors_gate.py`)는 재부팅 hang을 막는 우회이고 여러 번의 smoke test에서 통과했지만 원인을 없앤 것은 아니다.
- **작업 방식** (2026-12-11 사용자 결정): 기본 effort는 `high`. 어려운 일(firmware bring-up, 출력 없는 hang의 원인 찾기, Trusty의 Hafnium interrupt driver 같은 것)은 `xhigh` session을 따로 만들어 진행한다.
- **주의**: 사용자가 같은 스크립트를 직접 실행하는 경우가 있다(2026-12-10 21:43~21:50에 기기 생성/삭제가 겹쳐 시험이 한 번 무효가 됐다). 부팅 시험 전에 `cvd fleet`으로 기기 유무를 확인하고, 내가 띄우지 않은 기기는 건드리지 않는다.

## 6. 이어서 작업하는 agent를 위한 안내

먼저 이 파일의 4절, 5절과 `architecture.md`를 읽는다.

### 처음부터 재현 (새 호스트 또는 `cf/`를 지운 뒤)

이 폴더는 git 저장소다. 내려받아 다시 만들 수 있는 것(`cf/`, `src/`, `build/`)은 저장소에 넣지 않았다. script는 자기 위치에서 저장소를 찾으므로 공백이 없는 경로면 어디에 받아도 된다. 2026-12-13에 다른 경로의 새 clone에서 아래 순서로 부팅과 시험까지 돌렸다(4절 "다른 경로의 새 clone에서 재현". 무엇을 실제로 다시 받았고 무엇을 확인하지 못했는지도 거기 있다). 받는 것이 32 GB, 지금 구성의 빌드가 8 GB쯤, 기기가 17 GB다(다른 구성까지 빌드하면 빌드가 15 GB). 재현 순서는 다음과 같다.

지금 구성(Hafnium + Trusty, KeyMint·Gatekeeper는 Trusty)까지 한 줄로 따라가는 순서, 필요한 disk와 시간, 막히는 곳은 `README.md`에 있다. 아래는 단계마다의 설명과 다른 구성의 빌드다. 번호가 4, 4b, 4a인 것은 만든 순서의 흔적이고, 지금 구성은 4a(Trusty, firmware) → 4(QEMU) → 4b(module, image set) 순서로 빌드한다.

1. 호스트 패키지 설치 (`sudo` 필요, 사용자가 실행). 2026-12-10에 쓴 명령이다. 이 host의 apt 기록(`/var/log/apt/history.log`)과 맞춰 봤고(2026-12-14), script가 쓰는 나머지 명령(`git`, `curl`, `python3`, `patch`, `file`, `openssl`)은 Ubuntu에 처음부터 있던 것이다. WSL은 `/etc/wsl.conf`의 `[boot]`에 `systemd=true`가 있어야 한다(Cuttlefish의 host service 둘이 systemd로 뜬다).

   ```bash
   sudo curl -fsSL https://us-apt.pkg.dev/doc/repo-signing-key.gpg \
       -o /etc/apt/trusted.gpg.d/artifact-registry.asc
   sudo chmod a+r /etc/apt/trusted.gpg.d/artifact-registry.asc
   echo "deb https://us-apt.pkg.dev/projects/android-cuttlefish-artifacts android-cuttlefish main" \
       | sudo tee -a /etc/apt/sources.list.d/artifact-registry.list
   sudo apt update
   sudo apt install -y cuttlefish-base cuttlefish-user
   sudo usermod -aG kvm,cvdnetwork,render $USER
   sudo apt install -y build-essential ninja-build pkg-config python3-venv \
       libglib2.0-dev libpixman-1-dev libfdt-dev libslirp-dev zlib1g-dev \
       flex bison device-tree-compiler cpio lz4 zstd \
       gcc-aarch64-linux-gnu g++-aarch64-linux-gnu libssl-dev
   ```

2. `scripts/s0_fetch.sh`: build 17174557의 arm64 이미지와 x86_64 호스트 도구, `libasound.so.2`를 `cf/`에 받는다. 2026-12-13에 새 clone에서 script로 돌렸다(그때는 cvd의 download cache에서 나왔다. 서버에서 다시 받는 것은 확인하지 못했다). cvd는 이 디렉터리의 vbmeta image를 처음 쓸 때 64 KiB로 늘린다.
3. `scripts/src_fetch.sh`: `src/`에 QEMU, upstream LK, Exynos850 LK, libavb, TF-A, Mbed TLS를 고정 revision으로 받고 `patches/`를 적용한다. Wycheproof의 P-384 시험 vector 파일도 받는다(SHA-256 확인. `scripts/fw_crypto_test.py`용). 프로젝트가 가진 머신 소스(`machine/hw/arm/msoc.c`)와 TF-A 플랫폼(`tfa/plat/msoc`)은 symlink로 `src/qemu`, `src/tfa` 안에 건다.
4. `scripts/qemu_build.sh`(QEMU. `msoc` 머신이 함께 빌드된다. 기기가 떠 있는 동안에는 `build/qemu`를 다시 빌드하지 않는다), `scripts/lk_build.sh`(LK), `scripts/tfa_build.sh`(`virt`용 EL3 체인) 또는 `scripts/tfa_build.sh msoc`(`msoc`용. LK도 함께 빌드한다). secure world까지 넣으려면 아래 4a를 먼저 한다.

4b. kernel module과 test program (S2). `src/kernel`에 6.3 GB, 첫 빌드는 kernel 빌드 디렉터리 준비로 몇 분 걸린다.

   ```bash
   scripts/kernel_fetch.sh        # kernel source, clang, kernel build의 .config와 symbol version
   scripts/ko_build.sh            # modules/* -> build/modules/<name>/<name>.ko
   scripts/app_build.sh           # apps/*    -> build/apps/<name> (static arm64)
   scripts/ko_test.sh             # 실행 중인 기기에 push, insmod, test program, rmmod (기본 msoc_test)
   scripts/ko_test.sh msoc_ffa_test   # FF-A 왕복. Hafnium 구성(MSOC_SECURE_OS=hafnium)의 기기에서
   scripts/ko_test.sh msoc_trusty_test   # Trusty partition 호출. MSOC_SECURE_OS=hafnium MSOC_SP=trusty 구성의 기기에서
   scripts/ko_test.sh trusty             # Trusty driver + TIPC. 같은 구성에서. driver는 시험 뒤에도 올라가 있다(KEEP=1)
   scripts/vendor_boot_build.sh          # AUTOLOAD=1인 module을 부팅 때 올리는 vendor_boot, vbmeta -> build/android
   scripts/vendor_boot_test.sh           # 기기 없이: 위 script의 검사와 launch의 이미지 선택 시험 (15초)
   scripts/keymint_hal_build.sh; scripts/gatekeeper_storage_build.sh   # HAL 셋(Android 17 소스) -> build/keymint-hal, build/gatekeeper-storage
   scripts/trusty_hals_build.sh          # KeyMint, Gatekeeper를 Trusty로: odm, super, vbmeta -> build/android-trusty (4a의 Hafnium 구성 빌드 뒤)
   scripts/trusty_hals_test.sh --reboot  # 위 구성으로 띄운 기기에서: HAL process, key, PIN, 재부팅 뒤 PIN으로 열기
   scripts/cts_fetch.sh && scripts/cts_run.sh   # CTS의 Keystore module만 받아 실행 (약 1시간, 4절 "CTS의 Keystore module")
   ```

   - `scripts/kernel_fetch.sh`는 Trusty driver(`kernel/common-modules/trusty`)도 `src/kernel/trusty-modules`에 받고 `patches/kernel-trusty-modules/`를 적용한다.
   - `scripts/vendor_boot_build.sh`를 돌려 두면 `scripts/s1_launch.sh`가 firmware 구성이 맞을 때(`MSOC_SECURE_OS=hafnium MSOC_SP=trusty`) 그 이미지로 기기를 만들고, Trusty driver가 부팅 때 올라온다. `scripts/ko_build.sh`를 다시 돌렸거나 `module.conf`, `cf/`의 이미지, build script가 바뀐 뒤에는 이 script도 다시 돌린다(낡았거나 섞인 결과는 launch가 거부한다. 판단은 `scripts/vendor_boot_build.sh --check`). stock 이미지로 띄우려면 `MSOC_AUTOLOAD=0 scripts/s1_launch.sh`.
   - `msoc_trusty_test`와 `trusty`는 같은 FF-A device에 bind한다. 한 부팅에서는 하나만 쓴다. `trusty`를 올린 뒤 `msoc_trusty_test`를 돌리려면 재부팅한다(자동 로드 이미지의 기기라면 `MSOC_AUTOLOAD=0`으로 다시 만든다).

4a. secure world (S4, S5). `src/trusty`에 26 GB(2026-12-15부터 Android 17 release), 빌드는 구성 하나에 5분쯤 든다. Trusty 빌드 전에 `scripts/keymint_hal_fetch.sh`와 `scripts/aidl_build.sh`를 돌린다(4절 2026-12-15). `src/trusty`는 다시 빌드할 때 쓴다(기기를 띄우는 데는 필요 없다). 지금 구성에 필요한 것은 아래에서 `msoc-trusty-hafnium` 빌드와 `MSOC_SECURE_OS=hafnium MSOC_SP=trusty`의 firmware 둘이다. S4 구성(`generic-arm64`, `MSOC_SECURE_OS=trusty`)은 그 구성을 볼 때만 빌드한다.

   ```bash
   scripts/trusty_fetch.sh                                   # Trusty tree (scripts/trusty.lock의 commit), Hafnium 패치와 msoc project 연결
   scripts/keymint_hal_fetch.sh                              # HAL 셋과 aidl 빌드에 쓸 Android 17 소스 -> src/a17, src/ndk
   scripts/aidl_build.sh                                     # release의 aidl -> build/aidl/aidl (Trusty 빌드와 HAL 빌드가 쓴다)
   scripts/trusty_build.sh                                   # S4용 Trusty -> build/trusty/build-generic-arm64/lk.bin
   MSOC_SECURE_OS=trusty scripts/tfa_build.sh msoc           # S4 구성의 firmware -> build/msoc
   # S5의 Hafnium 구성 (선택):
   TRUSTY_OUT=$PWD/build/trusty-hafnium scripts/trusty_build.sh msoc-trusty-hafnium   # Hafnium + Hafnium용 Trusty
   MSOC_SECURE_OS=hafnium scripts/tfa_build.sh msoc          # test partition
   MSOC_SECURE_OS=hafnium MSOC_SP=trusty scripts/tfa_build.sh msoc   # Trusty를 partition으로: 지금 구성. module 자동 로드와 Trusty HAL은 이 firmware에서만 쓰인다
   scripts/msoc_tamper_test.sh                               # 서명 검증의 변조 시험 (구성에 맞는 slot을 본다). 4의 QEMU 빌드 뒤에: QEMU가 없으면 전부 FAIL이다
   ```

   - Hafnium은 `scripts/trusty.lock`의 commit에 `patches/trusty-external-hafnium/`을 적용한 것이다. LK와 Trusty kernel의 patch는 Android 17 release에 들어 있어 2026-12-15에 뺐다. 그 전에 받은 tree는 patch가 적용된 파일을 `git -C <project> checkout -- .`로 되돌린 뒤 `scripts/trusty_fetch.sh`를 다시 돌린다(적용된 patch가 checkout을 막는다). LK, headers, TF-A는 `external/trusty/` 아래로 옮겨야 한다(AOSP 배치)
   - S4 구성(`generic-arm64`, Trusty dispatcher)은 Android 17 tree로 빌드하거나 띄워 보지 않았다(새 commit을 받고 패치를 다시 적용한다. 이 경로는 돌려 보지 않았다).
   - 빌드 디렉터리는 Hafnium revision이 바뀐 뒤에도 그대로 써도 된다. `scripts/trusty_build.sh`가 Hafnium의 생성 header를 빌드마다 다시 만든다(4절 "Trusty를 Hafnium의 partition으로"의 알아 둘 것 1번).

5. 아래 "실행 방법"대로 부팅한다. 단독 실행용 디스크(`build/dev/`)는 기기를 한 번 만든 뒤 그 instance 디렉터리의 `os_composite.img`, `persistent_composite.img`를 `cp --sparse=always`로 복사해 만든다.

고정한 버전: Android build `17174557` (`aosp_cf_arm64_only_phone-userdebug`), `cuttlefish-base`/`cuttlefish-user` `1.57.15`, 번들 QEMU `10.2.90`, 호스트 Ubuntu 24.04.1 on WSL2 (kernel 5.15.167.4). 이 문서의 명령은 저장소를 `~/qemu`에 둔 것으로 적었다(script는 위치를 가리지 않는다).

### git 사용 규칙

- 단계가 끝나거나 동작하는 상태에 도달하면 커밋한다.
- log는 문서나 페이지가 근거로 가리키는 것만 저장소에 둔다(2026-12-14에 정리). 새 log를 넣을 때는 가리키는 문장과 함께 넣는다.
- 4절에는 단계마다 결과, 알아 둘 것, 남은 것, 근거 log만 적는다. 측정표와 반복 실행의 기록은 `architecture.md`의 해당 절이나 log에 둔다.
- history는 2026-12-13에, 그 뒤의 commit은 2026-12-14에 commit 하나로 합쳤다(4절 "저장소 정리"). tag는 없다. 합치기 전의 변경은 `HISTORY.md`에 줄여 적었다. 이 저장소는 공개하지 않고, GitHub의 비공개 저장소는 backup 용도다.
- 저장소에 넣지 않는 것: `cf/`(내려받기로 재현), 실행할 때마다 덧붙는 로그 5개(`.gitignore` 참고). QEMU 명령줄은 `logs/s1_qemu_cmdline.txt`에 한 번 떠 둔 것을 비교 기준으로 쓴다.
- S2 이후에 받는 커널 소스, QEMU 소스, 빌드 산출물도 같은 원칙으로 제외하고, 받는 방법(브랜치, tag, build ID)과 자체 수정분(패치)만 저장소에 둔다.
- git 사용자 정보(`user.name`, `user.email`)는 agent가 설정하지 않는다. 사용자가 직접 설정한다.
- 문서와 log에 사용자 이름을 남기지 않는다(사용자 결정 2026-12-14. commit 작성자의 e-mail은 남아도 된다). 이름은 home 경로로 들어온다. 문서에는 `~/qemu`로 적고, log는 commit하기 전에 `git grep -il <이름>`으로 보고 바꾼다(2026-12-14에 log 68개의 경로를 `/home/user`로 바꿨다).

### 실행 방법 (S1 환경)

```bash
cd ~/qemu
scripts/s1_launch.sh            # 기기 생성 + 부팅 (약 5분 40초, 끝나면 반환)
scripts/s1_adb_connect.sh       # adb proxy 시작 + adb connect 127.0.0.1:6620
cf/arm64/bin/adb -s 127.0.0.1:6620 shell
cf/arm64/bin/adb -s 127.0.0.1:6620 exec-out screencap -p > logs/shots/x.png   # 화면 확인
scripts/screen_view.py          # 화면을 browser로: http://localhost:8600 (mouse click = tap, drag = swipe, keyboard 입력)
cf/arm64/bin/fastboot -s tcp:127.0.0.1:6520 getvar is-userspace               # fastboot 모드일 때만 응답
scripts/s1_stop.sh              # 기기 삭제 (디스크와 로그도 지워짐). 상태를 남기려면 cvd stop, 올릴 때는 flag를 준 cvd start (4절 2026-12-14)
cvd fleet                       # 기기 상태
```

- 기기가 이미 있으면 `scripts/s1_launch.sh`는 "A Cuttlefish device already exists"로 끝난다. `scripts/s1_stop.sh` 후 다시 실행한다.
- 부팅 직후 화면은 잠금 화면이다. `adb shell 'wm dismiss-keyguard; input keyevent 82; input keyevent 3'` 후 캡처한다. 부팅 완료 직후 수십 초는 `mCurrentFocus=null`일 수 있다.
- 재부팅 후에는 `scripts/s1_adb_connect.sh`를 다시 실행해 adb를 재연결한다.
- 화면과 mouse: Cuttlefish의 web client는 QEMU에서는 그림이 나오지 않는다(연결은 되지만 화면은 QEMU의 VNC `127.0.0.1:6444`로만 나간다). VNC viewer로 보면 화면은 보이지만 pointer가 relative mouse라 viewer의 pointer와 맞지 않는다. `scripts/screen_view.py`는 VNC에서 화면을 읽어 page로 보여 주고 mouse와 keyboard를 adb의 `input` 명령으로 바꾼다(기기는 바꾸지 않는다. 2026-12-13에 WSL 안의 headless browser로 확인. Windows browser에서는 확인하지 않았다).
- 기기 로그: `/var/tmp/cvd/1000/<숫자>/home/cuttlefish/instances/cvd-1/logs/` (`launcher.log`, `kernel.log`, `logcat`).
- QEMU 실제 명령줄: `logs/qemu_cmdline.log`. wrapper 동작 기록: `logs/qemu_wrap.log`, `logs/vhost_device_vsock.log`.
- 변경 뒤 확인: `scripts/regress.sh sanity`(2분), commit 전에는 두 구성에서 `scripts/regress.sh full`(`--launch vm|tee`)과 `scripts/regress.sh boots 5`. 결과는 `build/regress/`. QEMU의 TLB나 page table walk를 고치면 `scripts/mem_test.sh`도 돌린다. 시간이 한도를 넘으면 host 속도부터 본다(4절 2026-12-24).
- 시간 측정: `scripts/boot_timeline.py --wait-quiet 1500 --out logs/<이름>.log`(떠 있는 기기를 재부팅하고 단계별 시각을 낸다), `scripts/fw_time.py --runs 5`(firmware만). QEMU profile을 뜨려면 `gcc -O2 -g -shared -fPIC -o build/qprof/qprof.so scripts/qprof/qprof.c` 후 `config.sh`에 `QEMU_PROFILE=1`을 주고 기기를 새로 띄운다. QEMU가 끝날 때(guest 재부팅 포함) `build/qprof/dev.<pid>.<n>`이 생기고 `scripts/qprof/qprof_report.py <파일> --inclusive 40`으로 본다.

### 디렉터리 구조

- `cf/arm64/`: 사전 빌드 Cuttlefish arm64 이미지(build 17174557)와 x86_64 호스트 도구(`bin/`). git 제외
- `cf/hostlibs/`: `sudo` 없이 풀어 둔 `libasound.so.2`. git 제외
- `scripts/`: 실행 스크립트와 QEMU wrapper (`scripts/qemu-wrap/qemu-system-aarch64`, 설정은 `scripts/qemu-wrap/config.sh`). `src_fetch.sh`(소스 받기), `lk_build.sh`, `tfa_build.sh`, `lk_run_standalone.sh`(cvd 없이 부트로더 시험), `avb_extract_pubkey.py`, `msoc_image.py`(서명, boot storage 조립), `msoc_tamper_test.sh`(서명 검증 negative test), `sensors_gate.py`(wrapper가 띄우는 sensors 채널 gate), `trusty_fetch.sh`(Trusty tree 받기, commit은 `trusty.lock`), `vendor_boot_build.sh`(module을 부팅 때 올리는 이미지, `--check`), `vendor_boot_test.sh`(그 script와 launch 선택의 시험), `trusty_build.sh`(Trusty와 Hafnium 빌드), `ffa_gdb_ping.py`(Android 없이 standalone 실행에서 QEMU gdb stub으로 FF-A 호출을 넣어 보는 도구), `vendor_boot_build.sh`(module을 부팅 때 올리는 `vendor_boot`와 `vbmeta` 만들기)
- `bootloader/`: LK overlay. 프로젝트가 만드는 부트로더 코드 전부가 여기 있다(`architecture.md` "S3b~S3c"). `platform/msoc`는 `msoc` 머신용 LK 플랫폼
- `scripts/qprof/`: QEMU 표본 profiler(`qprof.c`), 보고서(`qprof_report.py`), monitor 질의(`qemu_info.py`). `scripts/fw_time.py`, `scripts/boot_timeline.py`, `scripts/fw_crypto_test.py`는 `architecture.md` 5절
- `tests/fw_crypto/`: firmware의 SHA-384, P-384 검증 code를 host에서 돌리는 driver와 Mbed TLS host 설정
- `machine/`: QEMU 머신 소스(`hw/arm/msoc.c`, UFS block `msoc_ufs.c`, sub-system 모델 `msoc_subsys.c`, `msoc_mbox.c`, `msoc_pmu.c`, `include/hw/arm/msoc.h`). `src/qemu` 안으로 symlink
- `subsys/esca/`: always-on sub-system(APM0, ASM)의 ESCA firmware. `scripts/esca_fw_build.sh`
- `tests/ufs/`: UFS 시험의 init(`scripts/ufs_test.sh`)
- `tests/mem/`: swap, mremap, 권한 변경 중에 page 내용이 유지되는지 보는 시험(`memstress.c`)과 그 init(`scripts/mem_test.sh`)
- `tests/fmp/`: HW-wrapped key 시험. register 순서(`fmp_regs_test.py`), 기기에서 key ioctl부터 FMP까지(`fmp_kw_device_test.py`, `fmp_kw_test.c`), key 형식의 host 구현(`fmp_kw.py`)
- `trusty/app/`: Trusty app 소스. `fmp`(FMP의 wrapping key와 `/data`의 wrapped key)
- `tests/subsys/`: sub-system 모델과 ESCA firmware의 qtest(`scripts/subsys_test.sh`)
- `tests/serror/`: bus error가 SError와 동기 abort로 보고되는 경우를 보는 bare-metal 시험과 Linux 시험의 init(`scripts/serror_test.sh`). kernel 쪽은 `modules/msoc_buserr_test`
- `tfa/`: TF-A 플랫폼(`plat/msoc`). `src/tfa` 안으로 symlink
- `trusty/project/`: Hafnium 구성용 Trusty project 파일(`msoc-trusty-hafnium.mk`, `src/trusty` 안으로 symlink)과 Trusty를 partition으로 쓸 때의 manifest(`msoc-hafnium/`), Trusty image에 들어가는 부팅 자가 시험 module(`msoc-selftest/`)
- `secure/testsp/`: Hafnium 아래에서 도는 test partition(소스, manifest)
- `modules/<name>/`: kernel module 소스(`Kbuild` 포함) 또는 `module.conf`(kernel tree의 driver를 module로 빌드, 의존 관계). `msoc_test`(sample), `arm_ffa`(kernel의 FF-A driver), `msoc_ffa_test`(test partition의 FF-A client), `msoc_trusty_test`(Trusty partition의 FF-A client), `trusty`(Trusty의 Linux driver. 소스는 `src/kernel/trusty-modules`, `module.conf`의 `EXT_SRC`), `esca`(ESCA driver), `ufs_exynos`(UFS host driver와 FMP), `fmp_kw`(FMP TA의 client), `msoc_fmp_test`(Trusty 없는 시험 머신에서 wrapping key를 넣음), `sg`(kernel tree의 SCSI generic driver. RPMB용)
- `android/odm-trusty/`: KeyMint, Gatekeeper를 Trusty로 돌릴 때 odm partition에 넣는 파일(init rc, SELinux label, device node 권한). `scripts/trusty_hals_build.sh`가 쓴다
- `apps/<name>/`: test program 소스. 같은 이름의 module이 있으면 그 디렉터리의 header를 같이 쓴다
- `patches/`: `src/` 아래 upstream 트리에 적용하는 패치(`patches/<name>/*.patch`). `patches/trusty-external-hafnium/`은 `src/trusty/external/hafnium`에 적용한다(`scripts/trusty_fetch.sh`). `patches/kernel-trusty-modules/`는 `src/kernel/trusty-modules`에(`scripts/kernel_fetch.sh`), `patches/qemu/`는 `src/qemu`에(`scripts/src_fetch.sh`) 적용한다
- `logs/`: 단계별 명령 출력과 화면 캡처(`logs/shots/`)
- `src/`: 받아 온 소스(`qemu` v11.1.4 + `patches/qemu`, `lk` upstream, `lk-exynos`, `avb`, `tfa` v2.14.0, `mbedtls` 3.6.5, `trusty`, `kernel`(kernel source, clang, build artifact, `trusty-modules`(Trusty driver); `scripts/kernel_fetch.sh`), `a17`과 `ndk`(HAL 셋과 aidl을 빌드할 Android 17 소스와 NDK 일부; `scripts/keymint_hal_fetch.sh`)). git 제외. revision은 `scripts/src_fetch.sh`와 `scripts/trusty.lock`에 있다
- `build/`: 빌드 산출물. `build/android`(module 자동 로드용 `vendor_boot.img`, `vbmeta.img`, cvd에 주는 `product/`, `autoload.conf`, `inputs.txt`), `build/android-trusty`(KeyMint·Gatekeeper를 Trusty로 돌리는 `odm.img`, `super.img`, `vbmeta.img`, `product/`, `inputs.txt`), `build/qemu`, `build/lk`(QEMU가 직접 올리는 LK), `build/lk-bl33`(TF-A용 LK), `build/lk-msoc`(`msoc`용 LK), `build/tfa`(`flash.bin`은 `virt`용), `build/msoc`(`msoc`용 `rom.bin`, `boot0.img`, `machine.conf`, 서명 키 `keys/<알고리즘>/`), `build/trusty`(S4용 Trusty), `build/trusty-hafnium`(Hafnium과 Hafnium용 Trusty), `build/kernel`(module 빌드용으로 준비한 kernel 빌드 디렉터리), `build/modules`, `build/apps`, `build/dev`(단독 실행용 디스크 사본). `build/tfa-next`, `build/lk-next`, `build/msoc-next`, `build/msoc-hafnium`은 기기가 떠 있는 동안 다음 구성을 시험하던 자리다. `build/trusty-sp`, `build/trusty-sp-s4`, `build/tfa-trustysp`, `build/lk-trustysp`, `build/msoc-trustysp*`는 2026-12-11 Trusty partition 작업의 시험 빌드다(지워도 된다). git 제외
- `reports/`, `research_notes/`: 배경 조사
- `overview/`: `brief/index.html`은 한 장 요약이다(2026-12-15, 파일 하나, script 없음. font는 `vendor/`의 Pretendard 1.3.9와 라이선스, 없으면 jsdelivr). claude.ai artifact(slug `68ccd0e3-8264-4c05-bd6b-62c769a7cafc`)에는 이 파일을 그대로 올린다. 구성이나 수치가 바뀌면 이 페이지를 먼저 고치고 headless 렌더링으로 확인한다. `lab/`에는 `msoc`의 메모리 맵을 보는 테스트 ROM `probe.S`, 실행 script `probe.py`, 기록 `observed.txt`와 `firmware.txt`가 있다(cvd를 쓰지 않는다).

### 작업 규칙

- `sudo`가 필요한 일은 직접 하지 말고 사용자에게 명령을 전달한다.
- 사용자와는 한국어로 소통한다. 기술 식별자(경로, 옵션, 장치 이름)는 영어 그대로 쓴다.
- 긴 명령(부팅 등)은 백그라운드로 실행하고 로그를 `logs/`에 남긴다. 한 번의 부팅 시험이 5분 이상 걸리므로 가설을 좁힌 뒤 시험한다.
- 조사를 위임할 때 부트로더·TEE 취약점이나 보호 우회 관련 주제는 넣지 않는다(안전장치에 걸려 중단된 전례가 있다). 범위는 HW 모델링과 펌웨어 bring-up으로 한정한다.
- 단계가 끝나거나 중요한 사실을 확인하면 이 파일과 `architecture.md`를 갱신한다.
- 부트로더를 고칠 때는 `scripts/lk_run_standalone.sh`로 먼저 확인한다(수 초). Cuttlefish 기기 시험은 그 다음이다.
- 실행 중인 기기는 재부팅할 때마다 `build/lk/…/lk.elf`(또는 `build/tfa/flash.bin`, `build/msoc/rom.bin`과 `boot0.img`)를 다시 읽는다. 기기가 떠 있을 때 다음 구성을 빌드하려면 `TFA_OUT`, `LK_OUT`, `MSOC_OUT`으로 다른 위치를 준다(`scripts/tfa_build.sh` 머리말). QEMU 실행 파일(`build/qemu/qemu-system-aarch64`)도 같다. 기기에서 시험이 도는 동안에는 그 파일을 다시 빌드하지 않는다. 실험 빌드는 `LK_BUILDROOT=build/lk-next`처럼 다른 위치에 한다.
- 실행 중인 스크립트 파일(`scripts/s1_smoke.sh` 등)은 끝난 뒤에 고친다. wrapper(`scripts/qemu-wrap/qemu-system-aarch64`)는 기기가 떠 있는 동안 계속 실행 중이다. 2026-12-11에 기기가 떠 있는 채로 고친 적이 있는데, 재시작 loop가 `exit`로만 끝나 영향은 없었다. 그래도 기기를 내린 뒤 고친다.
- 부트로더의 FF-A는 TEE 세션 하나뿐이다(`bootloader/app/exynos_main/boot/tee_session.c`, 2026-12-17 P1b). FF-A version은 pKVM과 같은 1.2, Trusty API version은 kernel driver와 같은 5로만 부르고, 끝나면 공유 page 회수와 RX/TX 해제까지 한다. 다른 version을 먼저 정하면 kernel(pKVM, Trusty driver)의 초기화가 깨진다(4절 "S5 (secure)"의 5번). 그 밖의 곳에서 FF-A나 Trusty SMC를 새로 부르지 않는다.
- firmware 단계에서 멈추면 `QEMU_EXTRA="-d int -D <file>"`로 exception 기록을 보거나 `QEMU_EXTRA="-gdb tcp:127.0.0.1:<port> -S"`로 gdb stub을 붙인다(`scripts/lk_run_standalone.sh`). 호스트에 gdb가 없어 2026-12-11에는 gdb remote protocol을 직접 말하는 짧은 Python으로 레지스터와 메모리를 읽었다.
- `scripts/ko_build.sh`로 자동 로드 대상 module을 다시 빌드하면 `scripts/vendor_boot_build.sh`도 다시 돌리고 기기를 새로 만든다. 실행 중인 기기는 만들 때 복사한 이미지를 계속 쓴다.
- QEMU 실행 파일을 다시 빌드하면(패치 추가 등) 기기를 내린 상태에서 하고, 모든 구성이 그 파일을 쓰므로 smoke test와 변조 시험을 다시 돌린다. 2026-12-13에는 기기를 둔 채로 빌드하고 guest를 재부팅해 새 파일로 넘겼다(wrapper는 QEMU를 시작할 때마다 파일을 새로 연다. linker는 새 파일을 만들므로 실행 중인 QEMU는 영향을 받지 않는다). 실행 파일을 다른 것으로 바꿀 때는 `cp`로 덮어쓰지 말고 옆에 복사한 뒤 `mv`한다.
- 구성 둘의 시간을 비교할 때는 같은 기기에서 번갈아 재부팅하고, 매번 기기가 idle이 된 뒤에 시작한다(CPU 수는 `QEMU_SMP`, QEMU 빌드는 실행 파일 교체로 바꾼다). 이 host는 부하가 없어도 시간대에 따라 속도가 30 %쯤 달라서, 따로 잰 절대값끼리는 비교가 안 된다(4절 "vCPU 8개"). `scripts/boot_timeline.py`의 "host speed check" 줄을 같이 본다.
- 시간을 잴 때는 host의 다른 작업을 먼저 본다. `scripts/boot_timeline.py`의 "other work on the host" 줄이 CPU 2개를 넘으면 그 값은 쓰지 않는다. 측정하는 동안에는 빌드나 단독 실행을 돌리지 않고, 부팅 중인 guest에 adb 명령을 보내지 않는다.
- interrupt를 막은 CPU가 secure world에서 멈춘 것처럼 보이면 QEMU vCPU thread의 host CPU 시간부터 본다(`/proc/<qemu pid>/task/*/stat`). 시간이 늘지 않으면 도는 것이 아니라 `WFI`/`WFE`에서 잠든 것이다(2026-12-11 Trusty driver 멈춤의 실마리).
- 기기가 LK fastboot에 머물러 있을 때 빠져나오는 방법은 `fastboot -s tcp:192.168.98.3:5554 reboot` 또는 `continue`다. QEMU를 강제로 죽이는 것은 피한다(4절 S3d의 "관찰").
