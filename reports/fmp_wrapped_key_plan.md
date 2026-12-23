# FMP의 HW-wrapped key: Trusty FMP TA와 AOSP `wrappedkey`

2026-12-23. `reports/ufs_plan.md` 4단계(raw key)를 HW-wrapped key로 바꾸는 계획. Astra 6.3과 Fable 5.2가 따로 검토했고, 지적을 소스에서 확인해 반영했다(8절).

## 1. 목표와 범위

- **목표**: `/data`의 평문 key가 normal world에 나타나지 않는 상태로 Android Home까지 부팅. TEE 구성과 VM 구성 둘 다.
- **wrapping key**: 생성, 보관, FMP에 설정하는 일을 Trusty의 새 FMP TA가 맡음. 나중에 RoT sub-system으로 옮김.
- **동작**: Android 17의 표준인 `wrappedkey`를 따름.
- **그대로 두는 것**: 다른 root of trust(hwkey의 device key, EL3의 난수, RPMB key, KeyMint). KeyMint의 `TAG_STORAGE_KEY`와 `hwwsk` sample도 손대지 않음. hwkey service는 허용 목록에 FMP TA의 UUID를 넣는 것만 바꿈.
- **넣지 않는 것**: RoT sub-system, 전원 차단 뒤의 key 복구, 파일마다 다른 key를 HW가 유도하는 기능.

## 2. 확인한 사실

| 사실 | 근거 |
|---|---|
| Android 17의 새 방식은 `wrappedkey`. key 생성과 준비를 block device ioctl로 kernel에 요청하며 KeyMint를 쓰지 않음. `wrappedkey_v0`(KeyMint 경유)는 이전 방식이고, 17로 출시하는 기기에는 `wrappedkey`를 권함 | source.android.com의 hw-wrapped-keys 문서, vold `android17-release` |
| 이 기기의 vold가 지원 | `/system/bin/vold`에 `+wrappedkey`, `BLKCRYPTOGENERATEKEY`, `BLKCRYPTOPREPAREKEY` |
| SELinux도 허용되어 있음 | `allowx vold userdata_block_device (0x128a, 0x128b)`: 바로 그 두 ioctl |
| GKI 6.18에 필요한 경로가 있음 | `blk-crypto.c`의 ioctl 세 개, `dm-table.c`의 전달, `dm-default-key`의 `wrappedkey_v0` option(vold는 두 방식 모두 이 option을 씀), fscrypt의 `FSCRYPT_ADD_KEY_FLAG_HW_WRAPPED` |
| driver가 구현할 것 | `keyslot_program`, `keyslot_evict`, `derive_sw_secret`, `import_key`, `generate_key`, `prepare_key` |
| vendor driver에 있는 것 | 앞의 세 개. 나머지 셋은 없음(Android 16 기준 source) |
| kernel이 받는 wrapped key의 최대 크기 | 128 byte (`BLK_CRYPTO_MAX_HW_WRAPPED_KEY_SIZE`) |
| vendor driver가 정한 배치 | blob 128 byte = 암호화된 XTS key 64, tag 16, 암호화된 secret 32, tag 16. 앞의 80 byte를 FMP `0x8000 + slot * 0x80`에 쓰고(앞뒤 32 byte를 바꿔서) `0xA008`의 slot bit로 unwrap 시작, `0xA00C`로 확인, 실패는 `0xA010`(slot별 tag), `0xA014`(wrapping key) |
| source에 없는 것 | wrapping key와 IV의 register, 알고리즘의 세부, secret 유도 방식 |
| 표준 key 유도식 | VTS의 기본값 `kdf1`: SP 800-108 counter mode, AES-256-CMAC. Python으로 계산해 VTS의 시험 값과 일치함을 확인 |
| Trusty의 난수 | EL3의 TRNG SMC(RNDR). 부팅마다 다름 |

## 3. 구조

```
vold ── BLKCRYPTOGENERATEKEY, BLKCRYPTOPREPAREKEY (/dev/block/by-name/userdata)
  │
kernel blk-crypto
  │                                   ┌─ generate, import, prepare, derive secret
UFS driver (ufs-exynos-fmp.c) ────────┤        fmp_kw.ko ── TIPC ── FMP TA (Trusty)
  │                                   │                               │ secure MMIO
  │ key slot: wrapped key와 tag       │                               │ wrapping key, IV
  ▼                                   │                               ▼
FMP: SECUREKEY, TAG, KW_CONTROL ──────┴─ unwrap ◀────────── SYSREG_UFS secure page
```

### key와 blob

| 이름 | 크기 | 만드는 곳 | 보이는 곳 |
|---|---|---|---|
| class key | 32 | FMP TA의 난수 (시험용 import는 호출자가 줌) | TA 안 |
| inline key | 64 (AES-256-XTS) | TA가 class key에서 유도 (`kdf1`) | TA, FMP key slot |
| sw secret | 32 | TA가 class key에서 유도 (`kdf1`) | TA, kernel(파일 이름 key 유도용. 표준 동작) |
| 저장용 wrapping key | 32 | `hwkey_derive`(기존 device key, KDF version 1과 32 byte 고정 context, FMP TA의 UUID에 묶임). 처음 쓸 때 유도 | TA |
| 부팅용 wrapping key와 IV | 32 + 12 | TA가 부팅마다 난수로 만듦 | TA, FMP(쓰기 전용 register) |
| secret용 wrapping key | 32 | TA가 부팅마다 난수로 만듦 | TA |

- **저장용 blob** (vold가 `/metadata`에 보관, 64 byte): `version 4 | nonce 12 | 암호화된 class key 32 | tag 16`. AES-256-GCM, nonce는 난수, version은 AAD. vold가 여기에 KeyMint key로 한 번 더 암호화하는 것은 지금과 같음.
- **부팅용 blob** (kernel이 가짐, 128 byte): `[암호화된 inline key 64 | tag 16] [암호화된 sw secret 32 | tag 16]`. vendor driver의 배치 그대로.
  - 앞부분은 부팅용 wrapping key로, 뒷부분은 secret용 wrapping key로 암호화. FMP는 앞부분만 풀 수 있고 뒷부분은 TA만 풀 수 있음.
  - nonce는 두 부분 모두 부팅용 IV. 뒷부분의 AAD는 앞부분 80 byte라 서로 다른 key의 앞뒤를 섞은 blob은 TA가 거부.
  - FMP는 앞부분만 보고, dm-default-key는 뒷부분을 쓰지 않음. 그래서 거부되는 곳이 경로마다 다름.

| 바뀐 것 | FMP에 넣을 때 | TA의 secret 유도 (fscrypt만) |
|---|---|---|
| 앞부분의 key 또는 tag | 거부 | 거부 |
| 뒷부분의 secret 또는 tag, 섞은 blob | 통과 | 거부 |
| 다른 부팅의 blob | 거부 | 거부 |

- **알고리즘은 AES-256-GCM-SIV** (RFC 8452). driver의 배치에는 nonce 자리가 없고 HW가 가진 값은 부팅마다 하나인 IV뿐이다. 같은 key와 IV로 GCM을 여러 번 쓰면 암호문끼리의 XOR로 key가 드러나므로 쓸 수 없다. GCM-SIV는 IV가 같을 때 같은 평문인지만 드러나고, 그 이상의 여유는 같은 IV로 암호화한 횟수의 제곱에 따라 줄어든다. 한 부팅의 `PREPARE`는 많아야 수백 번이고, TA가 2^20번에서 거절하도록 상한을 둔다(이때 충돌 확률은 약 2^-80). key 32, IV 12, tag 16이라 register 구성에 그대로 맞고 BoringSSL에 구현이 있음.

### 역할

- **FMP TA** (`trusty/app/fmp`, C, port `com.android.trusty.fmp`)
  - 시작할 때 부팅용 key들을 만들고 wrapping key와 IV를 FMP에 쓴 뒤 VALID를 켬. 읽어서 켜졌는지 확인. hwkey가 늦거나 실패해도 여기까지는 진행.
  - 시작할 때 VALID가 이미 켜져 있으면(같은 부팅에서 다시 시작) key를 바꾸지 않고 모든 요청을 거절. 새 key를 쓰면 kernel이 가진 blob이 전부 무효가 되어 `/data`가 I/O error를 냄.
  - manifest는 기본값(critical app). 비정상 종료는 다른 TA와 같이 Trusty의 panic.
  - 요청 네 가지: `GENERATE`, `IMPORT`, `PREPARE`, `DERIVE_SW_SECRET`. 고정 크기 message(version, 번호, 요청, 상태, 길이, data) 하나와 응답 하나. 거절은 channel을 끊지 않고 응답의 상태로 알림. secure storage나 normal world의 I/O에 의존하지 않음.
  - 쓴 key와 BoringSSL context는 모든 경로에서 지움. log에 값을 남기지 않음.
- **kernel `fmp_kw.ko`** (`modules/fmp_kw`): 위 message를 TIPC로 보내는 client. UFS driver에 함수 네 개를 등록. UFS driver는 Trusty를 모름. module init은 등록만 하고 연결은 첫 요청 때 함(init이 실패하면 first-stage init이 멈춤).
- **UFS driver**: vendor의 `CONFIG_HW_KEYS_IN_CUSTOM_KEYSLOT` 경로를 6.18에 맞춤. `import_key`, `generate_key`, `prepare_key`를 추가하고, `derive_sw_secret`은 `SMC_CMD_FMP_SECRET` 대신 등록된 함수를 부름.
  - slot마다 마지막으로 성공한 blob을 보관. 새 blob의 unwrap이 실패하면 이전 것을 되돌림. blk-crypto는 실패했을 때 그 slot에 이전 key가 남아 있다고 봄.
  - slot 쓰기를 `ufshcd_hold()`로 clock gating에서 보호(표준 driver와 같게).
- **EL3_Monitor**: `SMC_CMD_FMP`에서 mode 0(HW-wrapped)과 1(raw)을 받고 고른 mode를 기억해 `SMC_CMD_FMP_RESUME`에서 되돌림. `SMC_CMD_FMP_KW_SYSREG`(`0x820018B0`)는 VALID가 켜져 있으면 0, 아직이면 `-EAGAIN`. wrapping key를 만지지 않음. `SMC_CMD_FMP_SECRET`(`0x820018C0`)은 지원하지 않음으로 답함.
- **FMP model**: 4절.

`derive_sw_secret`을 EL3가 하지 않는 이유는 wrapping key를 TA 한 곳에만 두기 위해서다. kernel이 RoT에 직접 요청하는 구성은 Pixel의 GSA와 같은 형태이고, RoT로 옮길 때 EL3를 다시 고치지 않아도 된다.

### kernel에 돌려주는 값

| 경우 | 값 |
|---|---|
| 성공 | `GENERATE`, `IMPORT` 64, `PREPARE` 128, `DERIVE_SW_SECRET` 0 |
| TA가 blob을 거부 | `-EBADMSG` |
| 32 byte가 아닌 key의 `IMPORT` | `-EINVAL` (이 경우만, driver에서) |
| 응답 없음 | `-ETIMEDOUT` |
| channel 없음, `fmp_kw` 미등록, TA의 다른 오류 | `-EIO` |

VTS는 `EINVAL`, `EOPNOTSUPP`, `ENOTTY`를 "지원하지 않는 기기"로 보고 시험을 건너뛰며 통과로 센다. 고장이 여기로 섞이지 않게 나눈다.

### RoT로 옮길 때 바뀌는 것

| 지금 | RoT 이후 |
|---|---|
| FMP TA의 처리 함수 (`fmp_kw.c`: 입력과 출력만 있는 함수, Trusty 호출은 `main.c`에만 둠) | RoT firmware |
| `fmp_kw.ko`의 전송(TIPC) | RoT mailbox. message 형식은 그대로 |
| secure page에 쓰는 wrapping key | RoT만 쓸 수 있는 경로 (RoT용 security bit) |
| `hwkey_derive` | RoT 안의 key. 저장용 blob을 풀 수 없게 되므로 `/data`를 새로 만듦 |

UFS driver, vold, fstab, 부팅용 blob 형식은 바뀌지 않는다.

## 4. HW model

**wrapping key page** `0x38021000` (SYSREG_UFS 다음 page, 4 KiB. device tree의 sysreg 영역 밖이라 kernel은 mapping하지 않음). SMC 이름이 `FMP_KW_SYSREG`라 SYSREG에 둔다. 주소와 배치는 모델에서 정한 값.

| offset | 이름 | 동작 |
|---|---|---|
| `0x00` ~ `0x1C` | `KW_PBK0` ~ `7` | 쓰기 전용, secure만. 쓰면 VALID가 꺼짐 |
| `0x20` ~ `0x28` | `KW_IV0` ~ `2` | 위와 같음 |
| `0x30` | `KW_VALID` | bit 0. secure만 쓰고 읽음 |

- non-secure 접근은 읽으면 0, 쓰면 무시하고 log.
- 값은 controller reset(`HCE`, `HCI_SW_RST`)에 남고 system reset에 지워짐.
- `ufs=off`인 머신에는 0으로 읽히고 쓰기를 무시하는 영역을 둠(지금의 미구현 장치 영역은 쓴 값을 log에 남김). TA는 VALID가 켜지지 않으면 FMP가 없다고 보고 요청에 오류로 답함.

**FMP의 key 영역** (`0x381B8000`, slot마다 `0x80`)

- `SECUREKEY` 64 byte, `TAG` 16 byte: 쓰기 전용. 쓰면 그 slot의 key가 무효가 됨.
- `KW_CONTROL` `0xA008`: 1을 쓴 slot을 unwrap. 성공하면 key slot에 넣고 `KEYVALID`의 bit를 켬. VALID가 꺼져 있으면 `PBKABORT`, tag가 틀리면 `TAGABORT`의 slot bit. 둘 다 1을 써서 지움.
- driver가 앞뒤 32 byte를 바꿔 쓰므로 모델이 blob 순서로 되돌린 뒤 unwrap.
- "key가 인증됨"(`KEYVALID`)과 "slot이 켜짐"(`CFGE`)은 별개의 상태. 요청은 둘 다 필요함. driver는 `CFGE`를 끄고, key를 쓰고, unwrap하고, `KEYVALID`를 본 뒤 `CFGE`를 켬.
- mode 0에서는 configuration(`x-CRYPTOCFG`)의 key 부분 쓰기를 무시하고 dword 16만 받음. mode 1(raw)은 지금과 같음. mode를 바꾸면 slot을 비움.
- vendor driver는 wrapped key에 capability 1을 씀. capability를 두 개(둘 다 AES-256-XTS, 4096) 알리고, 0은 raw, 1은 wrapped에 씀.
- controller reset 때 slot, `SECUREKEY`, `TAG`, `KEYVALID`를 비움. kernel이 `blk_crypto_reprogram_all_keys()`로 다시 넣음. `HCE`를 켜기 전에 넣으므로 unwrap은 `HCE`와 무관하게 동작.
- device tree의 FMP 영역을 `0xA018`까지로 넓힘(`PBKABORT`가 지금 영역의 바로 밖).

**파일**: 표준 부분은 patch `0018`(slot에 key를 넣는 함수, 두 상태의 분리, capability 수), Exynos 부분은 `msoc_ufs.c`, GCM-SIV는 `machine/hw/arm/msoc_fmp_siv.c`(AES는 QEMU의 함수, POLYVAL은 직접 구현).

## 5. 단계

기기가 읽는 파일은 덮어쓰지 않고 옆 디렉터리에 빌드한 뒤, 기기를 내리고 바꾼다.

### H1. FMP model

- 4절의 구현. `secure=off` 시험 머신에서는 secure 전용 register도 non-secure가 쓸 수 있음.
- UFS driver의 wrapped 경로를 이 단계에서 먼저 6.18에 맞춤. `secure=off`에서는 시험용 module이 UFS driver보다 먼저 load되어 mode 0과 wrapping key를 씀. SMC에 답하는 쪽이 없고(`SMC_UNK`) mode register가 driver의 mode와 같을 때만 SMC 없이 진행하므로 EL3_Monitor가 있는 머신은 이 경로로 가지 않음.
- raw와 wrapped는 driver를 빌드할 때 정해짐. 기본은 wrapped, `MSOC_FMP_KEYS=raw`는 비교용.
- **검증**
  - `tests/fmp/fmp_regs_test.py`: guest 없이 register 순서와 중간 상태.
- **검증** (`scripts/ufs_test.sh`, Android 없이)
  - 시험용 module이 정해진 wrapping key를 page에 쓰고, 시험 프로그램이 host에서 만든 blob으로 `dm-default-key wrappedkey_v0`을 엶. host의 Python이 GCM-SIV(RFC 8452의 시험 값으로 먼저 확인)와 `kdf1`로 계산한 key로 disk 이미지를 풀어 비교.
  - 앞부분의 1 bit를 바꾼 blob은 I/O error와 `TAGABORT`. VALID가 꺼진 상태는 `PBKABORT`. controller reset 뒤 계속 동작. 32개보다 많은 key를 번갈아 사용.
  - slot 32개가 모두 찬 상태에서 33번째로 틀린 blob을 쓴 뒤, 원래의 key 32개로 모두 읽힘.
  - raw key로 빌드한 driver도 한 번 돌려 기존 시험 통과 확인.

### H2. FMP TA와 EL3_Monitor

- TA, hwkey의 허용 목록(patch), `trusty.dts`의 device region, `tos_fw_config.dts`의 device memory, project 파일에 추가. secure OS slot의 여유는 519,008 byte. 바로 뒤가 Hafnium의 slot이라 넘치면 이 slot만 늘릴 수 없음.
- 이 TA가 있는 firmware는 `machine.conf`에 `MSOC_FMP_TA=1`. `fmp_kw`의 `AUTOLOAD_NEEDS`가 이 값을 요구.
- **검증**: 부팅 log에서 TA가 VALID를 켬. non-secure에서 page를 읽으면 0. slot 크기 안에 들어감. 기존 tamper 시험.

### H3. kernel

- `fmp_kw.ko`와 UFS driver. boot list에 추가(`trusty`, `ufs_exynos` 뒤).
- 요청하는 동안 blk-crypto profile의 lock을 잡고 있으므로 암호화된 I/O가 기다림. 그래서
  - TA는 저장 장치를 쓰지 않고,
  - client의 memory 할당은 `memalloc_noio_save()` 안에서 하고,
  - 연결, 송신 buffer, 응답을 합쳐 10초를 한 요청의 한도로 하고, 연결은 유지해 다시 씀. 끊는 일은 lock 밖의 work에서.
  - 남는 위험: 다른 TIPC 사용자가 driver의 lock을 잡은 채 memory 회수를 기다리는 경우는 이 한도에 들지 않음.
- probe에서 `SMC_CMD_FMP_KW_SYSREG`가 `-EAGAIN`이면 정해진 시간 동안 다시 물음.
- secret이 담긴 응답 buffer는 돌려주기 전에 지움. 보낸 buffer는 TIPC driver의 공용 목록으로 돌아가 지울 수 없지만, 비밀이 담기는 것은 시험용 `IMPORT`뿐.
- **검증** (기기에서 root로, `tests/fmp/fmp_kw_test.c`)
  - import → prepare → `dm-default-key` 쓰기. 알려진 class key로 host에서 이미지를 풀어 비교.
  - F2FS에 `FS_IOC_ADD_ENCRYPTION_KEY`(`FSCRYPT_ADD_KEY_FLAG_HW_WRAPPED`)로 key를 더하고, 돌아온 identifier를 host가 `kdf1`과 HKDF로 계산한 값과 비교. secret 유도가 틀려도 Home까지는 부팅되므로 이 시험을 꼭 함.
  - 3절의 표에 있는 거부를 경로마다 확인. 바꾼 저장용 blob, 다른 부팅의 blob 포함.

### H4. Android

- fstab: `metadata_encryption=aes-256-xts:wrappedkey`, `fileencryption=aes-256-xts:aes-256-hctr2:inlinecrypt_optimized+wrappedkey`.
- virtio 구성은 HW-wrapped key를 쓸 수 없으므로 fstab을 나눔. 새 이름 `fstab.msoc.ufs`를 vendor ramdisk 조각과 두 구성의 odm에 넣음. 기본 파일에서 script 하나로 만들고, `/data`는 F2FS 줄만 둠(ext4 줄에는 `inlinecrypt`가 없어 wrapped key를 못 씀).
- `scripts/s1_launch.sh`가 `STORAGE_SELECT=ufs`, wrapped로 빌드한 driver(`autoload.conf`에 기록), `crypto-slots=0`이 아님을 모두 확인한 때만 `androidboot.fstab_suffix:=msoc.ufs`를 줌. VM 구성의 다른 bootconfig 값과 한 인자로 합침.
- 새 기기로 부팅(`/data`를 새로 만듦). TEE 구성에서 Home을 확인한 뒤 VM 구성.
- **검증**
  - 두 구성 모두 Home, `regress.sh sanity`, 재부팅 3회, 재부팅 뒤 PIN 유지.
  - `/sys/block/sda/queue/crypto/hw_wrapped_keys`, dm table의 `wrappedkey_v0`, FMP slot에 key가 들어간 기록.
  - 평문 key가 normal world memory에 없음: 두 구성에서 평소 사용 중에 FMP의 slot에 든 key를 host 쪽 debug 기능으로 얻어 guest의 normal world RAM 전체에서 찾음. 같은 검색이 raw mode에서는 찾아내는지로 검색 자체를 확인.
  - metadata와 파일 key가 모두 wrapped: vold의 log와 unlock 뒤의 slot 수.
  - TA가 없는 firmware로 부팅하면 멈추지 않고 이유를 log에 남기며 실패.
  - vold의 두 ioctl에 SELinux 거부가 없음.
  - VTS `vts_kernel_encryption_test`의 `DmDefaultKeyTest.TestHwWrappedKey`와 `FBEPolicyTest`의 wrapped key 시험. 건너뛴 것이 아니라 실행됐는지 log로 확인. 이 기기용 VTS 묶음이 없어 source에서 빌드하며, 빌드가 막히면 H3의 자체 시험으로 대신하고 그렇게 기록.
  - 부팅 시간을 raw key와 비교. `/data` 형식이 달라 한 기기에서 번갈아 잴 수 없으므로, 새로 만든 뒤 두 번째 부팅부터 재고 host 속도의 차이를 감안.
  - `STORAGE_SELECT=virtio` 부팅.

### H5. 정리

- `architecture.md`, `plan.md`, `patches/README.md`, `ufs_plan.md`.
- `overview/keyflow`: FMP sequence를 HW-wrapped 기준으로 바꿈. RPMB의 "보통 공장 단계에서 기록" 문구를 Exynos LK의 동작에 맞게 고침.

## 6. 위험과 대응

| 위험 | 대응 |
|---|---|
| Hafnium 아래 TA의 device mapping은 이 프로젝트에서 처음 | H2에서 먼저 page 읽기와 쓰기만 확인 |
| TA가 시작되기 전에 UFS driver가 mode를 요청 | LK가 이미 Trusty와 통신하므로 보통은 먼저 끝남. 그래도 driver가 다시 물음 |
| TA가 죽음 | 비정상 종료는 Trusty의 panic(다른 TA와 같음). wrapping key는 FMP에 남으므로 이미 쓰던 key는 reset 뒤에도 다시 넣을 수 있고, 새 key 준비만 재부팅까지 안 됨 |
| profile lock을 잡은 채 Trusty를 기다리다 멈춤 | H3의 세 가지 규칙과 timeout |
| wrapped key만 지원하면 raw key를 쓰는 곳이 HW를 못 씀 | kernel의 software fallback이 처리. 이 기기에서 raw key를 쓰는 disk는 없음 |
| secure OS slot 초과 | 빌드가 크기를 검사. 비슷한 C TA는 86 ~ 176 KB라 들어갈 것으로 봄. 넘으면 이미지를 줄이거나 뒤 slot까지 다시 배치 |
| 기존 `/data`를 읽지 못함 | 보존하지 않음. storage 종류나 key 방식을 바꾸면 기기를 새로 만들어야 함을 문서에 적음 |

## 7. 진행

| 단계 | 상태 |
|---|---|
| 계획 | 두 검토 반영 |
| H1 | 완료. register 시험, `ufs_test.sh`(wrapped와 raw) 통과 |
| H2 | 완료. TA는 114 KB. 부팅 log에 `FMP has the wrapping key of this boot`. 변조 시험 32건 통과 |
| H3 | 완료. `fmp_kw_device_test.py`가 import부터 disk 이미지 비교, 거부 경로, 다른 부팅의 blob까지 통과 |
| H4 | 완료. 두 구성 모두 Home. 값은 `plan.md` 4절 2026-12-23 |
| H5 | 완료 |

계획과 다르게 된 것:

- FMP가 거부한 key의 I/O는 `EIO`가 아니라 `EINVAL`로 끝난다. vendor driver가 돌려주는 값이고 그대로 두었다.
- UFS driver가 없는 vendor_boot으로 UFS 기기를 띄우려 하면 `s1_launch.sh`가 거절한다(TA 없는 firmware가 여기에 걸린다).

## 8. 검토에서 바뀐 것

| 지적 | 낸 쪽 | 바뀐 곳 |
|---|---|---|
| unwrap 실패가 slot의 이전 key를 없앰 | Astra | driver의 되돌리기, 33번째 key 시험 |
| `KEYVALID`와 `CFGE`가 한 상태로 되어 있음 | Astra | 모델 |
| hwkey의 허용 목록 | 둘 다 | H2 |
| H1을 `secure=off`에서 돌릴 방법이 없음 | 둘 다 | H1 |
| TA가 다시 시작할 때 새 key를 쓰면 `/data`가 죽음 | 둘 다 | TA의 규칙 |
| 오류 값이 정해지지 않음, VTS가 고장을 건너뜀 | 둘 다 | 3절의 표 |
| 섞은 blob과 secret 값이 시험되지 않음 | 둘 다 | H3의 fscrypt 시험 |
| 기다리는 시간의 한도, buffer 지우기 | 둘 다 | H3 |
| raw와 wrapped의 빌드, fstab 선택, bootconfig 인자 | 둘 다 | H1, H4 |
| ext4 `/data` 줄 | Astra | H4 |
| 같은 IV를 쓰는 근거가 단정적임 | Astra | 3절. 방식은 유지하고 상한을 둠. Fable은 문제없다고 봄 |
| 미구현 장치 영역이 key 값을 log에 남김 | Astra | 4절 |
| 평소 사용 중의 memory 검색 | Fable | H4 |
