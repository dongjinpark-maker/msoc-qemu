# patches

받아 온 소스에 얹는 프로젝트의 수정. 소스 자체는 git에 없고, 받는 script가 version을 고정해 받은 뒤 이 patch를 번호 순서로 적용한다. 이유와 시험은 각 patch의 머리말에 있다.

- **upstream 칸**: "backport"는 upstream의 수정을 그대로 가져온 것이라 그 version으로 올리면 뺀다. 빈칸은 프로젝트의 수정이다(upstream에 보내지 않는다).
- patch를 고치면 소스를 다시 받아 전체가 순서대로 적용되는지 확인한다. 같은 파일을 고치는 patch가 여럿이면 순서가 중요하다.

## `scripts/src_fetch.sh`가 적용

| patch | 내용 | upstream |
|---|---|---|
| **`qemu/`** | **QEMU v11.1.4** | |
| `0001` | `virt`의 memory map을 파생 머신(`msoc`)이 바꿀 수 있게 | |
| `0002` | 실패한 store-exclusive 뒤의 `WFE`가 잠들지 않게 | backport `5a050f59`, v11.2.0에 있음 |
| `0003` | TLB의 범위 flush가 index 전체를 비우지 않게 | |
| `0004` | ASID가 바뀔 때 global translation 유지 (`0003` 필요) | |
| `0005` | translation과 무관한 `SCTLR` bit의 쓰기는 flush하지 않음 | |
| `0006` | 두 단계 translation의 TLB entry 크기를 stage 1 기준으로 | |
| `0007` | `float32` min/max의 빠른 경로 | |
| `0008` | counter register를 BQL 없이 읽기 | |
| `0009` | 쉬는 CPU에는 TLB flush를 보내지 않음 (`0003` 필요) | |
| `0010` | 모든 CPU의 TLB flush를 CPU를 세우지 않고 (`0003`, `0009` 필요) | |
| `0011` | `msoc`의 sub-system: source를 build에 추가, Armv8-M core를 4K page 머신에 허용, `-smp` 밖의 core 수(`num_aux_cpus`)를 TCG에 알림 | |
| `0012` | CPU의 속도 단계: 쓴 CPU 시간에 비례해 그 CPU의 thread를 재워 1 / 2^n 속도로(`cpu_set_speed_shift()`). `msoc`의 sub-system core가 사용 | |
| `0013` | UFS 장치 모델을 v11.2.0의 것으로 (host reset, task management, sysbus 분리, fault injection) | v11.2.0 |
| `0014` | `virt`에서 갈라진 머신이 GIC의 SPI 수를 정하게 하고 `msoc`에 UFS를 build에 추가 | |
| `0015` | UFS: boot LU와 Boot W-LU, `UTRLCLR`, host controller 모델(`msoc_ufs.c`)을 위한 hook (`0013` 필요) | |
| `0016` | UFS: RPMB well-known unit (`-device ufs-rpmb`, key·write counter·data를 drive에 보관) (`0015` 필요) | |
| `0017` | UFS: controller의 inline encryption (`crypto-slots=<n>`, AES-256-XTS, key slot; FMP의 표준 부분) (`0016` 필요) | |
| `0018` | UFS: slot의 key를 controller model이 직접 넣음(HW-wrapped key용). key가 있는 상태와 slot이 켜진 상태를 분리, capability 둘 (`0017` 필요) | |
| `0019` | 간접 권한(`FEAT_S1PIE`)에서 clean page의 TLB entry에 쓰기 권한을 넣지 않음. 없으면 dirty 표시가 빠져 swap된 page에 쓴 내용이 사라짐 | v11.2.0과 master(2026-12-23)에도 없음 |
| `0020` | 물리 SError: store와 Write-Back Normal이 아닌 memory의 load에서 난 bus error를 비동기 external abort로 보고(CPU 속성 `async-ext-abort`). route와 mask, `ISR_EL1.A`, `ESB`와 `DISR_EL1`. `msoc`의 AP core가 사용 | |
| **`lk/`** | **upstream LK `40e76e4`** | |
| `0001` | 블록 계층의 64비트 offset (4 GB 뒤를 잘못 읽음) | |
| `0002` | PSCI를 SMC로 부를지 platform이 고름 | |
| `0003` | network 자동 시작을 target이 바꿀 수 있게 | |
| `0004` | host가 만든 partial checksum 패킷 받기 | |
| `0005` | GICv2의 4 KiB distributor 허용 | |
| `0006` | kernel을 EL2에서 시작하기 위한 EL2 stub | |
| `0007` | GICv2m의 SPI를 edge로 | |
| `0008` | 단일 CPU의 `arch_spin_trylock()`이 lock을 잡게 | |
| **`lk-exynos/`** | **Exynos850 LK (참고용)** | |
| `0001` | `-Werror`를 끌 수 있게 | |
| **`tfa/`** | **TF-A v2.14.0** | |
| `0001` | Trusty dispatcher가 platform monitor 호출을 generic service로 넘김 | |
| `0002` | console의 단계 이름을 platform이 정함 | |
| `0003` | EL3에서 도는 BL2를 EL3 이미지로 compile | upstream master에 같은 줄 |

## `scripts/kernel_fetch.sh`가 적용

| patch | 내용 | upstream |
|---|---|---|
| **`kernel-trusty-modules/`** | **Trusty의 Linux driver** | |
| `0001` | core probe 동안 Trusty에 CPU를 줌 | |

## `scripts/trusty_fetch.sh`가 적용 (Android 17 release, `android-17.0.0_r2`)

디렉터리 이름은 tree 안의 경로다(`trusty-external-hafnium` → `external/hafnium`).

| patch | 내용 |
|---|---|
| **`trusty-external-hafnium/`** | |
| `0001` | 하드웨어 주소를 project가 정할 수 있게 |
| `0002` | SPMD의 `FFA_INTERRUPT`가 normal world의 FF-A version을 고정하지 않게 (pKVM 초기화 실패) |
| `0003` | 처리 중인 vCPU에 IPI가 다시 올 때의 panic |
| `0004` | interrupt가 남은 채 대기하는 vCPU를 다시 보고 (TEE 영구 정지) |
| **`trusty-external-trusty-bootloader/`** | |
| `0001` | `ql-tipc`를 FF-A 1.2로 |
| `0002` | `ql-tipc`에 Rust KeyMint TA의 `ConfigureBootPatchlevel` |
| **`trusty-external-trusty-lk/`** | |
| `0001` | TIPC 서비스가 받지 않는 vsock 연결 요청을 버림 |
| `0002` | memory tagging ID register를 한 번만 읽음 (hypervisor 아래에서 system call마다 trap) |
| `0003` | VM의 console 출력을 virtio-console로 (driver. crate `0004` 필요) |
| `0004` | vsock packet용 page를 host와 공유한 채 재사용 |
| `0005` | virtio-msg driver가 장치를 기다릴 때 CPU를 내놓음, 막힌 메시지를 rx thread가 재시도 (crate `0005` 필요) |
| **`trusty-external-rust-android-crates-io/`** | |
| `0001` | virtio PCI의 queue 알림 경쟁 (VM KeyMint 정지) |
| `0002` | virtqueue 알림의 memory barrier |
| `0003` | 장치가 buffer를 쓰지 않으면 다시 알림 |
| `0004` | arm64에서 register 접근을 단순 load·store 하나로 (pKVM이 emulate하지 못하는 명령으로 compile되어 VM이 멈춤) |
| `0005` | driver가 장치를 기다리는 방법을 transport가 정함 |
| **`trusty-trusty-kernel/`** | |
| `0001` | hypervisor가 같은 client를 알리면 호환 VM을 교체 |
| `0002` | 16550A console의 송신 FIFO 사용 (VM 부팅 시간) |
| `0003` | console 출력을 줄 단위로: VM은 virtio-console, TEE는 `FFA_CONSOLE_LOG` 한 번에 24자 (lk `0003` 필요) |
| **`trusty-trusty-user-app-keymint/`** | |
| `0001` | 없는 secure deletion 파일은 지운 것으로 처리 |
| `0002` | VM TA가 HAL의 KeyMint V4, V5를 받음 |
| `0003` | VM TA의 연결 수 5 → 16 |
| `0004` | unlocked 기기의 verified boot key를 0으로 |
| **`trusty-trusty-user-app-authmgr/`** `0001` | 연결 handover의 대기를 2초로 제한, 실패하면 FE가 다시 요청 (AuthMgr BE와 trusted HAL의 상호 대기 해소) |
| **`trusty-trusty-user-app-sample/`** `0001` | hwkey가 key 유도를 허용하는 app에 FMP TA를 추가 |
| **`trusty-frameworks-native/`** `0001` | Trusty binder의 message 대기 시간을 정하는 함수 (위 patch가 사용) |
| **`trusty-hardware-interfaces/`** `0001` | release 설정에서 고정된 이전 AIDL version 사용 |
| **`trusty-system-core/`** `0001` | security VM의 KeyMint HAL이 준비 속성을 세움 |
| **`trusty-system-security/`** `0001` | 문서 주석의 link 경로 |
| **`trusty-trusty-user-base/`** `0001` | `aidl.mk`가 package root를 Soong처럼 `-N`으로 넘김 |
