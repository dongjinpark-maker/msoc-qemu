# HISTORY.md — 합치기 전의 변경 이력

2026-12-13에 git history를 commit 하나로 합쳤다(`plan.md` 4절 "저장소 정리"). 이 파일은 그 전 commit 38개(2026-12-10 21:34 ~ 12-13 22:10, tag 25개)가 무엇을 바꿨는지를 단계별로 줄여 적은 것이다. 단계마다의 결과와 알아 둘 것은 `plan.md` 4절, 구조는 `architecture.md`에 있다. 괄호 안은 그때의 tag 이름이다. tag는 지금 저장소에 없고, `plan.md`의 옛 기록에 이름으로만 남아 있다.

## 2026-12-10 — 기본 동작에서 EL3 체인까지

| 단계 | 바뀐 것 |
|---|---|
| S1 (`s1-done`) | 사전 빌드 Cuttlefish arm64 이미지(Android 17, build 17174557)를 `cvd`와 QEMU(TCG)로 부팅. WSL2에 없는 vhost-vsock을 QEMU wrapper와 adb proxy로 우회. smoke test 추가 |
| S3a (`s3a-done`) | Cuttlefish에 들어 있는 QEMU 대신 source에서 빌드한 QEMU 11.1.0으로 같은 Android를 부팅 |
| S3b (`s3b-done`) | upstream LK를 그 QEMU에서 단독 부팅. 필요한 LK 수정은 `patches/lk/`로 |
| S3c (`s3c-boot`) | U-Boot 자리에 LK를 넣어 Android 부팅. Exynos850 LK의 부팅 흐름(`exynos_main`, boot 명령, fastboot)을 overlay(`bootloader/`)로 이식. AVB 검증, bootconfig, 부팅 mode 처리 |
| S3d (`s3d-done`) | TF-A BL1 → BL2 → BL31 → LK의 EL3 체인으로 Android 부팅. LK fastboot. 이 단계에서 얻은 작업 규칙을 `plan.md`에 적음 |

## 2026-12-11 — 자체 머신, 서명 검증, secure world, FF-A

| 단계 | 바뀐 것 |
|---|---|
| S3e (`s3e-done`) | QEMU 머신 타입 `msoc`(`machine/hw/arm/msoc.c`): Exynos850을 참고한 memory map, 자체 TF-A 플랫폼(`tfa/plat/msoc`)과 LK 플랫폼. wrapper가 guest 재부팅 사이에 Cuttlefish sensor channel을 막아 줌 |
| S3f (`s3f-done`) | 고정 slot의 boot storage(`boot0.img`)와 단계 사이 서명 검증. 변조 시험(`scripts/msoc_tamper_test.sh`) |
| S4, S5 (`s4-done`, `s5-done`) | Trusty를 BL32로. kernel을 EL2에서 시작해 pKVM 사용. S-EL2에 Hafnium |
| P-384 (`p384-done`) | 서명을 RSA에서 ECDSA P-384로(기본값) |
| 문서 | 그때의 구성(`msoc`, P-384, Trusty, pKVM, Hafnium)으로 `architecture.md`와 overview page 정리 |
| S2 (`s2-done`) | kernel module과 test program의 구조(`modules/`, `apps/`, `scripts/ko_build.sh`, `ko_test.sh`). 사전 빌드 GKI에 맞춰 out-of-tree로 빌드. sample `msoc_test` |
| FF-A (`ffa-done`, `ffa-mem-notif-done`) | normal world에서 FF-A: kernel의 `arm_ffa`를 vendor module로, Hafnium 아래 test partition과 client module. 이어서 memory sharing과 notification |
| Trusty partition (`trusty-sp-done`) | Trusty를 Hafnium의 secure partition으로 올리고 Android에서 FF-A로 호출 |
| Trusty driver (`tipc-done`) | Trusty의 Linux driver를 vendor module로, TIPC 왕복. 멈춤의 원인이던 QEMU의 `WFE` 동작을 patch(`patches/qemu/0002`) |
| 자동 로드 (`autoload-done`) | Trusty driver를 부팅 때 올림: vendor ramdisk 조각을 붙인 `vendor_boot`와 다시 서명한 vbmeta(`scripts/vendor_boot_build.sh`), launch의 이미지 선택 |

## 2026-12-12 — 검토 반영, LK 수정, MSOC 단계 구조

| 단계 | 바뀐 것 |
|---|---|
| 자동 로드 검토 (`autoload-review-done`) | Codex 검토에서 나온 결함 10개를 code와 대조해 반영: image set을 만든 입력의 기록(`inputs.txt`)과 `--check`로 낡거나 섞인 set을 거부, module 의존 관계와 이름 충돌 처리, 검사 script(`scripts/vendor_boot_test.sh`) |
| overview | Boot Explorer(부팅 순서 재생)와 SoC 실습 page |
| LK trylock (`lk-trylock-done`) | 단일 CPU arm64 빌드의 `arch_spin_trylock()`이 lock을 잡지 않던 문제를 고침(`patches/lk/0008`). upstream의 수정(`700da55`, 2026-11-30)과 같은 세 줄임을 확인하고 upstream의 test로 검증. upstream에는 보내지 않기로 함 |
| 단계 이름 (`exynos-names-done`) | 부팅 단계를 Exynos 표기로: iROM, BL1, EPBL, BL2, EL3_Monitor. console 출력도 같은 이름 |
| BL1, EPBL (`bl1-epbl-stub-done`) | BL1과 EPBL을 다음 단계로 jump만 하는 4 KiB block으로 추가 |
| EPBL at EL3 (`epbl-smc-done`) | EPBL이 EL3에 남아 BL2의 SMC를 받는 구조 |
| BL2 at EL1 (`nsbl2-done`) | EPBL이 뒤의 이미지를 올리고 검증. BL2는 non-secure EL1에서 도는 초기화 단계. 기기에서 확인하고 문서 반영. 느렸던 한 번의 측정은 host 부하 탓임을 다시 재서 확인 |

## 2026-12-13 — 동작 시간, CPU 8개, KeyMint와 Gatekeeper

| 단계 | 바뀐 것 |
|---|---|
| 동작 시간 (`boot-time-done`) | firmware에 자체 SHA-384와 P-384 검증 code, guest RAM을 memfd로, QEMU patch(`patches/qemu/0003` ~ `0008`: TLB flush 줄이기, float 비교, counter register 읽기). firmware 3.55초 → 0.50초, reboot부터 `sys.boot_completed`까지 268.6초 → 135.6 ~ 153.7초(CPU 4개일 때). 측정 도구(`scripts/boot_timeline.py`, `fw_time.py`, `qprof/`) |
| CPU 8개 (`cpu8-done`) | vCPU를 4개에서 8개로. QEMU가 모든 CPU의 TLB를 CPU를 세우지 않고 비우는 patch(`patches/qemu/0009`, `0010`) |
| Trusty HAL (`trusty-hals-done`) | Android의 KeyMint, Gatekeeper, secure storage를 Trusty에서: odm partition에 Trusty용 HAL, RPMB는 host의 mock(`scripts/trusty_hals_build.sh`, `trusty_hals_test.sh`) |
| 화면 | `scripts/screen_view.py`: 기기 화면을 browser로, mouse를 touch로 |
| 이름 | `exynos_main`과 `lk-exynos`를 다른 이름으로 바꿨다가 되돌림. 저장소는 공개하지 않기로 함 |

## 합친 뒤 (2026-12-13 밤 ~ 12-14)

2026-12-14에 이 구간의 commit 9개도 하나로 합쳤다.

| 날짜 | 바뀐 것 |
|---|---|
| 12-13 밤 | script 24개가 자기 위치에서 저장소를 찾게 함, `scripts/qemu_build.sh`. 다른 경로의 새 clone에서 받기부터 부팅과 시험까지 재현. 그때 찾은 것 둘을 고침: `rpmb_dev`가 `src/trusty` 안의 library를 가리키던 것, vbmeta 크기가 cvd의 padding에 따라 달라지던 것 |
| 12-14 | 부팅 시간 재확인, `cvd start`에 flag가 필요하다는 기록. `README.md`와 이 파일 추가. 문서와 log에서 home 경로의 이름 제거. Boot Explorer를 KeyMint 이후의 상태로 고치고 발표 자료(`overview/briefing/`)를 넣음. `plan.md` 4절과 `logs/`를 줄임 |

합치기 전의 commit 자체는 저장소에 없다. 합칠 때마다 만든 bundle(`build/git-history-2026-12-13.bundle`, `build/git-history-2026-12-14.bundle`)은 작업한 PC에만 있고 git에는 들어가지 않는다.

## 2026-12-14부터

이 구간의 commit은 합치지 않았다. 내용은 `plan.md` 4절의 같은 날짜 절에 있다.

| 날짜 | 바뀐 것 |
|---|---|
| 12-14 | GitHub의 비공개 저장소에 backup push. CTS Keystore module을 plain Tradefed로 실행하는 script(`scripts/cts_fetch.sh`, `cts_run.sh`, `zip_remote.py`): 통과 1,302, 실패 63(ML-DSA 49) |
| 12-15 | Trusty tree 전체를 Android 17 release(`android-17.0.0_r2`)로. release의 Hafnium·Trusty에 맞춘 수정(Trusty `STATIC` boot protocol, EL3 TRNG, Hafnium의 `FFA_INTERRUPT` patch). `aidl`과 KeyMint V5 HAL을 소스에서 빌드: CTS 통과 1,350, 실패 15 |
| 12-15 | Gatekeeper HAL과 `storageproxyd`도 Android 17 소스에서 빌드(`scripts/gatekeeper_storage_build.sh`), odm의 Android 16 library 여섯 제거. HAL 시험의 SELinux 검사가 logcat도 봄. CTS 잠금 해제 실패의 원인 기록(SystemUI 처리 시간). 쓰지 않는 빌드 결과와 git object 약 5.8 GB 정리. 한 장 요약(`overview/brief/`). 예전 overview 페이지(Boot Explorer, 발표 자료, SoC 실습)와 그 게시 script, 그 페이지만 가리키던 log 셋 삭제 |
| 12-15 | security VM(pKVM pVM의 Trusty)으로 KeyMint·Gatekeeper: hypervisor 속성, pvmfw(개발 경로), VM↔TEE(virtio-msg over FF-A), launcher·`system_ext`·정책, TEE hwcrypto HAL. 동시 사용 멈춤(Trusty virtio crate의 PCI 알림 경쟁)과 QEMU의 store-release → load-acquire 순서(`patches/qemu/0011`)를 고침. TEE 구성 대비 부팅 +29 ~ 44초 |
| 12-16 | P3 정리(부팅 때 VM KeyMint 대기, 정책 precompile, virtqueue barrier). P4: KeyMint·RKP·SharedSecret·SecureClock·Gatekeeper VTS를 Android 17 소스에서 빌드(`scripts/vts_build.sh`), RKP DICE marker, KeyMint V5 정렬, Hafnium IPI 목록 경쟁 panic 수정, VM→TEE vsock 대기에 다시 알림 |
| 12-17 | P4 마무리: VM 구성 CTS 중 TEE 영구 정지(Hafnium이 vCPU를 다시 보고하지 않음, Hafnium patch `0004`). CTS Keystore VM 1,344 / 21(TEE 1,350 / 15, 늘어난 6건은 시간 제한), VTS를 TEE 구성과 비교. VM KeyMint 호출 시간 분석(userdebug payload의 UART DEBUG 줄 0.1초) |
| 12-17 | P1b: LK가 `pvmfw`를 AVB로 검증해 pKVM에 넘김(reserved-memory, 설정 v1.2), 개발 경로 제거. LK 안의 DICE(open-dice, Ed25519), AOSP `ql-tipc`를 FF-A 1.2로 고쳐 TEE 세션(hwbcc DICE, Secretkeeper key). Secretkeeper TA·HAL, reference DT에 Secretkeeper key와 RoT. Trusty 호환 VM 충돌, VM KeyMint의 DT RoT(unlocked key 0) 수정. 두 구성에서 Microdroid가 Secretkeeper 사용, TEE 구성 RKP avf가 끝까지 돎(`logs/355`) |
| 12-17 | P5a·b·c: LK의 TEE 세션이 TEE KeyMint에 RoT를 넘김(`ql-tipc` keymaster, `ConfigureBootPatchlevel` patch), TEE용 HAL에서 nonsecure 제거. attestation ID·key를 AOSP 도구와 test keybox로 넣는 script(`scripts/attestation_tools_build.sh`, `attestation_provision.sh`, VM용 `keymint_provisioning_tool`). RKP-only 해제. TEE 구성 KeyMint VTS 실패 0, CTS Keystore 1,362 / 3(`logs/356`) |
| 12-17 | 점검과 부팅 시간: QEMU TCG의 곱셈 오류(`patches/qemu/0012`)로 부팅 뒤 `mediaextractor`가 crash를 되풀이하던 것 해결. VM console의 FIFO 사용과 launcher의 이른 시작으로 VM 구성 부팅 약 5초 단축. 부팅 시간이 두 무리로 갈리는 원인 기록. attestation을 넣은 뒤 VM 구성도 재부팅 필요(`logs/357`) |
| 12-17 | QEMU v11.1.0 → v11.1.4(`patches/qemu` 12개 → 10개), 두 구성의 시험을 다시 통과(`logs/358`). patch 목록 `patches/README.md`, 설명이 없던 patch 14개에 이유. `src_fetch.sh`가 patch된 소스에서 다시 돌 때 멈추던 것 수정 |
| 12-17 | KeyMint 서명 왕복을 EL별로 기록하는 QEMU plugin과 시험 앱(`scripts/rtrace`), 실제 기록을 단계별로 보여 주는 WebGL page(`overview/roundtrip/`, `logs/359`) |
| 12-18 | AuthMgr 기록: security VM을 다시 시작해 1단계(VM 인증)와 2단계(연결 승인)의 메시지를 기록(`scripts/rtrace/run_authmgr.sh`, `analyze.py authmgr`), page `overview/authmgr/`(`logs/360`) |
| 12-19 | security VM의 KeyMint 호출 시간: `createOperation` 195 → 121 ms, VTS KeyMint 2시간 2분 → 23분(VM console을 virtio-console로, ID register trap 제거, TEE console 묶음, 공유 page 재사용, VM↔TEE 대기 중 CPU 양보). 빨라진 뒤 드러난 AuthMgr-BE ↔ HAL 상호 대기를 대기 상한과 재요청으로 수정(`logs/361`, `scripts/security_vm_perf.sh`) |
| 12-19 | 회귀 시험 묶음 `scripts/regress.sh`: `sanity`(2분), `full`(두 구성의 시험과 VTS), `boots`(반복 재부팅과 멈춘 부팅 감시) |
| 12-20 | 주소를 Exynos 2600 기준으로 옮기고 always-on sub-system(APM0, ASM)을 추가: Cortex-M55 core, mailbox, ESCA v3 firmware(`subsys/esca`), EPBL의 검증과 적재, kernel의 ESCA driver. sub-system core는 512 MHz 단계(QEMU patch `0011`, `0012`, `logs/362`, `363`) |
| 12-22 | 저장 장치를 UFS로: iROM의 첫 이미지부터 Android의 disk, Trusty의 RPMB까지. `/data` 암호화는 FMP(QEMU patch `0013` ~ `0017`, `reports/ufs_plan.md`) |
| 12-23 | FMP의 HW-wrapped key: wrapping key는 Trusty의 FMP TA가 넣고, Android는 AOSP의 `wrappedkey`를 쓴다(QEMU patch `0018`, `reports/fmp_wrapped_key_plan.md`). key 흐름 page `overview/keyflow/` |
| 12-25 | bus error를 SoC의 core처럼 보고: store와 device register의 load는 SError, Write-Back memory의 load는 동기 abort(QEMU patch `0020`, 머신 옵션 `async-abort`, `scripts/serror_test.sh`) |
| 12-24 | 전체 회귀 시험. swap된 page에 쓴 내용이 사라지던 QEMU의 문제(patch `0019`)와 monitor의 `info cpus`가 QEMU를 abort시키던 것 수정, `scripts/mem_test.sh`. CTS Keystore TEE 1,362 / 3, VM 1,359 / 6 |
| 12-26 | SFR 영역의 빈 주소가 0 대신 decode error로 응답(AP는 SError, sub-system core는 BusFault, 머신 옵션 `empty-sfr`) |
