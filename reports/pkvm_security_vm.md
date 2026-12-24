# pKVM pVM으로 security VM 띄우기: 조사와 지원 계획

2026-12-15. 대상은 Android 17 release(`android-17.0.0_r2`)의 AVF와 Trusty. 근거는 `src/trusty`(같은 release의 Trusty manifest, `packages/modules/Virtualization` 포함), `src/kernel/common`(GKI 6.18), `device/generic/trusty`(gitiles, 같은 tag), 기기 `cvd_1`에서 돌린 시험이다.

## 1. 요약

- **security VM**: Trusty를 pKVM의 protected VM(pVM)으로 띄워 KeyMint, Gatekeeper, AuthMgr-FE TA를 Android와 TrustZone TEE 밖의 별도 VM에서 돌리는 AOSP 구성. Android HAL과는 vsock 위 Binder RPC, TEE와는 virtio-vsock over virtio-msg over FF-A로 통신.
- **우리 stack에 이미 있는 것**: pKVM(hVHE), `/dev/kvm`, AVF APEX(crosvm, `virtmgr`, `early_virtmgr`, `vm`), `pvmfw_a/b` 파티션, kernel의 pvmfw carve-out 처리와 guest FF-A proxy, TEE Trusty의 AuthMgr-BE와 trusted HAL 서버, virtio-msg device.
- **없는 것**: `ro.boot.hypervisor.*` 속성, pvmfw 적재와 DICE handover, security VM payload·launcher·VM용 HAL, VM↔TEE 경로 검증.
- **시험**: 속성만 runtime에 넣고 AVF APEX의 u-boot를 일반 VM, pVM(pvmfw 없이), pVM + guest FF-A로 띄웠다. 셋 다 3초 안에 u-boot 출력까지 나오고 정상 종료.
- **계획**: AOSP porting guide의 4단계(placeholder trusted HAL → TEE trusted HAL → RoT → provisioning) 앞에 이 플랫폼 고유의 3단계(부팅 속성, pvmfw, VM↔TEE 통로)를 둔다. 위험이 큰 곳은 pKVM guest FF-A와 Hafnium SPMC의 조합(P2)이다.
- **진행 (2026-12-15 저녁)**: P0, P1a, P2, P3 완료. KeyMint·Gatekeeper가 security VM에서 동작하고(TEE trusted HAL 사용, porting guide 2단계), 동시 사용과 재부팅 뒤 PIN 해제까지 시험을 통과한다. 동시 사용 멈춤의 원인은 Trusty virtio crate의 PCI 알림 경쟁이었다. 조사 중에 QEMU가 Arm의 store-release → load-acquire 순서를 x86 host에서 지키지 않는 것도 찾아 고쳤다(5절 P3, 6절).
- **P1b (2026-12-17)**: LK가 pvmfw를 AVB로 검증해 pKVM에 넘긴다(Android 표준 경로). LK는 AOSP의 bootloader용 Trusty client(`ql-tipc`, FF-A 1.2)로 TEE에 한 번 붙어 hwbcc의 DICE와 Secretkeeper key를 받고, pvmfw reference DT에 Secretkeeper key와 RoT를 넣는다. Secretkeeper TA·HAL을 넣어 Microdroid가 비밀을 Secretkeeper에 둔다. TEE 구성에도 pvmfw가 생겼다(5절 P1b).
- **P5a·b·c (2026-12-17)**: LK가 TEE KeyMint에도 RoT를 넘긴다(AOSP `ql-tipc` keymaster). attestation ID·key를 AOSP 도구와 test keybox로 넣는다. TEE 구성 KeyMint VTS 실패 0, CTS Keystore 실패 15 → 3. 남은 것은 locked 기기와 DICE의 뿌리(P5d, 5절 P5).
- **P4 (2026-12-17)**: VTS와 CTS Keystore를 TEE 구성과 같은 binary로 비교. 기능상 실패는 두 구성이 같고, VM 구성에만 있는 실패는 시간 제한이다(CTS 실패 21 대 15, 그중 고정 5건). 원인은 key blob을 여는 KeyMint 호출의 고정 비용 0.25 ~ 0.3초다. 그중 0.1초는 userdebug payload의 DEBUG 줄을 UART로 내는 시간이다(5절 P4 결과, 6절).

## 2. AOSP 구성 (Android 17)

```
 Android (NS EL1)                 security VM (pVM, NS EL1)            TEE (S-EL1, Hafnium SP)
 keystore2 ─ KeyMint HAL ──vsock──▶ KeyMint TA
 gatekeeperd ─ IAccessor ──vsock──▶ Gatekeeper TA
 trusty_security_vm_launcher       AuthMgr-FE ──virtio-msg / FF-A──▶ AuthMgr-BE, storage,
   └ early_virtmgr ─ crosvm          (DICE: pvmfw handover)             hwcrypto, devicestate
 ─────────────────────────────────── pKVM (EL2) ───────────────────────────────────────────
   pvmfw를 VM 진입점으로 적재, stage-2로 VM 메모리 보호, guest FF-A를 SPMC로 전달
```

| 구성 요소 | 내용 | 위치 |
|---|---|---|
| payload | Trusty 커널과 TA를 한 이미지로(동적 TA 적재 없음). AVB hash footer(test key, `com.android.virt.name`, `com.android.virt.cap=trusty_security_vm`)를 붙여 ELF로 감쌈 | `trusty/device/arm/generic-arm64/project/vm-arm64-security*.mk`, `guest/trusty/security_vm/vm` |
| launcher | Rust. `early_virtmgr`로 VM 생성(고정 CID, `early_vms.xml`), VM 안 RPC 서비스를 `IAccessor`로 등록. FF-A를 쓰면 `CAP_IPC_OWNER` 필요(root) | `guest/trusty/security_vm/launcher` |
| HAL | KeyMint: `android.hardware.security.keymint-service.trusty_system_vm`(Rust, `/system_ext`). Gatekeeper: VM이 직접 제공 | `system/core/trusty/keymint` |
| 선택 | KeyMint·Gatekeeper·hwcrypto를 vendor APEX로 두고 `ro.boot.vendor.apex.*`로 TEE / VM 구현 선택 | `device/generic/trusty/apex` |
| pvmfw | pVM의 첫 코드. payload AVB 검증, DICE 한 층 파생, 실패 시 부팅 중단. 설정 데이터(DICE handover, debug policy, reference DT 등)는 적재 주체가 뒤에 붙임 | `guest/pvmfw/README.md`, `docs/abl.md` |
| VM↔TEE | VM 쪽 `vsock-rust` msg driver, TEE 쪽 msg device. FF-A direct message(REQ2)와 memory share, 선택적으로 notification | `external/trusty/lk/dev/virtio/vsock-rust` |

AOSP의 단계(`guest/trusty/docs/security_vm/porting_guide.md`):

1. **placeholder trusted HAL**: storage, hwcrypto를 VM 안의 가짜 구현으로. VM 부팅, 잠금/해제, KeyMint·SharedSecret VTS. 재부팅 뒤 PIN 유지 안 됨, attestation·Strongbox 없음
2. **TEE trusted HAL**: AuthMgr로 TEE의 storage, hwcrypto 사용. Gatekeeper·SharedSecret·SecureClock·KeyMint VTS
3. **RoT**: bootloader가 RoT 값을 pvmfw reference DT로 넘김(GBL 방식). RKP 시험
4. **provisioning**: attestation key와 ID

참조 제품은 QEMU에서 Android와 Trusty를 돌리는 `device/generic/trusty`(qemu_trusty)다. 이 제품은 bootloader가 pvmfw를 적재하지 않는다. `pvmfw-tool`로 `pvmfw.bin`에 test DICE chain과 reference DT를 붙여 vendor에 두고 `hypervisor.pvmfw.path`로 가리킨다.

## 3. 현재 상태

| 항목 | 상태 | 근거 |
|---|---|---|
| pKVM | 동작. hVHE | `kvm-arm.mode=protected`, kernel log "Protected hVHE mode initialized successfully" |
| `/dev/kvm`, `/dev/vhost-vsock` | 있음 | 기기 |
| AVF | `com.android.virt` APEX와 `android.software.virtualization_framework` 기능 있음. Microdroid, `service_vm.bin`(RKP VM) 포함 | 기기 |
| `ro.boot.hypervisor.*` | 없음. AVF가 VM을 거부하고 `init.cutf_cvm.rc`의 `setprop hypervisor.memory_reclaim.supported`가 실패 | kernel log. cvd의 `qemu_cli` 경로는 이 bootconfig를 넣지 않는다 |
| pvmfw | 파티션과 이미지(`cf/arm64/pvmfw.img`, boot header, `pvmfw.bin` 726,496 B)는 있음. reserved-memory 노드가 없어 pKVM은 pvmfw를 모른다 | 기기 DT, `arch/arm64/kvm/pkvm.c`의 `linux,pkvm-guest-firmware-memory` |
| guest FF-A (pKVM) | 있음: VERSION, FEATURES, RXTX_MAP, MEM_SHARE/LEND/RECLAIM, DIRECT_REQ/REQ2, NOTIFICATION_*, VM 생성·소멸 통지 | `arch/arm64/kvm/hyp/nvhe/ffa.c` `kvm_guest_ffa_handler` |
| guest TRNG | pKVM이 EL3로 전달. 우리 EL3 TRNG(2026-12-15)가 받는다 | `pkvm.c` `pkvm_forward_trng` |
| Hafnium SPMC | NWd VM 표와 VM 생성·소멸 메시지 처리 코드 있음. VM 16개(`MAX_VMS=16`). guest에서 온 FF-A는 시험 안 함 | `src/ffa/spmc/vm.c`, `rules.mk` |
| Trusty SP manifest | DIRECT_REQ/REQ2 수신, `vm-availability-messages = <3>`. notification 선언 없음(virtio-msg는 poll 경로가 있음) | `trusty/project/msoc-hafnium/trusty.dts` |
| TEE Trusty | AuthMgr-BE, hwcryptohal·devicestatehal 서버, storage, virtio-msg device 포함(A17 release의 `generic-arm-tz-inc.mk`). Secretkeeper TA 없음. raw vsock 시험 서비스(port 0) 없음 | `build/trusty-hafnium/.../user_tasks`, `lk.elf` 문자열 |
| security VM 산출물 | 기기에 없음. Cuttlefish 제품에는 들어가지 않는다 | `/system_ext/etc/vm/trusty_vm`, `/system_ext/etc/avf` 없음 |
| Rust HAL 빌드 | 있음. KeyMint HAL을 AOSP 없이 빌드하는 경로(cargo, AIDL Rust, binder bindgen) | `scripts/keymint_hal_build.sh` |
| FBE | `aes-256-xts:aes-256-cts`, wrapped key 아님. pVM KeyMint가 `convertStorageKeyToEphemeral`을 못 해도 영향 없음 | `/vendor/etc/fstab.*` |

## 4. 시험 (2026-12-15, `cvd_1`)

runtime에 `ro.boot.hypervisor.vm.supported=1`, `ro.boot.hypervisor.protected_vm.supported=1`, `ro.boot.hypervisor.version`을 넣었다(값이 없던 `ro.` 속성이라 한 번 설정 가능, 재부팅하면 없어짐). `vm info`: "Both protected and non-protected VMs are supported."

AVF APEX의 `etc/u-boot.bin`을 bootloader로, 메모리 64 MiB로 띄웠다.

| 경우 | crosvm 인자 | 결과 |
|---|---|---|
| 일반 VM | (기본) | console에 U-Boot 2025.01 출력, `VM ended: Reboot`(정상 종료) |
| pVM, `hypervisor.pvmfw.path=none` | `--protected-vm-without-firmware` | 같은 출력, 시작부터 종료까지 약 3초 |
| pVM + `--tee-services guest_ffa_tee_service` | `--protected-vm-without-firmware --ffa=auto` | 같은 출력, 정상 종료. secure 쪽 log에 VM 생성 통지의 흔적은 없어 전달 여부는 미확인 |

- 확인한 것: crosvm, KVM, pKVM stage-2, vGIC가 QEMU TCG 위의 우리 머신에서 pVM을 돌린다.
- 확인하지 못한 것: pvmfw, DICE, guest의 FF-A 사용, 성능.
- SELinux: `su` → `guest_ffa_tee_service`의 `tee_service use` denial(permissive). launcher를 넣을 때 정책이 필요하다.

## 5. 지원 계획

### P0. 부팅 속성 (작음)

**완료 (2026-12-15)**: `board_add_hypervisor`. `vm info`가 protected / 일반 VM 둘 다 지원으로 나온다. 같이 생긴 일: AppSearch가 자체 VM(`isolated_storage_service_vm`)을 띄운다(`logs/340_pvmfw_dev_path.log`).

- LK(`bootloader/app/exynos_main/boot/cmd_boot.c`)가 bootconfig에 `androidboot.hypervisor.vm.supported=1`, `androidboot.hypervisor.protected_vm.supported=1`, `androidboot.hypervisor.version`을 넣는다.
- 완료 기준: 재부팅 후 `vm info`, `init.cutf_cvm.rc`의 속성 오류 없음, 부팅 시간 변화 없음.

### P1. pvmfw (중간)

**P1a 완료 (2026-12-15)**: `scripts/pvmfw_build.sh`, `android/pvmfw/dice_handover.c`. pvmfw를 거친 protected Microdroid 부팅, 변조한 kernel 거부, guest의 DICE 사용을 확인(`logs/340_pvmfw_dev_path.log`). `hypervisor.pvmfw.path`는 system 쪽 build.prop만 정할 수 있어 P3까지는 부팅마다 root로 설정한다.

- **P1a 개발 경로** (AOSP qemu_trusty 방식)
  - `pvmfw.img`에서 `pvmfw.bin`을 꺼내 설정 데이터를 붙이는 host script. 형식은 `guest/pvmfw/README.md`에 있다(magic `0x666d7670`, version, entry 표, 8-byte 정렬 blob).
  - DICE handover는 `external/open-dice`(Trusty tree)로 고정 UDS에서 만든 시험 chain을 쓴다. reference DT는 비워 둔다.
  - 결과를 odm에 두고 `hypervisor.pvmfw.path`로 가리킨다(지금 HAL을 넣는 odm overlay 경로를 그대로 쓴다).

**P1b 완료 (2026-12-17)**: LK가 pvmfw를 적재해 pKVM에 넘긴다. 개발 경로(`hypervisor.pvmfw.path`, odm의 pvmfw 이미지)는 뺐다(`logs/355`).

- **적재**: slot의 `pvmfw` 파티션(boot image v3)을 boot·vendor_boot와 함께 AVB로 검증하고(vbmeta의 hash descriptor), `pvmfw.bin`을 `0x9a000000`(2 MiB)에 둔 뒤 4 KiB 경계에 설정 데이터 v1.2를 붙인다. kernel에는 `reserved-memory`(`linux,pkvm-guest-firmware-memory`, `no-map`)로 알린다(`bootloader/app/exynos_main/boot/pvmfw.c`).
- **DICE**: TEE의 hwbcc가 이 단계의 CDI를 준다. AOSP sample hwbcc는 normal world에 chain 없이 CDI만 준다. LK가 open-dice로 pvmfw 인증서를 만든다.
  - code: SHA-512(`pvmfw.bin` ‖ vbmeta digest). vbmeta가 boot(pKVM)와 vendor_boot(pKVM module)의 hash를 담는다.
  - authority: SHA-512(AVB 공개 key). component `msoc_pvmfw_loader`, RKP VM marker. mode는 잠금·검증 상태.
  - crypto: `bootloader/lib/dice`. Ed25519는 ring crate의 curve25519 C 코드, SHA-512는 libavb, HKDF는 직접 구현. host에서 BoringSSL과 비교(`scripts/lk_dice_check.sh`).
- **TEE 세션**: AOSP의 bootloader용 Trusty client `ql-tipc`를 FF-A 1.2로 고쳐(`patches/trusty-external-trusty-bootloader/0001`) 부팅마다 한 번 연다(`boot/tee_session.c`, 약 56 ms). hwbcc의 DICE, Secretkeeper key를 받고 hwbcc의 normal world 권한을 거둔 뒤 공유 page 회수, RX/TX 해제.
- **reference DT**(설정 데이터 entry 3)
  - `/avf/secretkeeper_public_key`: Secretkeeper TA의 key(부팅마다 새로 만들어짐). host DT `/avf/reference`에도 같은 값.
  - `/firmware/android`: LK가 Android에 넘긴 RoT(`vbmeta.device_state`, `.digest`, `.public_key_digest`, `verifiedbootstate`). AVF가 security VM에 넘기는 `host.*` 값을 pvmfw가 이것과 비교한다.
- **Secretkeeper**: TEE에 TA, odm에 HAL(`ISecretkeeper/default` v2, 두 구성 모두). HAL은 `scripts/keymint_hal_build.sh`가 같이 만든다.
- **고친 것**
  1. Trusty: bootloader 세션은 Trusty에 client 0의 호환 VM으로 남는다. pKVM이 host(ID 0)를 알리면 중복으로 거절했고, security VM이 생길 때 그 호환 VM을 정리하면서 host의 IPC 장치를 재설정해 저장소가 멈췄다. 같은 ID가 오면 호환 VM을 바꾸게 고쳤다(`patches/trusty-trusty-kernel/0001`).
  2. reference DT가 생기자 pvmfw가 security VM의 `/firmware/android`를 검사해 VM을 거부했다. RoT를 reference DT에 넣었다(원래 P5의 일부). VM KeyMint는 그 값을 쓰고 HAL이 보내는 값을 거절하므로 system_ext HAL의 `vm_rot_nonsecure`를 껐다(Android의 `keymint_rot_nonsecure`가 꺼진 구성).
  3. AOSP launcher는 security VM에 Secretkeeper를 기본으로 쓴다. 이 기기는 VM을 `/data` 전에 띄우므로 HAL init 파일에 `interface` 줄을 넣어 필요할 때 시작하게 했다.
  4. Secretkeeper TA를 넣자 TEE 이미지(14.5 MB)가 boot storage slot(12.5 MiB)을 넘었다. 이 플랫폼이 쓰지 않는 sample·mock TA 4개(hello-world trusted HAL, ConfirmationUI와 mock 화면, Cast 인증)를 뺐다(12.6 MB).
  5. VM KeyMint가 DT의 RoT로 만든 boot 정보는 unlocked 기기에서도 verified boot key를 그대로 넘겨 KeyMint VTS의 attestation 시험이 실패했다. HAL처럼 0으로 바꾸게 고쳤다(`patches/trusty-trusty-user-app-keymint/0004`).
- **완료 기준과 결과** (`scripts/pvmfw_test.sh`, `logs/355`)
  - pvmfw를 거친 pVM 부팅: 두 구성 모두 protected Microdroid가 payload까지(VM 구성 80초, TEE 구성 36초).
  - 서명이 틀린 payload는 pvmfw가 거부: kernel 1 byte를 바꾼 것은 "Failed to verify the payload".
  - DICE: Microdroid가 pvmfw의 DICE로 payload DICE를 만들고, Secretkeeper에 비밀을 저장한다(AuthGraph 연결, pvmfw가 Secretkeeper key를 reference DT와 대조).
  - VTS: KeyMint attestation(RootOfTrust를 Android 속성과 비교) 통과. RKP는 VM 구성 12-16과 같은 8건 실패(profile), TEE 구성은 avf instance가 더 이상 멈추지 않고 6건 실패(5건은 12-16과 같은 manufacturer, 1건은 아래 `equalUdsPub`).
  - 남은 차이: TEE 구성의 `equalUdsPubInDiceCertChainForAvfAndPrimaryKeyMintInstances`. AOSP sample hwbcc는 normal world에 chain 없이 CDI만 주므로 AVF chain의 뿌리가 TEE KeyMint의 UDS와 다르다. hwbcc가 chain을 주거나 DICE를 RoT 블록 모델에서 시작하면 풀린다(P5).

### P2. VM ↔ TEE 통로 (중간~큼, 위험이 가장 큼)

**완료 (2026-12-15)**: 플랫폼 쪽 수정 없이 통과했다. Trusty test VM(`scripts/trusty_vm_build.sh test`)을 pvmfw로 띄우고 AOSP test VM의 시험 다섯 묶음을 돌린다(`scripts/trusty_vm_test.sh`): AuthMgr-BE library 39, device state 1, hwcrypto 31, secure storage AIDL VTS 9, vsock 위 TIPC 8, 모두 통과. TEE 쪽 AuthMgr-BE가 pvmfw의 DICE로 VM을 인증하고 연결을 허가한다. TEE에 추가한 것은 TIPC 시험 server TA 하나다. VM 안에서는 FF-A notification이 없어(pKVM guest) virtio-msg가 poll로 동작한다(`logs/341_trusty_test_vm.log`).

- **payload**
  - Trusty `vm-arm64-test_os` 또는 `vm-arm64-test` 프로젝트를 우리 Trusty 빌드로 만든다.
  - `avbtool add_hash_footer`(test key)로 서명하고, AOSP 규칙(`gen_signed_vm_assembly_file`, `trusty_vm_sections.ld`)을 따라 ELF로 감싼다.
- **실행**: launcher 없이 `vm run --tee-services guest_ffa_tee_service <config.json>`으로 띄운다. AOSP `guest/trusty/test_vm/trusty-vm-launcher.sh`와 같은 방식이다.
- **TEE 쪽**: raw vsock 시험 서비스(`trusty/user/base/lib/tipc/test/main`, port 0)를 시험 빌드에 넣는다.
- **확인할 경로**(pKVM → EL3 → Hafnium → Trusty SP)
  - VM 생성·소멸 통지.
  - VM ID의 notification bitmap 생성.
  - VM ID가 보낸 DIRECT_REQ2.
  - VM 메모리의 MEM_SHARE: pKVM이 IPA를 PA로 바꿔 SPMC로 보낸다.
  - Hafnium의 NWd VM 수 제한.
  - 2026-12-15의 `FFA_INTERRUPT` patch와의 관계.
- **완료 기준**
  - raw vsock echo(AOSP `VirtioVsockOverVirtioMsgFFATargetTest`와 같은 내용).
  - test_vm 안의 trusted HAL VTS TA(AuthMgr, storage AIDL, hwcrypto) 통과.

### P3. security VM (큼) — porting guide 1·2단계

**설계 (2026-12-15, P2 뒤)**

- **구성**: porting guide 1단계(placeholder)를 건너뛰고 2단계(TEE trusted HAL)로 간다. 1단계는 VM↔TEE가 준비되기 전의 중간 단계인데 P2에서 그 경로가 확인됐다. payload는 `vm-arm64-security-userdebug`(메모리 20 MiB, `--allow-ffa`)다.
- **Android 17의 구조**: KeyMint(`IKeyMintDevice`, `ISecureClock`, `IRemotelyProvisionedComponent`)와 Gatekeeper(`IGatekeeper`)는 VM이 launcher의 `IAccessor`로 직접 제공한다. `system_ext`의 KeyMint HAL(`trusty_system_vm`)은 네 HAL을 모두 `--skip-hal`로 두고 부팅 때 한 번 설정(provisioning, RoT 값)만 하고 끝난다(`oneshot`).
- **`system_ext`**: launcher(AOSP Rust), 그 init 파일(AOSP template에 `--allow-ffa`, 20 MiB), RPC service 설정, instance ID, `early_vms.xml`, payload, KeyMint HAL과 init 파일, `hypervisor.pvmfw.path`와 VM 사용 속성, 정책(launcher 도메인, accessor 서비스 type). 이미지는 odm처럼 다시 만들고 `vbmeta_system`을 같은 test key로 다시 서명한다(main vbmeta의 chain descriptor는 key만 담아 그대로 쓴다).
- **선택 방식**: AOSP 참조 제품은 KeyMint·Gatekeeper·hwcrypto를 vendor APEX로 두고 `ro.boot.vendor.apex.*`로 TEE / VM 구현을 고른다. 여기서는 KeyMint를 VM으로 옮기기로 해서(7절 1) 바꿀 일이 없으므로 VINTF 조각(accessor 선언)을 odm에 두고, LK가 Cuttlefish의 `cf_remote` APEX 선택을 `none`으로 바꾼다. APEX 포장 도구(`apexer`)가 이 host에 없는 것도 이유다. 둘 다 필요해지면 APEX로 옮긴다.
- **odm**: TEE KeyMint·Gatekeeper HAL을 뺀다. `storageproxyd`는 남긴다(TEE의 storage가 계속 쓴다). pvmfw 이미지를 넣는다.
- **확인할 것**: 기기의 AVF APEX(build 17174557)와 이 tree(android-17.0.0_r2)의 `IVirtualizationService`(unstable AIDL)가 같아야 launcher가 동작한다(P3b에서 동작 확인). VM KeyMint TA의 interface version(TEE HAL은 V5).

**진행 (2026-12-15)**

- **P3a 완료**: payload(`scripts/trusty_vm_build.sh security`)가 pvmfw를 거쳐 부팅하고, VM이 TEE의 AuthMgr로 인증된 뒤 KeyMint·Gatekeeper가 TEE의 hwcrypto·storage에 연결된다(`logs/342_security_vm_by_hand.log`). 빌드에 `platform/system/security`를 lock에 더했다.
- **P3b 완료**: AOSP launcher와 `system_ext` KeyMint HAL을 AOSP 빌드 없이 만든다(`scripts/security_vm_android_build.sh`). root로 띄우면 launcher가 VM을 FF-A와 함께 시작하고 IAccessor 여섯을 등록한다. KeyMint HAL은 그것으로 VM KeyMint에 boot info, attestation ID, patch level을 넘긴다(`logs/343_security_vm_launcher_and_hal.log`). VM의 KeyMint TA는 V6이고, release의 HAL library는 V5까지다. AOSP의 VINTF는 VM KeyMint를 V4로 선언한다.
- **확인한 것**:
  - Cuttlefish build의 정책에 이미 launcher 도메인, `system_ext` KeyMint HAL, accessor 서비스, TEE hwcrypto HAL(`hal_hwcrypto_default`, `ISharedSecret/hwcrypto`)이 다 있다. 새로 쓸 정책은 없고, 파일을 그 경로에 두면 된다.
  - AOSP 참조 구성의 VINTF는 `<accessor>`로 선언한다(KeyMint·SecureClock·RPC는 `com.android.hardware.keymint.trusty_system_vm`, Gatekeeper는 `com.android.hardware.gatekeeper.trusty_security_vm` APEX).
- **P3d (같은 날)**: VM 구성이 부팅하고 KeyMint·Gatekeeper가 VM에서 동작한다(`logs/345_security_vm_device.log`, plan.md 4절 "security VM P3"). 고친 것: LK의 bootconfig 덮어쓰기 처리, `system_ext` 정책 규칙(참조 기기의 것), launcher를 `/data` 전에 시작, VM KeyMint의 `deleteAllKeys`, TEE hwcrypto HAL.
- **동시 사용 멈춤 (같은 날)**: KeyMint·PIN을 여러 줄 함께 돌리면 VM의 vCPU가 계속 돌고 요청이 멈췄다. 처음에는 VM↔TEE의 FF-A notification 부재(poll)를 의심했으나 아니었다. QEMU gdb stub으로 VM의 thread와 virtqueue, host의 vhost-vsock 상태를 읽어 보니 **VM↔Android의 vsock(virtio PCI)에서 TX 알림(kick)이 사라졌다**: Trusty의 virtio crate(`virtio-drivers-and-devices`)가 `notify`를 공유 참조(`&self`)로 받아 RX·TX thread가 함께 부르는데, 매번 공유 register(`queue_select`)로 queue를 고르고 `queue_notify_off`를 읽는다. 그 사이에 다른 thread가 끼면 TX 알림이 RX queue 주소로 간다. Linux처럼 queue를 설정할 때 offset을 한 번 읽어 두게 고쳤다(`patches/trusty-external-rust-android-crates-io`, `logs/346_security_vm_concurrent_hang.log`). 재현 부하(KeyMint 다섯 줄 + PIN 두 줄)가 고치기 전에는 첫 회에 멈췄고, 고친 뒤에는 10회 모두 통과했다.
- **P3 시험 (같은 날 저녁)**: `trusty_hals_test.sh`(VM 구성: launcher, VM, accessor 여섯, KeyMint, Gatekeeper, 동시 사용)와 `--reboot`(재시작 뒤 PIN으로 사용자 저장소 해제) 통과. 처음 목록의 hwcrypto HAL과 이미지 작업은 P3d에서 끝났다.
- **CTS Keystore (VM 구성, 2026-12-16 ~ 17, `logs/353`)**: 9시간 25분(TEE 구성 63분). 통과 1,344, 실패 21, 해당 없음 603. 실패 중 15건은 TEE 구성과 같다(attestation 14, `CipherTest#testEmptyPlaintextEncryptsAndDecryptsWhenUnlockedRequired`). 나머지 6건은 시간 제한이다: `AndroidKeyStoreTest#importLargeNumberOfKeys_*` 4건(4분에 1,200개 중 260 ~ 325개), `CipherTest#testKeyguardLockAndUnlock`(해제가 제때 안 됨, 끝난 뒤 혼자 돌리면 통과), `SignatureTest#testLongMsgKat`(50분 제한 초과). 앞선 두 번은 TEE가 멈춰 중간에 끊겼다. Hafnium이 vCPU를 Linux에 다시 보고하지 않아서였고, `patches/trusty-external-hafnium/0004`로 고쳤다.
- **VM KeyMint 호출 시간 (`logs/354`)**: key blob을 여는 호출(`begin`, `deleteKey`)이 250 ~ 300 ms, 나머지는 5 ~ 17 ms다. `begin` 266 ms의 내역은 다음과 같다.
  - DEBUG 줄 하나(111자)를 crosvm의 16550 UART로 내는 데 107 ms. 글자마다 crosvm userspace까지 exit가 두 번이다.
  - TEE hwcrypto 호출 두 번(`root_kek`)에 TEE 실행 50 ms, VM의 10 ms poll 대기 53 ms.
  - VM 계산 42 ms.
  - userdebug payload가 내는 이 줄은 CTS 동안 40,115번 나왔다(약 72분).
- **부팅 시간 (TEE ↔ VM 번갈아, `logs/348_security_vm_boot_time.log`)**: 재부팅 → `sys.boot_completed`가 TEE 109.3·109.0초, VM 138.3·152.7초(+29 ~ 44초). 차이의 대부분은 zygote 전(+25초)이다: 부팅 때 SELinux 정책 compile(+6초, `system_ext` CIL이 바뀌어 precompiled 정책의 hash가 안 맞는다)과, launcher가 VM을 띄우고 `/data`(vold)가 VM KeyMint를 기다리는 시간(+17초). KeyMint 5회(생성, 서명·검증, 삭제)는 TEE 5.7초, VM 9.3 ~ 11.0초. 쉬는 VM의 vCPU는 host core의 2.6 %(virtio-msg 10 ms poll).

- **payload**: `vm-arm64-security-placeholder-trusted-hal-userdebug`. VM 이름 `security_vm`, 메모리 12 MiB.
- **launcher**
  - (가) AOSP Rust launcher를 `keymint_hal_build.sh`와 같은 방식으로 빌드한다. 필요한 crate: `libvmclient`, `rpcbinder`, `android.system.virtualizationservice` AIDL.
  - (나) AVF C API(`libavf`, LLNDK: `AVirtualMachineRawConfig_setProtectedVm`, `addTeeService`, `setInstanceId`)와 NDK `binder_rpc.h`의 accessor API로 작은 C++ launcher를 쓴다.
  - 둘 다 `early_vms.xml`(고정 CID)과 init `.rc`가 필요하다.
- **HAL**
  - `keymint-service.trusty_system_vm`(Rust, 기존 빌드 경로에 feature만 다름). Gatekeeper는 VM이 `IAccessor`로 직접 제공한다.
  - TEE KeyMint와 VM KeyMint를 속성 하나로 바꿀 수 있게 한다. 지금은 odm에 하나만 넣는다. AOSP 방식은 vendor APEX 선택이다.
- **이미지**
  - launcher, `early_vms.xml`, 정책은 AOSP에서 `system_ext`에 들어간다. 지금은 odm만 다시 만든다(`scripts/trusty_hals_build.sh`).
  - virtmgr는 launcher 실행 파일이 있는 파티션의 `/{partition}/etc/avf/early_vms*.xml`을 읽는다(vendor·odm은 CID 300~399, `virtualmachine/config.rs`). 그래서 code상으로는 odm에 둘 수 있다.
  - AOSP 문서는 security VM을 `system_ext`의 system VM으로 둔다. VM의 파티션은 instance ID 설정(`vm_partition`)에도 들어간다. odm으로 두는 것이 이후 단계(Secretkeeper, AuthMgr 정책)에 걸리는지 P3 시작 때 확인하고, 걸리면 `system_ext`까지 `super.img`에서 다시 만든다.
- **sepolicy**: launcher 도메인, accessor 서비스 type, keystore·gatekeeperd·KeyMint HAL 허용. 참조는 `device/generic/trusty/sepolicy/system_ext/private`.
- **완료 기준**
  - early boot에서 VM 시작.
  - KeyMint·SharedSecret VTS, 잠금/해제 동작.
  - 부팅 시간 측정(번갈아 비교).

### P4. Secretkeeper와 VTS (중간) — porting guide 2단계 마무리

- P3이 placeholder를 거치지 않고 TEE trusted HAL로 갔다: VM의 AuthMgr-FE가 TEE의 AuthMgr-BE에 DICE로 인증한 뒤 storage(RPMB, `storageproxyd` 경로)와 hwcrypto(shared secret)를 쓴다. 재부팅 뒤 PIN 해제도 P3에서 확인했다.
- 남은 것
  - Secretkeeper TA(TEE)와 HAL(지연 시작). virtmgr가 early boot에 찾는데 지금은 VINTF에 없다는 log가 남는다. pVM의 비밀 보관에 쓴다.
  - VTS(KeyMint, SharedSecret, SecureClock, Gatekeeper, RKP). 공개 배포본이 없어(plan.md 4절 "CTS의 Keystore module") AOSP의 test source를 AOSP 빌드 없이 빌드하는 경로가 필요하다.
  - KeyMint version: VM의 TA는 V6, release의 HAL library는 V5까지, AOSP VINTF는 V4로 선언한다. CTS 결과를 보고 맞춘다.
- 완료 기준: VTS 통과, CTS Keystore가 TEE 구성(통과 1,350, 실패 15)보다 나쁘지 않음.
- **결과 (2026-12-17)**: 같은 binary로 두 구성을 비교했다(VTS `logs/350` 끝, CTS `logs/353` 6절, 호출 시간 `logs/354`).

  | 시험 | TEE 구성 | VM 구성 |
  |---|---|---|
  | SharedSecret | 7/7 (+1 skip) | 7/7 (+1 skip) |
  | Gatekeeper | 14/14 | 14/14 |
  | SecureClock | 2/2. 21회 중 1회 실패(부팅 직후) | 2/2. 21회 중 5회 실패(왕복 50 ~ 170 ms, 허용 100 ms) |
  | KeyMint (355) | 7분. 실패 3: attestation ID 미설치(`CANNOT_ATTEST_IDS`) | 2시간 2분. 실패 2: AuthTest(Gatekeeper verify 약 5초, 허용 3초). 12-19 호출 시간을 줄인 뒤 23분, 실패 0 |
  | RKP default | CSR 시험 5건 실패(manufacturer 비어 있음) | 같은 5건 실패(release open-dice의 profile "android.18") |
  | RKP avf | RKP VM이 뜨지 않아 멈춤: TEE 셋에는 pvmfw 경로가 없다(P1a는 VM 셋의 `system_ext`에만) | 실패 3(VM DICE chain의 같은 profile) |
  | CTS Keystore | 63분. 1,350 / 15. 12-24: 1시간, 1,362 / 3 | 9시간 25분. 1,344 / 21. 12-24: 3시간 12분, 1,359 / 6(늘어난 3건은 시간 제한, `plan.md` 4절) |

  - 기능으로는 VM 구성이 TEE 구성보다 나쁘지 않다. CTS의 실패 15건과 RKP default 5건은 두 구성에서 같다. VM 구성에만 있는 실패는 모두 시간 제한이다.
  - 수치로는 CTS가 기준보다 6건 많다. 5건은 고정이다: 대량 import 4건, 긴 메시지 서명 1건. 잠금 해제 1건은 혼자 돌리면 통과한다. 원인은 key blob을 여는 호출의 고정 비용(0.25 ~ 0.3초)이다. 줄이는 방법은 6절에 둔다.
  - 그 사이에 고친 것:
    - TEE 영구 정지(Hafnium patch 0004, `logs/353`)
    - TA 연결 한도(`logs/352`)
    - Hafnium IPI 목록 경쟁 panic(`logs/351`)
    - KeyMint version은 release처럼 V5로 맞췄다.
  - Secretkeeper는 bootloader가 TA에 키를 물어야 해서 P1b와 함께 한다(plan.md 4절).

### P5. RoT와 provisioning (중간, RoT 블록 모델에 종속) — porting guide 3·4단계

- bootloader가 verified boot 상태, 부팅 key, patch level을 pvmfw reference DT와 host DT의 `/avf/reference`에 같은 값으로 넣는다. 그 뒤 `keymint_rot_nonsecure`를 끈다.
- attestation key·ID provisioning(`trusty/keymint/provisioning`), RKP 시험.

**P5a·P5b·P5c 완료 (2026-12-17)**: 사용자 지시 "P5a, P5b, P5c 까지 진행하자"(`logs/356`). P5d(DICE의 뿌리와 lock 상태를 RoT 블록 모델로)는 남겼다.

- **P5a: TEE KeyMint의 RoT를 bootloader가**
  - 방식: AOSP 방식대로 TEE 세션에서 KeyMint TA의 legacy port에 `SetBootParams`, `ConfigureBootPatchlevel`을 한 번씩 보낸다(`ql-tipc` keymaster client).
  - 값
    - AVB에서: lock 상태, verified boot 상태, vbmeta digest, 공개 key digest(unlocked면 0), boot patch level(vbmeta 속성 `com.android.build.boot.security_patch`).
    - boot image header에서: OS version과 patch level.
  - Rust TA의 `ConfigureBootPatchlevel` 명령 번호는 `0xd0000`이다. `ql-tipc` header에는 이 번호가 없어 `patches/trusty-external-trusty-bootloader/0002`로 더했다.
  - vendor HAL(`trusty_tee`)은 nonsecure 없이 빌드해 Android 속성으로 boot 값을 보내지 않는다.
  - TEE 세션 시간: 56 ms → 97 ~ 109 ms.
  - VM 구성의 RoT는 P1b의 reference DT 경로 그대로다. boot patch level은 AOSP처럼 고정값(TODO b/461481417)이다.
- **P5b·P5c: attestation ID와 key**
  - 도구는 Android 17 release의 AOSP 것을 AOSP 없이 빌드했다.
    - TEE: `trusty_keymaster_set_attestation_ids`, `trusty_keymaster_set_attestation_key`(`scripts/attestation_tools_build.sh`).
    - VM: `keymint_provisioning_tool`(`scripts/security_vm_android_build.sh`).
  - key는 AOSP test keybox(`keymaster_soft_attestation_keys.xml`, software attestation key와 chain)다.
  - `scripts/attestation_provision.sh`가 구성을 보고 도구를 넣고 돌린다. 기기당 한 번 하며, 새로 만든 기기는 secure storage가 비어 있다.
  - TEE: ID는 기기 속성과 `cmd phone get-imei` 값이다. 이 기기는 telephony에 IMEI가 없다. TA는 ID를 시작할 때 읽으므로 처음 넣은 뒤 재부팅이 필요하다.
  - VM: Android 17 security VM 설정(`KEYMINT_PROVISIONING_VIA_HAL`)대로 ID는 system_ext HAL이 부팅 때 넣고 key만 도구로 넣는다. AOSP가 전용 front-end가 생길 때까지로 둔 설정이라 그대로 따랐다.
    - IProvisioning에는 chain을 비우는 명령이 없어, 두 번 넣으면 인증서가 덧붙는다. script가 한 번만 넣는다.
    - 저장된 key를 쓰는지 확인(`logs/357`): 넣기 전의 attestation은 VM log에 "fall back to test key"를 남기고 넣은 뒤에는 남기지 않는다.
    - VM도 넣은 뒤 재부팅한다. TA는 인증서 chain을 첫 attestation 때 읽어 계속 쓰고 key는 매번 읽는다. 넣기 전에 attestation을 한 기기는 재부팅 전까지 옛 chain과 새 EC key가 어긋나 서명 검증이 실패한다(keybox의 RSA key는 software fallback과 같고 EC key는 다르다).
  - RKP-only 해제: Cuttlefish vendor `build.prop`의 `remote_provisioning.tee.rkp_only=1`이면 keystore2가 RKP 서버에서 온 key만 쓴다. 이 기기에는 서버가 없으므로 두 이미지 셋 모두 odm `build.prop`에서 0으로 바꿨다.
- **결과** (`logs/356`)

  | 시험 | TEE 구성 | VM 구성 |
  |---|---|---|
  | KeyMint VTS | 355건: 313 통과, 42 skip, **0 실패**(전: `CANNOT_ATTEST_IDS` 3건) | attestation 52건: 41 통과, 11 skip, 0 실패 |
  | RKP VTS | 35 / 26 / **2 실패**(전 6: manufacturer 4건 해결) | 31 / 24 / 8 실패(P1b와 같음: DICE profile "android.18") |
  | CTS Keystore | 1,969건: 통과 1,362, **실패 3**(전 15: attestation 14건 중 12건 해결) | attestation class 3개: 통과 24, 실패 2(TEE와 같은 locked 조건, 전 14) |

  - TEE 구성 CTS에 남은 실패
    - `KeyAttestationTest#test{Ec,Rsa}Attestation_DeviceLocked`: bootloader가 locked여야 한다(unlocked 개발 기기).
    - `CipherTest#testEmptyPlaintext...`: 전과 같은 화면 잠금 해제 시간.
  - RKP의 TEE 실패 2건(`verifyDiceIsImplementedWhenRequired`, `equalUdsPub...`): TEE KeyMint의 DICE chain이 UDS 하나뿐이다(sample hwbcc). P5d.
  - `scripts/trusty_hals_test.sh --reboot`: 두 구성 통과. TEE 구성에 "TEE KeyMint가 bootloader에서 RoT를 받음" 항목을 더했다.

## 6. 순서와 규모

- 순서 제안(처음): P0 → P1a → P2 → P3 → P4 → P1b·P5(RoT 블록 모델과 함께). P0~P3은 끝났다(2026-12-15).
- **다음 단계 (2026-12-15 저녁에 정함)**
  1. **P3에서 나온 정리 (2026-12-16에 함, `logs/349_security_vm_boot_wait_policy.log`)**
     - **재부팅이 가끔 recovery로**: VM KeyMint는 system_ext HAL이 boot 값을 보내기 전에는 키를 거절하고, vold는 `/data` 키를 읽다 실패하면 포기한다. AOSP에도 준비 신호가 없다(HAL init 파일의 TODO b/357821690). HAL이 값을 보낸 뒤 `trusty.security_vm.keymint.ready`를 세우고(`patches/trusty-system-core`), init이 late-fs(`/data` 마운트) 전에 기다린다. TEE storage를 위해 `storageproxyd`도 post-fs에 띄운다. 재부팅 3회 모두 정상.
     - **부팅 때 정책 compile(6초)**: Android build처럼 정책을 odm에 미리 compile해 넣는다(`scripts/secilc_build.sh`로 host `secilc`, 같은 인자로 stock 정책이 바이트까지 같게 나옴을 빌드마다 확인). init 1→2단계가 9초에서 2.5초.
     - **virtqueue 순서**: Linux처럼 full barrier(`virtio_mb`, `virtio_store_mb`)와 wrap을 고려한 `vring_need_event`(`patches/trusty-external-rust-android-crates-io/0002`). 동시 부하 5회 통과.
     - **crate 복사본**: 복사 대신 link로(687 MB → vendor 38 MB).
     - **VM KeyMint 연산 지연(약 0.25초)**: 표본으로 보니 VM이 쓰는 CPU는 한 core의 4분의 1이었다. 처음에는 DEBUG log·UBSAN이 드러나지 않는다고 봤으나 틀렸다. 2026-12-17 trace로 다시 보니 key blob을 여는 호출마다 DEBUG 줄 하나가 UART로 나가며 약 0.1초를 쓴다(`logs/354`, 5절 P3의 CTS 항목). 나머지는 TEE hwcrypto 호출과 VM의 10 ms poll 대기다.
     - **남긴 것**: `trusty_sleep`(busy-wait 대신 10 ms 잠)은 AOSP 빌드도 켜지 않아 그대로 둔다. VM↔TEE의 FF-A notification(pKVM이 guest에 알리지 않음)은 GKI의 동작이라 그대로.
     - 부팅 시간은 여전히 TEE 구성보다 30 ~ 40초 길다(2026-12-17에 zygote 기준 14초까지 줄였다, 아래 3): VM이 KeyMint를 준비하기까지 약 12초(VM 생성 1.2, pvmfw 1.8, Trusty 부팅 2.4, TA 1.5, AuthMgr 1, hwcrypto 연결 2.7, HAL 1.4)와 부팅 후반(KeyMint 연산).
  2. **P4 (2026-12-17에 끝냄, 5절 P4 결과)**: VTS·CTS를 TEE 구성과 비교. Secretkeeper는 P1b로.
  3. **KeyMint 호출 지연 (제안)**: key blob을 여는 호출 266 ms의 내역(`logs/354`)에서 줄일 수 있는 것.
     - (가) DEBUG 줄 107 ms: payload의 log level. AOSP는 userdebug 기기에 userdebug payload를 쓰고(`trusty/vendor/google/aosp/scripts/Android.bp`), 이 줄은 하드웨어에서는 1 ms도 안 걸린다. user payload로 바꾸면 Android 표준의 짝이 어긋난다. 시간 측정용 선택지로만 둔다.
     - (나) VM의 10 ms poll 대기 53 ms: pKVM이 FF-A notification을 guest에 넘기지 않아서다(GKI).
     - (다) exit 한 번 약 0.5 ms: QEMU에서 EL2 world switch와 crosvm까지의 경로 비용. QEMU 쪽 일이고 VM 구성 전체에 듣는다.
     - **한 것 (2026-12-17, `logs/357`)**: log는 그대로 두고 출력 비용을 줄였다. VM console이 16550A의 FIFO를 써서 글자당 exit가 2회에서 약 1회가 됐다(0.69 → 0.43 ms, `patches/trusty-trusty-kernel/0002`). launcher는 `early-fs`에 시작한다. zygote까지 52.8 → 49.0초, KeyMint 5회 6.8 ~ 8.0초(12-15: 9.3 ~ 11.0초).
     - **(다)의 내역**: VM이 시작하는 9초의 QEMU profile에서 가장 큰 것은 world switch 뒤의 page table walk(17 ~ 21 %)이고 나머지는 흩어져 있다. 크게 줄이려면 VMID별 TLB 보관이 필요하다.
     - **한 것 (2026-12-19, `logs/361`, plan.md 4절 "security VM의 KeyMint 호출 시간")**: `createOperation` 한 번을 EL별 기록으로 다시 나눠 보고 다섯 가지를 고쳤다. `createOperation` 195 → 121 ms, VTS KeyMint 2시간 2분 → 23분(실패 0). 부팅은 zygote까지 49.0 → 44.1초(TEE 구성 34.9초), `sys.boot_completed` 124.7 → 118.3초.
       - VM console을 virtio-console로 한 줄씩 보냄(crosvm이 16550과 같은 출력에 붙여 준다). log 내용은 그대로다.
       - Trusty kernel이 exception마다 ID register를 읽던 것을 한 번으로(TEE에서 Hafnium trap 485회, VM에서 pKVM trap 150회).
       - TEE console: `FFA_CONSOLE_LOG` 하나에 24자까지.
       - VM의 vsock bounce page를 공유한 채 재사용.
       - VM의 virtio-msg driver가 TEE를 기다리는 동안 CPU를 내줌(TEE가 그 CPU에서 돌아야 한다). (나)의 10 ms poll은 그대로다.
     - **그 뒤 생긴 멈춤과 수정**: VM이 빨라지자 AuthMgr-BE의 handover(BE → HAL)와 HAL의 client 조회(HAL → BE)가 겹쳐 부팅 한 번이 끝나지 않았다. 둘 다 thread가 하나라 서로를 기다린다. BE가 HAL을 2초까지만 기다리고 `CONNECTION_HANDOVER_FAILED`를 돌려주면 FE가 다시 요청한다. 최종 build의 부팅 13회 중 1회 겹쳤고 2.2초 뒤 승인됐다. BE가 HAL을 기다리지 않는 구조(유지하는 세션 + oneway handover)는 BE ↔ HAL protocol이 바뀌어 하지 않았다.
  4. **P1b (2026-12-17에 끝냄, 5절 P1b)**: LK가 pvmfw를 pKVM에 넘기고, DICE와 Secretkeeper key를 TEE에서 받는다. 하는 김에 VM의 RoT도 bootloader 경로가 됐다(아래 P5의 앞부분).
  5. **P5**: VM 구성의 RoT는 P1b에서 bootloader → pvmfw reference DT → VM KeyMint로 바뀌었다(`keymint_rot_nonsecure` 끔).
     - **P5a·b·c (2026-12-17에 끝냄, 5절 P5)**: TEE KeyMint의 RoT를 bootloader가(`ql-tipc` keymaster), attestation ID와 key provisioning(AOSP 도구, test keybox), RKP-only 해제.
     - **P5d (남은 것)**: DICE의 UDS를 RoT 블록 모델로(지금은 TEE hwbcc의 fake hwkey에서 나오고 chain이 UDS 하나뿐), lock 상태(locked 기기의 attestation). VM 경로의 boot patch level 고정값(AOSP TODO b/461481417)은 AOSP를 따른다.
  6. QEMU `0011`, `0012`: v11.1.4로 올리면서 뺐다(2026-12-17, 그 version에 들어 있다).
- 플랫폼 고유의 일은 P0~P2와 P1b(bootloader, pKVM–Hafnium FF-A)다. P3 이후는 AOSP 구성 요소를 AOSP 없이 빌드하고 넣는 일로, 지금까지 HAL 셋을 넣은 방식의 연장이다.
- 규모는 추정이다.
  - P0: 작음.
  - P1a: 중간. 설정 데이터 script, DICE chain 생성.
  - P2: 문제가 없으면 중간. Hafnium이나 pKVM을 고쳐야 하면 큼.
  - P3: 큼. Rust crate 추가, sepolicy, 이미지 구성.
  - P4: 중간.
  - P5: RoT 모델 작업량에 따름.
- 부팅 시간: P3부터 early VM이 부팅 경로에 들어간다. Trusty VM은 12 MiB라 작지만 pvmfw의 AVB 검증과 DICE가 TCG에서 돈다. 단계마다 측정한다.

## 7. 정해야 할 것

**정한 것 (2026-12-15, 사용자)**

1. KeyMint는 security VM으로 옮긴다("VM으로 옮기자"). TEE Trusty에는 trusted HAL(AuthMgr-BE, storage, hwcrypto)을 둔다.
2. pvmfw는 P1a로 시작한다. 사용자는 이것이 Android 권장이라는 가정으로 골랐는데, 표준은 bootloader 적재(P1b, `docs/abl.md`)이고 P1a는 AVF 문서의 개발 경로이자 AOSP QEMU Trusty 제품의 방식이라고 알렸다. P1a로 동작을 확인한 뒤 P1b로 옮긴다.
3. 이미지 범위는 Android 표준을 따른다: launcher, `early_vms.xml`, 정책, VM용 KeyMint HAL은 `system_ext`, 선택은 vendor APEX 속성.
4. launcher는 AOSP Rust launcher를 그대로 빌드한다(가).

**처음에 올린 질문**

1. **KeyMint를 어디에 둘지**: TEE와 security VM을 둘 다 두고 속성으로 바꿀지, VM으로 옮길지. AOSP 방향은 KeyMint·Gatekeeper는 VM에, TEE에는 trusted HAL(storage, hwcrypto, AuthMgr-BE)을 둔다.
2. **pvmfw 적재 주체**: P1a(`hypervisor.pvmfw.path`)로 시작하고 P1b(LK 적재)로 옮기는 순서.
3. **이미지 범위**: launcher와 정책이 `system_ext`에 있어야 하면 지금의 odm overlay를 넘어 `system_ext`도 다시 만든다.
4. **launcher 구현**: AOSP Rust launcher를 그대로 빌드(가)할지, AVF C API로 작게 쓸지(나). (가)는 AOSP와 같고 crate가 늘어난다. (나)는 코드가 작지만 AOSP와 달라진다.

## 8. 참고

- `packages/modules/Virtualization/guest/trusty/docs/trusty_vm.md`, `docs/security_vm/*.md`(특히 `porting_guide.md`, `device_config.md`)
- `packages/modules/Virtualization/guest/pvmfw/README.md`, `docs/abl.md`, `docs/early_vm.md`, `docs/pvm_dice_chain.md`
- `trusty/device/arm/generic-arm64/project/vm-arm64-security-inc.mk`, `vm-arm64-security-placeholder-trusted-hal-inc.mk`, `generic-arm-tz-inc.mk`
- `external/trusty/lk/dev/virtio/vsock-rust/src/msg/{driver,device}`
- `src/kernel/common/arch/arm64/kvm/hyp/nvhe/ffa.c`, `arch/arm64/kvm/pkvm.c`
- `device/generic/trusty`(android-17.0.0_r2): `qemu_trusty_base.mk`, `pvmfw/Android.bp`
