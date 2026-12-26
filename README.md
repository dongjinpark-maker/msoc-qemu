# MSOC — Android를 올리는 자체 QEMU mobile SoC 환경

QEMU에 자체 SoC인 MSOC(머신 타입 `msoc`)를 만들고, 그 boot chain으로 Android 17(사전 빌드 Cuttlefish 이미지, GKI 6.18)을 부팅하는 환경이다. x86_64 host에서 arm64 guest를 TCG로 돌린다.

```
iROM → BL1 → EPBL → BL2 → EL3_Monitor → Hafnium (S-EL2) → Trusty (S-EL1)
                                      → LK → Linux kernel (EL2, pKVM) → Android
```

지금 동작하는 것:

- 단계 사이의 서명 검증(ECDSA P-384)과 고정 slot의 boot storage(UFS의 boot unit)
- 저장 장치는 MSOC의 UFS controller 모델 하나다. iROM이 읽는 첫 이미지부터 Android의 disk, Trusty의 RPMB까지 여기를 지난다. `/data`는 UFS 안의 FMP가 HW-wrapped key로 암호화한다
- always-on sub-system 둘(APM0, ASM. Cortex-M55)의 firmware와 kernel의 ESCA driver 사이의 IPC
- secure world: Hafnium 아래의 Trusty. Android와는 FF-A, Trusty driver, TIPC로 통신
- Android의 KeyMint, Gatekeeper, secure storage가 Trusty에서 동작 (RPMB는 UFS 장치 모델의 RPMB unit)
- Trusty tree와 Android 쪽 HAL 셋(KeyMint V5, Gatekeeper, `storageproxyd`)은 Android 17 release. HAL은 AOSP 빌드 없이 소스에서 빌드. CTS Keystore module은 TEE 구성에서 통과 1,362, 실패 3(locked 기기 조건 2, 잠금 해제 시험 1), VM 구성에서 통과 1,359, 실패 6(같은 3건과 시간 제한 3건)이다(2026-12-24)
- KeyMint와 Gatekeeper를 pKVM의 protected VM(security VM)으로 옮긴 구성도 있다(VM 구성). 이미지 셋을 바꿔 고른다
- vCPU 8개. reboot부터 `sys.boot_completed`까지 TEE 구성 114~126초, VM 구성 136~147초, launcher 화면까지 187~192초, 203~213초(2026-12-24, 각 3회)

## 문서

| 파일 | 내용 |
|---|---|
| `README.md` | 이 파일. 처음 받아서 부팅까지 가는 순서 |
| `plan.md` | 목표와 제약(1~3절), 단계별 진행 기록(4절), 현재 상태와 다음 할 일(5절), script 설명과 작업 규칙(6절) |
| `architecture.md` | 층 구조, 단계별 구성, 머신과 firmware의 구조, 동작 시간 |
| `patches/README.md` | 받아 온 소스(QEMU, LK, TF-A, Trusty 등)에 얹는 patch의 목록과 upstream 상태 |
| `HISTORY.md` | 날짜별 변경 요약. 2026-12-13에 history를 하나로 합치기 전의 것도 있다 |
| `overview/index.html` | 아래 네 페이지의 목록과 읽는 순서. `python3 -m http.server -d overview 8000`으로 열면 모두 동작 |
| `overview/roundtrip/index.html` | `createOperation` 한 번의 App → TEE 호출 경로: EL 전환, 실행 함수, 메시지 크기 (같은 폴더의 `path.json`을 읽으므로 web server로 연다) |
| `overview/authmgr/index.html` | AuthMgr가 VM을 인증하고(1단계) TA의 Trusted HAL 연결을 승인하는(2단계) 과정: 메시지의 보낸 쪽·받는 쪽, 크기, 시각, DICE 값의 이동 (같은 폴더의 `flow.json`을 읽으므로 web server로 연다) |
| `overview/keyflow/index.html` | FMP의 HW-wrapped key와 RPMB key가 만들어지고 이동하고 쓰이는 과정을 단계별로 재생: 평문 key의 위치, register, RPMB frame의 값 (browser에서 직접 연다) |
| `overview/brief/index.html` | 한 장 요약: 구성, 주요 성과, 해결한 이슈, 현재 한계, 다음 단계 (browser에서 직접 연다) |

이어서 작업할 때는 `plan.md` 5절과 6절의 "작업 규칙"을 먼저 읽는다.

## 필요한 것

- **host**: Ubuntu 24.04 on WSL2, x86_64에서 확인했다. KVM은 쓰지 않는다(TCG). `sudo`로 패키지를 설치할 수 있어야 한다.
- **WSL 설정**: `/etc/wsl.conf`에 `[boot]` `systemd=true`. Cuttlefish의 host service 둘(`cuttlefish-host-resources`, `cuttlefish-operator`)이 systemd로 뜬다.
- **RAM**: 16 GB에서 확인했다. 기기 하나가 4 GB를 쓴다. 기기는 한 번에 하나만 띄운다.
- **disk**: 70 GB 이상의 여유. 받는 것 약 37 GB(`cf/` 3 GB, `src/trusty` 26 GB, `src/kernel` 6.3 GB, 나머지 1.4 GB), 빌드 산출물 약 8 GB, 기기 17 GB(`/var/tmp/cvd` 아래).
- **network**: `android.googlesource.com`, `ci.android.com`, GitHub, GitLab, `git.trustedfirmware.org`, Ubuntu의 패키지 저장소(`sudo` 없이 library 몇 개를 풀어 쓴다).
- **경로**: 공백이 없는 경로면 어디에 받아도 된다. script는 자기 위치에서 저장소를 찾는다. 아래 명령은 저장소의 맨 위 디렉터리에서 친다.

WSL에서는 지운 자리가 Windows 쪽 disk file(`ext4.vhdx`)에서 저절로 줄지 않는다. 큰 tree를 받았다 지우기를 되풀이하면 file이 그만큼 커진다.

## 처음 받아서 부팅까지

지금 구성(Hafnium + Trusty, KeyMint·Gatekeeper는 Trusty, CPU 8개)까지 가는 순서다. 2026-12-13에 다른 경로의 새 clone에서 같은 명령으로 부팅과 시험까지 돌렸다(`logs/330_repro_from_clone.log`. 받는 순서만 달랐고, kernel source와 clang은 받지 않고 기존 것을 썼다). 시간은 그때 값이다.

### 0. host 패키지 (한 번, `sudo`)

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

- 확인한 Cuttlefish 버전은 `1.57.15`다(`cvd version`). 2026-12-14에도 패키지 저장소가 주는 버전이 이것이었다. 더 새 버전에서는 돌려 보지 않았다.
- 나머지 host 명령(`git`, `curl`, `python3`, `openssl`, `bc`, `debugfs`, `modinfo`, `dpkg`)은 Ubuntu에 처음부터 있던 것을 썼다. 최소 설치라 `bc`가 없으면 `sudo apt install bc`. Python은 표준 library만 쓴다(firmware 암호 code의 host 시험인 `scripts/fw_crypto_test.py`만 `python3-cryptography`를 쓴다. 아래 순서에는 없다).
- group은 새로 login한 shell부터 보인다. `scripts/s1_launch.sh`는 `sg`로 group을 얻으므로 그대로 돌려도 된다. `cvd stop` 같은 명령을 직접 칠 때는 새 shell에서 한다.

### 1. 받기

```bash
scripts/s0_fetch.sh        # Android 이미지와 host 도구 -> cf/            3 GB
scripts/src_fetch.sh       # QEMU, LK 둘, TF-A, Mbed TLS, libavb + patches/ 1.2 GB, 1분 30초
scripts/trusty_fetch.sh    # Trusty tree, Hafnium (Android 17 release)     26 GB
scripts/kernel_fetch.sh    # kernel source, clang, Trusty driver           6.3 GB
scripts/keymint_hal_fetch.sh  # HAL 셋을 빌드할 Android 17 소스, NDK 일부     0.2 GB
```

- 받는 revision은 고정되어 있다: Android build `17174557`(`aosp_cf_arm64_only_phone-userdebug`), `scripts/src_fetch.sh`, `scripts/trusty.lock`(Android 17 release, tag `android-17.0.0_r2`), `scripts/kernel_fetch.sh`, `scripts/keymint_hal_fetch.sh`(같은 tag).
- `s0_fetch.sh`는 `cvd fetch`를 쓰므로 0번 뒤에 돌린다.
- `src/trusty`는 Trusty와 HAL을 다시 빌드할 때 쓴다(컴파일러, 소스). 기기를 띄우는 데는 필요 없다.
- `src_fetch.sh`가 마지막에 받는 Wycheproof 시험 vector(`fw_crypto_test.py`용)만 branch에서 받고 SHA-256으로 확인한다. 여기서 실패해도 아래 순서에는 영향이 없다.
- Android CI의 build 산출물은 오래되면 내려갈 수 있다. 한 번 받은 `cf/`는 따로 복사해 두는 편이 안전하다. 서버에서 이 build를 다시 받는 것은 2026-12-13 이후로 확인하지 못했다(그때는 cvd의 cache에서 나왔다).

### 2. 빌드

```bash
scripts/aidl_build.sh                                                              # aidl 컴파일러 (Android 17 소스) 1분
TRUSTY_OUT=$PWD/build/trusty-hafnium scripts/trusty_build.sh msoc-trusty-hafnium   # Hafnium, Trusty   5분
MSOC_SECURE_OS=hafnium MSOC_SP=trusty scripts/tfa_build.sh msoc                    # firmware, LK, ESCA firmware  수 초 ~ 1분
scripts/qemu_build.sh                                                              # QEMU + msoc 머신  3분
scripts/msoc_tamper_test.sh                                                        # 서명 검증 시험: RESULT PASS (UFS 32건. BOOT_STORAGE=flash면 26건)
scripts/serror_test.sh                                                             # bus error의 SError 시험, 빈 SFR 주소 포함: RESULT PASS 셋과 Linux 4경우 (기기 없이, 1 ~ 2분)
scripts/subsys_test.sh                                                             # sub-system 모델(APM0, ASM) 시험: 47항목
scripts/subsys_test.sh esca                                                        # ESCA firmware 시험(kernel driver와 같은 순서의 요청, core의 속도 단계): 53항목
scripts/ko_build.sh                                                                # kernel module 16개 (Trusty, ESCA, UFS, FMP key driver와 시험용)
scripts/app_build.sh                                                               # test program
scripts/vendor_boot_build.sh                                                       # module을 부팅 때 올리는 vendor_boot, vbmeta
scripts/keymint_hal_build.sh                                                       # KeyMint HAL (V5, AOSP 빌드 없이) 2분
scripts/gatekeeper_storage_build.sh                                                # Gatekeeper HAL, storageproxyd (같은 방식) 5초
scripts/trusty_vm_build.sh test                                                    # Trusty test VM (pVM payload, 서명, ELF) 5분
scripts/trusty_hals_build.sh                                                       # KeyMint, Gatekeeper를 Trusty로: odm, super, vbmeta
scripts/trusty_vm_build.sh security                                                # security VM payload (KeyMint, Gatekeeper를 pVM으로) 5분
scripts/security_vm_android_build.sh                                               # launcher, system_ext KeyMint HAL (Rust)
scripts/hwcrypto_hal_build.sh                                                      # TEE hwcrypto HAL (C++)
scripts/secilc_build.sh                                                            # SELinux 정책 compiler (host) 수 초
MSOC_TRUSTY_HALS_OUT=$PWD/build/android-secvm scripts/trusty_hals_build.sh vm      # security VM 구성: odm, system_ext, super, vbmeta
scripts/attestation_tools_build.sh                                                 # attestation ID·key를 넣는 도구 (TEE 구성) 수 초
```

- 순서가 있다. `tfa_build.sh`는 Trusty 빌드의 결과를, 변조 시험은 firmware와 빌드한 QEMU를(QEMU가 없으면 이유 없이 전부 FAIL이다), `vendor_boot_build.sh`는 module과 `cf/`를, `trusty_hals_build.sh`는 `vendor_boot_build.sh`의 결과(`build/android`)와 `cf/`, `src/trusty`의 prebuilt zip을 쓴다.
- `TRUSTY_OUT`은 절대 경로로 준다. `trusty_build.sh`가 `src/trusty`로 옮겨 가서 빌드한다.
- 서명 key는 `tfa_build.sh`가 처음 돌 때 `build/msoc/keys/`에 만든다(개발용. git에 없다).
- 뒤의 둘은 입력이 바뀌면 다시 돌린다. 낡은 결과는 launch가 거부하고 무엇을 다시 돌릴지 알려 준다.

### 3. 부팅과 확인

```bash
scripts/s1_launch.sh                    # 기기 생성 + 부팅. 4~6분, 끝나면 돌아온다
scripts/s1_adb_connect.sh               # adb를 127.0.0.1:6620에 연결
scripts/attestation_provision.sh        # 새 기기마다 한 번: attestation ID와 시험용 key. 끝나면 adb reboot
scripts/regress.sh sanity               # 변경 뒤 빠른 확인 (2분, 재부팅 없음): console log, KeyMint 호출 시간, HAL 시험, launcher
scripts/regress.sh full                 # 전체 회귀 (VM 구성 35분, TEE 구성 20분): 아래 시험과 VTS를 한 번에. --launch vm|tee로 구성을 바꿔 실행 (--launch와 --boots 3을 같이 주면 58분, 36분)
scripts/regress.sh boots 5              # 재부팅 5회: 시간, 완료 여부, 멈춘 부팅의 log 보관
scripts/trusty_hals_test.sh --reboot    # KeyMint, Gatekeeper, PIN, 재부팅 뒤 PIN으로 열기: RESULT PASS (TEE 구성 20, VM 구성 22항목)
scripts/cts_fetch.sh && scripts/cts_run.sh  # 선택: CTS의 Keystore module (약 250 MiB. TEE 구성 1시간, VM 구성 3시간 12분. 결과는 plan.md 4절)
scripts/vts_build.sh && scripts/vts_run.sh  # 선택: KeyMint, RKP, SharedSecret, SecureClock, Gatekeeper의 VTS (소스에서 빌드)
scripts/security_vm_perf.sh calls       # 선택: KeyMint 호출 시간 (createOperation 중앙값. VM 구성 약 120 ms, TEE 구성 약 12 ms)
scripts/s1_smoke.sh                     # adb, launcher, fastboot, 재부팅: RESULT PASS (3분)
scripts/ko_test.sh trusty               # Trusty driver와 TIPC: RESULT PASS
scripts/ko_test.sh msoc_esca_test       # ESCA driver로 always-on sub-system의 firmware와 IPC: RESULT PASS (sanity에 포함)
scripts/trusty_vm_test.sh               # pVM의 Trusty에서 TEE까지 (FF-A, AuthMgr, storage, hwcrypto): RESULT PASS (7분)
scripts/ufs_test.sh                     # 기기 없이: UFS 읽기와 쓰기, RPMB, 암호화
scripts/mem_test.sh                     # 기기 없이: swap, mremap, 권한 변경 중에 page 내용이 유지되는지 (1분. 처음 한 번은 떠 있는 기기에서 zram.ko를 가져온다)
```

`s1_launch.sh`의 첫 줄들이 어떤 구성으로 띄우는지 알려 준다. 지금 구성이면 다음 두 줄이 나온다.

```
vendor_boot: .../build/android (loads at boot: ... trusty-ipc.ko ...)
KeyMint, Gatekeeper: in Trusty (.../build/android-trusty)
```

VM 구성은 `MSOC_TRUSTY_HALS_OUT=$PWD/build/android-secvm scripts/s1_launch.sh`로 띄운다.

## 자주 쓰는 명령

```bash
cvd fleet                                        # 기기 상태
cf/arm64/bin/adb -s 127.0.0.1:6620 shell         # shell
cf/arm64/bin/adb -s 127.0.0.1:6620 logcat        # Android log
scripts/screen_view.py                           # 화면: http://localhost:8600 (click = tap, drag = swipe)
scripts/boot_timeline.py --out logs/<이름>.log   # 재부팅하고 단계별 시간을 잰다 (기기를 재부팅한다)
scripts/s1_stop.sh                               # 기기 삭제 (disk와 log도 지운다)
```

- console과 kernel log: `/var/tmp/cvd/<uid>/<숫자>/home/cuttlefish/instances/cvd-1/logs/kernel.log`. firmware, LK, Trusty의 출력도 여기에 나온다. 같은 디렉터리에 `launcher.log`, `logcat`이 있다.
- QEMU wrapper의 기록: `logs/qemu_wrap.log`, `logs/qemu_cmdline.log`, `logs/rpmb_dev.log`(virtio 구성에서만).
- 재부팅 뒤에는 `scripts/s1_adb_connect.sh`를 다시 돌린다.
- 부트로더만 고쳐서 볼 때는 `BOOT_CHAIN=msoc scripts/lk_run_standalone.sh`가 빠르다(수 초). 기기를 한 번 만든 뒤 그 disk를 `build/dev/`에 복사해 둬야 한다(`plan.md` 6절 5번).

## 막히는 곳

| 증상 | 원인과 할 일 |
|---|---|
| `s1_launch.sh`가 "A Cuttlefish device already exists" | 기기가 이미 있다. `scripts/s1_stop.sh` 후 다시 |
| `s1_launch.sh`가 "out of date or incomplete" | image set이 입력보다 낡았다. 알려 주는 build script를 다시 돌린다 |
| `cvd start`가 1초 만에 실패 | `cvd start`는 만들 때의 flag를 기억하지 않는다. flag 없이 부르면 기본값으로 다시 조립하고 RPMB data를 지운다. 같은 flag를 준다(`plan.md` 4절 2026-12-14). 확실한 길은 `s1_stop.sh` 후 `s1_launch.sh` |
| QEMU가 뜨자마자 끝난다 | `logs/qemu_wrap.log`를 본다. `rpmb_dev did not start: ...`면 줄 끝에 이유가 있다. `libc++.so`를 찾지 못한 것이면 2번의 `trusty_build.sh` 줄을 다시 돌린다 |
| 첫 부팅이 `vdc cryptfs encryptFstab`에서 멈춘다 | `storageproxyd`가 뜨지 못했거나 RPMB가 없는 것이다. KeyMint가 secure storage를 기다린다(`architecture.md` "KeyMint, Gatekeeper, secure storage를 Trusty로"). virtio 구성(`STORAGE_SELECT=virtio`)에서 `build/trusty-hafnium/.../host_tools/rpmb_dev`가 없으면 wrapper는 말없이 RPMB를 붙이지 않는다 |
| Cuttlefish의 web 화면(`https://localhost:8443`)에 그림이 없다 | QEMU에서는 나오지 않는다. `scripts/screen_view.py`를 쓴다 |
| 부팅 시간이 평소의 두 배 | host의 다른 작업. `boot_timeline.py`의 "other work on the host" 줄이 CPU 2개를 넘으면 그 값은 쓰지 않는다. 다른 작업이 없어도 host가 몇 분씩 2~3배 느려질 때가 있다(원인 미확인) |
| 재부팅이 끝나지 않고 console에 `unable to shutdown tx thread: -13` | Trusty가 재부팅 처리의 1초 제한을 넘겨 panic한 것이다. host가 느릴 때 한 번 있었고, 느린 host가 원인이라는 것은 추정이다. `scripts/s1_stop.sh` 후 다시 띄운다 |

## 확인하지 못한 것

- 다른 PC, 다른 OS, WSL이 아닌 Linux. 재현은 같은 PC의 다른 경로에서 했다.
- host 패키지를 새 설치에서 깔아 보는 것(2026-12-10에 한 번 설치했다).
- kernel source와 clang을 빈 디렉터리에서 받는 것(고정한 commit이 서버에 있는 것만 확인했다).
- 지금 구성 이외의 firmware 구성(`MSOC_SECURE_OS=trusty`, secure OS 없음)을 새 clone에서 빌드하는 것.

## 저장소

- 공개하지 않는다. 이식한 파일 넷과 `patches/`의 참고용 LK patch에 원 저작자의 배포 제한 문구가 있다(`plan.md` 4절 "저장소 정리").
- 내려받아 다시 만들 수 있는 것(`cf/`, `src/`, `build/`)은 git에 없다.
- 동작하는 상태에 이르면 commit한다. `plan.md`와 `architecture.md`를 같이 고친다.
