# storage를 UFS로: 부팅, RPMB, FMP, Android Home까지

2026-12-22. `msoc`의 storage를 virtio-blk에서 UFS로 바꾸는 계획.

## 1. 목표와 범위

- **목표**: iROM이 UFS boot LU에서 첫 이미지를 읽는 것부터 Android Home까지, disk 접근이 모두 UFS를 지나는 상태. RPMB는 UFS의 RPMB LU, `/data` 암호화는 FMP(표준 이름 ICE)의 raw key slot.
- **대상**: VM 구성(security VM)과 TEE 구성 둘 다. VM 구성에서 먼저 올리고 TEE 구성을 확인.
- **기존 `/data`는 보존하지 않는다.**
- **이번 범위에 넣지 않는 것**: HW-wrapped key(FMP mode 0. 2026-12-23에 따로 함, `reports/fmp_wrapped_key_plan.md`), TZPC/TZASC의 본격 구현, CMU와 DVFS(gear scaling 포함), suspend 중 전원 차단, PHY의 아날로그 동작(eye monitor, gear별 SNR).

## 2. 결정

사용자 결정 (2026-12-22):

| 항목 | 결정 |
|---|---|
| kernel host driver | Galaxy S26 `ufs-exynos`(본체, CAL, FMP)를 GKI 6.18 module로 옮김 |
| 첫 부팅 단계 | iROM, BL1, EPBL부터 UFS boot LU에서 읽음 |
| queue 방식 | single doorbell로 Home까지, 그 뒤 MCQ와 queue별 SPI |
| disk 배치 | OS disk, persistent disk, sdcard 모두 UFS |

구현하면서 정한 것:

| 항목 | 결정 | 이유 |
|---|---|---|
| QEMU 공통부 | upstream v11.2.0의 `hw/ufs`를 backport하고 그 위에 추가 | sysbus 분리, host reset, task management가 이미 있음 |
| Exynos 고유부 | 새 파일 `machine/hw/arm/msoc_ufs.c` | upstream 파일에는 표준 기능만 추가 |
| 주소, interrupt | Exynos 2600 값. `0x38100000`, SPI 829 (MCQ 830 ~ 840) | `virt`의 SPI 수(256)를 `msoc`에서만 늘림 |
| PHY | register 저장과 lock bit만 | 사용하는 CAL이 polling하는 bit만 필요 |
| block 크기 | 4096 (UFS 규격의 최소값) | GPT를 4K 기준으로 다시 씀. partition은 모두 4K 정렬이라 data는 그대로. 첫 partition이 20 KiB에서 시작하므로 entry 수는 128이 아니라 96 |
| 부팅 storage 선택 | `-machine msoc,ufs=on`. iROM은 PMU의 `OM_STAT`를 읽어 UFS와 flash 중 선택 | 실제 SoC의 OM pin과 같은 방식. virtio 구성은 같은 firmware로 계속 동작 |
| UFS의 소유자 | `D_TZPC_UFS`의 1 bit. 0 = secure(reset 값), 1 = non-secure. 0이면 DMA가 secure이고 register도 secure 접근만 받음 | iROM과 EPBL은 secure 내부 RAM으로 DMA해야 하고, 그동안 non-secure EL1의 BL2가 돈다. EPBL이 LK로 가기 전에 1로 바꿈. flash로 부팅하면(2a) 처음부터 1 |
| RPMB 상태 | host 파일 하나 (key, write counter, data) | guest reboot마다 QEMU가 새로 뜸 |
| boot LU 선택(`bBootLunEn`) | 저장하지 않음. QEMU가 뜰 때마다 있는 것 중 낮은 번호(A)에서 시작 | 바꾸는 쪽(firmware update)이 아직 없음 |

UFS의 DMA 속성 bit는 "TZ를 모르는 master의 secure 속성을 TZPC 값으로 정한다"는 요구의 첫 사례다. 속성은 `msoc_ufs.c`의 DMA 출구 한 곳에서만 붙이므로, 세 가지 security domain의 bit 정의가 정해지면 그 자리를 넓힌다.

## 3. 배치

| LU | 내용 | host 파일 |
|---|---|---|
| LU0 | OS disk (GPT) | Cuttlefish의 `overlay.img` |
| LU1 | persistent disk (GPT) | `persistent_composite_overlay.img` |
| LU2 | sdcard | `sdcard_overlay.img` |
| LU4 (boot A), LU5 (boot B) | boot storage 이미지 (지금의 `boot0.img` 배치 그대로) | `build/msoc/boot0.img`, 읽기 전용 |
| RPMB W-LU | 16 MiB | instance 디렉터리의 새 파일 |

- iROM과 EPBL은 Boot W-LU(`0xB0`)를 읽는다. 어느 쪽이 보일지는 `bBootLunEn` attribute가 정한다(값은 QEMU를 다시 띄우면 A로 돌아감).
- register 영역은 2600 device tree의 여덟 영역(HCI, UniPro, FMP, PHY, CPORT, PCS, MCQ, SQD)과 `SYSREG_UFS` `0x38020000`, `D_TZPC_UFS` `0x38010000`(주소는 Exynos850의 배치 규칙에서 유추).

## 4. 단계

각 단계는 검증을 통과해야 다음으로 간다. 켜져 있는 기기가 읽는 파일은 덮어쓰지 않고 옆 디렉터리에 빌드한다(`QEMU_BUILD_DIR` 등).

### 1단계. UFS block과 host driver (기기 없이)

- **QEMU**
  - patch `0013`: v11.2.0 `hw/ufs` backport. 시험용 fault injection 포함.
  - patch `0014`: 파생 머신이 SPI 수를 정할 수 있게.
  - patch `0015`: `hw/ufs`에 표준 기능 추가. boot LU와 Boot W-LU, `UTRLCLR`, DME attribute와 link 상태를 host model에 넘기는 hook.
  - `msoc_ufs.c`: HCI vendor register(`HCI_SW_RST`, `HCI_GPIO_OUT`, clock 제어, AH8 상태), UniPro의 memory-mapped attribute, PMA의 lock bit, FMP selftest 상태, `SYSREG_UFS`, PMU의 `phy_iso`.
  - device tree node는 2600 것에서 이 머신에 없는 것(pinctrl, devfreq, AH8, always-on, ESI, PM QoS)을 뺀 형태.
- **kernel**: `modules/ufs_exynos`. vendor source와 6.18의 차이는 네 가지다. `pwr_change_notify` 인자와 `negotiate_pwr_mode`, `hba->res[]` 제거, `program_key` op 제거, `blk_crypto` 이름 변경. PM QoS, cpupm, itmon, perf, memlogger, debug snapshot, PMU 접근은 얇은 대체 코드. CAL의 완료 bit timeout은 vendor kernel에서 조용히 지나가므로 log를 남김.
- **시험 환경**: `scripts/ufs_test.sh`. `msoc`에서 GKI kernel과 module, 작은 init(`tests/ufs/init.c`)만 실행.
- **검증**
  - kernel log에서 link start-up, HS-G5 2 lane, `sda` ~ `sdc`와 partition이 보임.
  - 쓰고 다시 읽은 값의 비교, 동시 접근 32개, hibernate 뒤의 첫 읽기. 명령 하나를 붙잡아 abort 성공, abort 실패(host reset), 무응답 경로를 실행.
  - 소유자 bit가 0일 때 non-secure 접근이 register에 닿지 않음(qtest). secure DMA는 qtest로 만들 수 없어 2b의 iROM에서 확인.

### 2단계. UFS로 부팅해 Home까지

**2a. LK와 Android** (boot storage는 아직 flash)

- LK: `bootloader/dev/ufs`. polling 방식, 한 명령에 여러 PRDT로 큰 읽기, LU마다 `bio` 장치(`ufs0`, `ufs1`). A/B metadata를 위해 쓰기도 지원(4K보다 작은 쓰기는 LK `bio`의 read-modify-write). kernel로 가기 전에 controller 정지(HCE = 0). `part.c`는 virtio와 UFS를 모두 찾음. `androidboot.boot_devices`는 부팅한 disk의 장치로.
- host: GPT를 overlay 안에서 4K 기준으로 다시 쓰는 script(GPT 영역 두 곳, 약 30 KB만 바뀜). virtio용 overlay와 섞이지 않게 UFS용 overlay를 따로 둠. 원본 이미지가 바뀌면 overlay를 새로 만들고, guest reboot에서는 유지. sdcard는 4096 byte sector FAT으로 새로 format.
- Android: `ufs_exynos`를 first-stage에서 적재. fstab은 sdcard 줄만 다른 사본을 `odm`과 vendor ramdisk에 둠(fs_mgr가 `/odm/etc`를 먼저 봄).
- wrapper: `STORAGE_SELECT=ufs|virtio`. virtio-blk 세 개를 빼면 RPMB mock의 port 번호(`vport14p1`)가 바뀌므로 3단계까지는 빈자리를 채우거나 이름으로 찾음.

**2b. iROM부터**

- iROM과 EPBL: TF-A의 `drivers/ufs/ufs.c`에 msoc PHY 초기화를 붙이고 `io_block`으로 slot을 읽음. iROM이 link를 올리고 EPBL은 그대로 이어받음. LK부터는 host reset으로 다시 시작.
  - `ufs_init()`은 LU 0 ~ 7을 모두 열거하고 없는 LU에서 assert하므로 Boot W-LU만 여는 짧은 초기화를 추가.
  - slot 주소는 flash의 절대 주소이므로 LU 안의 offset으로 바꿈. UFS register 영역을 BL1, BL2, BL31의 MMU 표에 추가.
- 이미지 검증 순서: 지금과 같음. secure 이미지는 secure 내부 RAM으로 읽은 사본을, non-secure에서 도는 이미지(BL2, LK)는 적재된 자리에서 검증.
- EPBL은 마지막에 UFS를 멈추고(HCE = 0) DMA 속성을 non-secure로 바꾼 뒤 EL3_Monitor로 감.
- `scripts/msoc_tamper_test.sh`는 두 storage에서 모두 실행.

- **검증**: 두 구성에서 Android Home, `scripts/regress.sh sanity`, guest reboot 두 번, A/B metadata 쓰기가 남음, tamper 시험 전부, 화면 capture. QEMU 명령에 virtio-blk와 pflash `boot0`이 없음. boot A와 B에 다른 이미지를 넣고 `bBootLunEn`으로 바뀌는지 확인.

### 3단계. RPMB

- patch `0016`: `hw/ufs`에 RPMB W-LU. SECURITY PROTOCOL IN/OUT, key program, counter 읽기, 인증된 쓰기와 읽기, 결과 읽기. HMAC-SHA-256은 GLib의 것을 사용하고 순서는 eMMC 모델(`hw/sd/sd.c`)을 따름. eMMC 모델에 없는 여러 frame 쓰기는 추가(Trusty의 block은 frame 2개, MAC은 마지막 frame에 하나).
- Trusty: storage 서비스의 RPMB protocol을 MMC에서 UFS로(`STORAGE_RPMB_PROTOCOL`). 차이는 읽기 요청 frame에 block 수를 채우는 것뿐이고 host의 mock은 그 값을 보지 않으므로, 빌드 하나를 두 storage에서 같이 씀.
- key는 지금처럼 Trusty가 첫 부팅에 program.
- Android: `sg` module, `storageproxyd -t ufs -r /dev/sg1`, ueventd와 file_contexts. 장치와 방식은 init이 `ro.boot.boot_devices`를 보고 고름. `SECURITY PROTOCOL` 명령은 kernel의 SG_IO 허용 목록에 없어 `CAP_SYS_RAWIO`가 필요하고, UFS 방식의 `storageproxyd`는 wake lock을 잡으므로 SELinux 정책을 추가(`android/odm-trusty/storageproxyd.cil`).
- wrapper에서 `rpmb_dev`는 virtio 구성에서만 실행.
- `sg` 번호: `ufshcd`가 W-LU를 device, RPMB, boot 순서로 먼저 붙이므로 RPMB는 항상 `sg1`.
- `storageproxyd`가 SCSI 오류를 성공으로 넘기는 부분은 AOSP의 문제이므로 고치지 않음.
- **검증**: Trusty storage 시험(`scripts/trusty_hals_test.sh`), reboot 뒤에도 secure storage의 파일과 Android 잠금이 유지됨, counter가 줄지 않음, 틀린 MAC과 지난 counter의 쓰기가 거절됨, key 재program이 거절됨.

### 4단계. FMP (raw key)

이 단계의 raw key는 2026-12-23에 HW-wrapped key로 바뀌었다(`reports/fmp_wrapped_key_plan.md`). 아래는 raw key 때의 구성이고, 비교용으로 남아 있다.

- **QEMU**: patch `0017`(표준 부분)과 `msoc_ufs.c`(FMP). `CAP.CS`, CCAP, crypto capability, configuration array(`0x2000`, slot마다 `0x80`, 32개), key mode register, `FMP_KW_KEYVALID`. AES-256-XTS, data unit 4096. 암호화는 UFS와 host 이미지 사이에서만 하고 guest memory의 원본은 건드리지 않음(bounce buffer). host AES 명령을 쓰는 QEMU 내부 함수 사용.
- **EL3_Monitor**: `tfa/plat/msoc/msoc_sip_svc.c`. `SMC_CMD_FMP`, `SMC_CMD_FMP_RESUME`, `SMC_CMD_SMU`. FMP mode register는 secure에서만 쓸 수 있고 reset 값은 HW-wrapped key라서, 이 호출 없이는 key slot이 raw key를 받지 않음. 이 register의 offset은 공개된 source에 없어 모델에서 정함.
- **kernel**: vendor의 `ufs-exynos-fmp.c`를 `CONFIG_KEYS_IN_CUSTOM_KEYSLOT`(raw key)으로 module에 넣음. mode 요청, self-test 확인, resume 뒤 복구는 vendor code가, key slot 쓰기는 GKI 표준 경로(`ufshcd-crypto.c`)가 맡음. vendor의 `program_key` op은 6.18에 없음.
- **검증**
  - `/data`가 software fallback 없이 FMP로 동작(`/sys/block/sda/queue/crypto`, key slot program log).
  - 알려진 key로 쓴 block의 host 이미지 내용이 독립 구현(Python `cryptography`)의 AES-XTS 결과와 같음. DUN은 64 bit 전체(fscrypt는 상위 32 bit에 inode 번호), 여러 data unit, PRDT 경계를 걸친 buffer 포함.
  - `/data`에 쓴 문자열이 host 이미지에서 나오지 않음. key를 지운 slot의 요청은 error.
  - reset 뒤 key slot 복구.
  - 순차 읽기와 쓰기 속도, 부팅 시간을 software 암호화와 비교.

### 5단계. MCQ (선택 항목으로 미룸)

2026-12-24에 UFS 작업에서 뺐다. 없어서 안 되는 기능이 없고, 속도도 나아질 것으로 보지 않는다(재 보지는 않았다). vendor driver의 MCQ 경로를 볼 일이 생기면 아래대로 한다.

- queue마다 SPI 하나(2600 device tree는 830 ~ 839, 10개), 동작 register 위치(SQD `0x38140000`, queue 간격 `0x1000`)를 host가 지정할 수 있게 확장. queue 수와 affinity는 CPU 수에 맞춤. vendor driver의 MCQ 경로와 `ufs,affinity-irq` 사용. ESI(MSI)는 쓰지 않음.
- **검증**: 1 ~ 4단계 검증 중 Home, RPMB, FMP를 MCQ에서 다시. doorbell과의 부팅 시간과 fio 비교. 나빠지면 doorbell을 기본으로 두고 MCQ는 선택으로.

### 6단계. 정리

- 기본값을 UFS로 바꿈. virtio 구성은 선택으로 남기고 부팅만 확인.
- 부팅 시간 비교(virtio와 번갈아 측정), `architecture.md`, `plan.md`, `patches/README.md`, brief 문서 반영.

## 5. 위험과 대응

| 위험 | 대응 |
|---|---|
| vendor driver가 모델에 없는 상태 bit를 기다림 | 1단계에서 미구현 register 접근을 모두 log로 남기고, 값이 의미 있는 것만 구현 |
| link 복구 경로가 실제와 달라 error handler가 반복 | 1단계에서 강제 reset과 abort를 시험 |
| SPI가 늘어 GIC 모델이 느려짐 | SPI 928개까지. 부팅 시간을 번갈아 비교 |
| iROM 크기와 EPBL slot(76 KiB) 초과 | 지금 각각 37 KB, 47 KB. driver는 약 10 KB |
| 4K GPT를 쓴 overlay를 Cuttlefish가 새로 만듦 | wrapper가 QEMU를 띄울 때마다 header를 확인하고 필요하면 다시 씀 |
| FMP의 AES가 I/O를 느리게 함 | host AES 명령 사용. 측정해 필요하면 worker thread로 |
| pKVM이 UFS register나 SMC를 막음 | host SMC는 EL3로 전달됨(ESCA에서 확인). 1단계의 실제 부팅 체인에서 확인 |

## 6. 진행 규칙

- 단계마다 동작하는 상태에서 commit. push는 요청이 있을 때만.
- 설계가 갈리는 지점은 사용자에게 묻고, 나머지는 2600과 표준을 따른다.
- 구현이 계획과 달라지면 이 문서를 고친다.

## 7. 진행

| 단계 | 상태 |
|---|---|
| 계획, Astra 검토 | 완료. 지적 20건을 확인해 위에 반영 |
| 1단계 | 완료. HS-G5 2 lane, 1 MiB 읽기와 쓰기 약 550 MB/s, 시험 전부 통과 |
| 2a, 2b | 완료. 두 storage의 tamper 시험, VM 구성의 `regress.sh sanity` 통과 |
| 3단계 | 완료. RPMB 시험(`scripts/ufs_test.sh rpmb`)과 재시작 뒤 유지, Trusty 시험 통과 |
| 4단계 | 완료. `/data`가 FMP의 key slot으로 암호화되고 Home까지 뜬다. 두 구성의 sanity, 재부팅 뒤 PIN 유지, virtio 구성 확인. 값은 `plan.md` 4절 2026-12-22 |
| HW-wrapped key | 2026-12-23에 따로 완료(`reports/fmp_wrapped_key_plan.md`) |
| 6단계 | 2026-12-24에 완료. 기본값은 UFS. virtio 구성(TEE)은 QEMU patch `0019`까지 넣은 빌드에서 `regress.sh sanity`와 재부팅 3회 통과. launcher까지 virtio 186 / 188 / 192초, UFS 187 / 190 / 192초(최소 / 중앙값 / 최대), zygote까지 35.2 ~ 37.4초와 36.6 ~ 36.9초로 차이를 말할 수 없는 범위다. 같은 날 오전에 UFS, 오후에 virtio를 쟀고(번갈아 재지는 않음) host 속도는 같았다 |
| 5단계 | 하지 않음(선택 항목) |
