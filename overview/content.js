// Each chapter has three five-second beats. Timings in the evidence are guest/host measurements.
// quiz: [question, choices, index of the answer, explanation, hint shown after a wrong choice]
const chapters=[
  {
    color:'#b1f95c', category:'MACHINE', name:'가상 머신 준비',title:'가상 SoC에서 <br>Android까지',
    summary:'직접 만든 QEMU 머신 msoc에서 Android 17이 부팅되고 Trusty와 통신하는 과정을 따라가세요.',
    steps:['cvd', 'msoc', 'EL3'],
    captions:[
      'Cuttlefish의 cvd가 디스크를 조립하고 호스트 서비스를 시작합니다.',
      '래퍼가 QEMU의 기본 머신을 msoc로 바꾸고 ROM과 부팅 이미지를 연결합니다.',
      '가상 ARM64 CPU가 주소 0에서 첫 명령을 실행합니다. 시작 권한 수준은 EL3입니다.'
    ],
    route:'WSL2 → cvd → QEMU wrapper → msoc → iROM',
    notes:[
      ['무엇을 직접 만들었나','QEMU의 virt 머신을 확장해 메모리 맵과 리셋 위치를 바꾸고 Chip ID와 전원 관리 장치(PMU)의 일부 레지스터를 구현했습니다. 화면의 회로와 칩은 개념도입니다. 실제 SoC의 물리 배치를 재현하지 않습니다.'],
      ['호스트와 게스트','x86_64 호스트에서 QEMU의 TCG가 ARM64 명령을 실행합니다. 가상 CPU는 12월 13일부터 8개입니다. CPU 수는 펌웨어 빌드 설정을 따릅니다. 메모리는 4 GiB, 인터럽트 컨트롤러는 GICv3입니다. 디스크와 네트워크는 Cuttlefish가 기대하는 virtio 장치를 유지합니다.'],
      ['실행 파일','자체 빌드 QEMU 11.1.0에는 메모리 맵 확장, ARM WFE 수정과 주소 변환 캐시 최적화 패치가 들어갑니다. 게스트 메모리는 memfd로 제공합니다. 래퍼는 WSL2의 vsock 제약과 재부팅 시 센서 멈춤 현상도 처리합니다.']
    ],
    quiz:['가상 CPU가 리셋 직후 실행하는 코드는 무엇일까요?',['Android init','iROM','LK의 fastboot'],1,'리셋 벡터는 0x00000000입니다. 여기에 iROM이 들어 있습니다. 내용은 TF-A BL1입니다.','리셋 직후의 PC는 0x00000000이고, 이 주소에는 ROM이 놓여 있습니다.'],
    source:'275_cpu8_launch_8cpus.log'
  },{
    color:'#b18aff',category:'SECURE BOOT',name:'서명 검증',title:'다음 코드를 <br>믿어도 될까?',
    summary:'부팅 단계마다 다음 이미지의 서명을 검사합니다. 바이트 하나가 달라지면 어디서 멈출까요?',
    steps:['iROM', 'EPBL', '검증 실패 예시'],
    captions:[
      'iROM이 공개키로 boot0.img 안의 BL1과 EPBL 서명을 검증합니다.',
      'EPBL은 BL2를 검증해 실행한 뒤 EL3_Monitor와 Hafnium, 설정 파일 두 개, Trusty와 LK를 검증합니다.',
      'EPBL을 한 바이트 바꾼 시험에서는 iROM이 서명 오류를 발견해 부팅을 멈췄습니다.'
    ],
    route:'iROM → fwbl1 · epbl\nEPBL → bl2 · el3_mon · spmc · tos_fw_config · tb_fw_config · tzsw · bootloader',
    notes:[
      ['신뢰의 출발점','단계 이름은 Exynos 표기입니다. iROM은 TF-A BL1, EL3_Monitor는 TF-A BL31입니다. BL1은 EPBL로 넘어가기만 하는 4 KiB 블록입니다. EPBL은 EL3에서 실행되는 TF-A BL2이고, 뒤따르는 이미지를 모두 읽고 검증합니다. BL2는 non-secure EL1에서 실행되는 시스템 초기화 단계입니다. EPBL이 ERET으로 BL2에 진입하고 BL2는 SMC로 돌아옵니다. 이 환경에는 초기화할 DRAM이 없어 BL2는 한 줄을 출력하고 돌아갑니다. iROM은 TF-A BL1과 공개키를 담습니다. 16 MiB의 boot0.img는 메모리 매핑된 플래시로 연결합니다. 서명에는 ECDSA P-384와 SHA-384를 사용합니다. 공개된 Exynos 헤더 배치를 참고했고, 서명 세부 규칙은 이 프로젝트에서 정했습니다.'],
      ['실험 결과','12월 13일 8 vCPU 구성에서 정상 이미지 1건, 변조·롤백 거부 시험 14건, BL1·EPBL·BL2의 역할을 확인하는 시험 7건이 통과했습니다. 아래에서 정상 로그와 변조 로그를 비교할 수 있습니다.'],
      ['검증의 한계','ROM에 정해 둔 최소 롤백 값과 비교합니다. RPMB 기반의 영구 롤백 저장소와 실제 하드웨어 키는 아직 구현하지 않았습니다.']
    ],
    quiz:['EPBL 이미지의 한 바이트가 바뀌면 어떻게 될까요?',['iROM이 검증 실패로 멈춘다','LK가 복구 모드로 부팅한다','Android가 모듈을 다시 로드한다'],0,'iROM은 검증에 성공한 EPBL만 실행합니다. LK와 Android에 도달하기 전에 멈춥니다.','EPBL의 서명은 EPBL을 읽어 오는 앞 단계가 검증합니다.'],
    source:'294_cpu8_tamper_ecdsa_8cpus_final_qemu.log'
  },{
    color:'#54d2ff',category:'SECURE WORLD',name:'Hafnium과 Trusty',title:'보안 영역을 <br>먼저 열다',
    summary:'EL3_Monitor가 Hafnium을 시작합니다. Hafnium은 보안 파티션에서 Trusty를 실행합니다.',
    steps:['EL3_Monitor', 'Hafnium', 'Trusty'],
    captions:[
      'EL3_Monitor 안의 SPMD는 일반 영역과 보안 영역 사이의 요청을 전달합니다.',
      'Hafnium은 S-EL2에서 보안 파티션의 실행을 관리합니다.',
      'Trusty가 S-EL1에서 준비되면 일반 영역의 부트로더 LK로 넘어갑니다.'
    ],
    route:'EL3_Monitor / SPMD (EL3) → Hafnium (S-EL2) → Trusty (S-EL1)',
    notes:[
      ['현재 빌드','MSOC_SECURE_OS=hafnium, MSOC_SP=trusty 구성입니다. EL3_Monitor의 SPMD는 요청을 중계하고, Hafnium의 SPMC는 보안 파티션을 관리합니다. Trusty 안의 앱은 S-EL0에서 실행됩니다.'],
      ['함께 동작하는 두 영역','보안 영역의 Hafnium과 일반 영역의 pKVM은 서로 다른 실행 환경을 담당합니다. Android가 올라온 뒤에도 Trusty는 요청에 응답할 수 있습니다.'],
      ['별도 구성의 검증','12월 11일 raw FF-A 클라이언트로 CPU 4개의 Trusty 응답을 확인했습니다. 테스트 파티션을 선택한 다른 빌드에서는 직접 호출, 메모리 공유, 양방향 알림을 확인했습니다. 두 파티션의 동시 실행은 남은 과제입니다.']
    ],
    quiz:['현재 빌드에서 Trusty를 보안 파티션으로 실행하는 것은?',['pKVM','LK','Hafnium'],2,'S-EL2의 Hafnium이 S-EL1의 Trusty를 관리합니다. pKVM은 일반 영역의 EL2에서 동작합니다.','보안 파티션은 S-EL2에서 동작하는 SPMC가 관리합니다.'],
    source:'115_trustysp_device_test.log'
  },{
    color:'#83ffaf',category:'NORMAL WORLD',name:'Android 부팅',title:'LK에서 <br>Android 17로',
    summary:'LK가 Android 부팅 이미지를 검증하고 커널에 제어를 넘깁니다. 커널은 EL2에서 출발합니다.',
    steps:['LK · AVB', 'GKI · pKVM', 'init'],
    captions:[
      'LK가 vendor_boot의 msoc_dlkm을 읽고 Android Verified Boot 결과를 확인합니다.',
      'GKI 6.18.32가 EL2에서 시작해 pKVM을 초기화합니다. Linux는 EL1에서 실행됩니다.',
      '홈 화면이 뜨기 전, Android의 첫 번째 init 단계에서 드라이버를 불러옵니다.'
    ],
    route:'EL3_Monitor → LK → GKI (EL2) → pKVM (EL2) + Linux (EL1) → init',
    notes:[
      ['부트로더의 역할','LK는 EL2로 진입한 뒤 EL1에서 동작합니다. 부팅 슬롯을 선택하고 Android Verified Boot(AVB)를 거쳐 HVC로 커널을 EL2에서 시작합니다.'],
      ['두 검증의 범위','앞에서 확인한 P-384 서명은 펌웨어를 보호합니다. LK의 AVB는 Android 이미지를 검사합니다. 이번 로그에는 AVB OK와 device unlocked가 함께 기록됐습니다. 잠긴 상태의 부팅은 미검증입니다.'],
      ['홈 화면 확인','런처가 화면을 차지하는지 Launcher3로 확인했습니다. 12월 13일 8 vCPU 시험에서는 fastbootd와 LK fastboot를 거쳐 Android로 재부팅하는 데 성공했습니다. 아래 이미지는 12월 11일 S5 시점에 저장한 홈 화면입니다.']
    ],
    quiz:['LK가 커널을 EL2에서 시작하는 이유는 무엇일까요?',['Trusty 앱을 올리기 위해','pKVM을 초기화하기 위해','센서 데이터를 읽기 위해'],1,'커널이 EL2에서 pKVM을 초기화한 뒤 일반 Linux는 EL1에서 실행됩니다.','EL2는 하이퍼바이저가 쓰는 권한 수준입니다.'],
    source:'286_cpu8_smoke_8cpus.log'
  },{
    color:'#ffb14d',category:'AUTOLOAD',name:'드라이버 자동 로드',title:'드라이버 6개를 <br>한 번에 준비',
    summary:'vendor_boot에 모듈을 넣어 두면 첫 번째 init 단계에서 FF-A와 Trusty 드라이버가 올라옵니다.',
    steps:['vendor_boot', '모듈 6개', '로드 완료'],
    captions:[
      '빌드할 때 vendor_boot에 msoc_dlkm을 추가하고 vbmeta에 다시 서명했습니다.',
      '부팅 중 init이 FF-A 모듈 2개에 이어 Trusty 모듈 4개를 불러옵니다.',
      '12월 12일 첫 부팅에서 커널 시각 4.36초에 로드가 끝났습니다. 재부팅 뒤에도 6개 모두 확인했습니다.'
    ],
    route:'vendor_boot → msoc_dlkm → first-stage init → FF-A × 2 + Trusty × 4 → Launcher3',
    notes:[
      ['이미지 선택','실행 스크립트가 펌웨어 조합과 빌드 입력을 확인합니다. Hafnium과 Trusty 구성에 맞는 이미지가 있으면 사용합니다. 오래되거나 섞인 결과는 거부하고, 자동 로드를 끄면 기본 이미지를 사용합니다.'],
      ['세 번의 부팅','일반 부팅, fastbootd, Android 재부팅에서 모두 AVB OK와 6개 모듈을 확인했습니다. 아래는 12월 12일 첫 부팅에서 커널이 기록한 시각입니다. 호스트에서 기기를 만드는 시간은 포함하지 않습니다.'],
      ['드라이버 수명','현재 Trusty 드라이버는 실행 중에 내릴 수 없습니다. 같은 FF-A 장치를 사용하는 raw 테스트 모듈과도 동시에 쓸 수 없습니다.']
    ],
    quiz:['자동 로드 모듈을 다시 빌드했다면 무엇을 해야 할까요?',['기존 기기에서 앱만 재시작','기존 기기에서 adb만 재연결','vendor_boot를 다시 만들고 새 기기로 부팅'],2,'기기는 생성할 때 복사한 이미지를 계속 사용합니다. 새 모듈을 넣은 이미지로 새 기기를 만들어야 합니다.','자동 로드되는 모듈은 vendor_boot 이미지 안에 들어 있습니다.'],
    source:'183_review_console_three_boots.log'
  },{
    color:'#f680cc',category:'TRUSTY IPC',name:'TIPC 왕복 통신',title:'Android가 묻고 <br>Trusty가 답하다',
    summary:'테스트 앱이 Trusty의 AVB 서비스에 버전을 묻습니다. 추가로 50회 왕복한 결과는 회당 11.9ms입니다.',
    steps:['TIPC 연결', 'AVB 요청', '응답 수신'],
    captions:[
      'Android 앱이 /dev/trusty-ipc-dev0을 열고 AVB 서비스에 연결합니다.',
      '드라이버는 공유 메모리로 메시지를 주고받고 FF-A 호출로 Trusty를 실행합니다.',
      'AVB 앱의 응답은 버전 1입니다. 존재하지 않는 포트의 연결은 거부됐습니다.'
    ],
    route:'앱 → trusty-ipc → virtio / Trusty 드라이버 → pKVM → SPMD → Hafnium → Trusty → AVB 앱',
    notes:[
      ['무엇을 확인했나','Android의 사용자 프로그램이 com.android.trusty.avb에 연결했습니다. 첫 응답은 12바이트, 결과 코드 0, 버전 1입니다. 이후 50회 연속 왕복은 회당 11.9ms였습니다. 8 vCPU 기기 부하가 낮아진 뒤 단일 클라이언트로 측정했습니다.'],
      ['KeyMint와 Gatekeeper도 같은 길로','12월 13일부터 Android의 KeyMint와 Gatekeeper HAL, 보안 저장소 프록시(storageproxyd)가 같은 TIPC 장치로 게스트의 Trusty에 연결합니다. Trusty용 HAL을 odm 파티션에 넣어, 호스트의 secure_env로 가던 HAL을 대신했습니다. HAL 프로세스, 키 생성과 서명, PIN 설정과 확인, 틀린 PIN 거부, 재부팅 뒤 PIN으로 잠금 해제까지 19개 항목을 <a href="../logs/311_tee_trusty_hals_test.log" target="_blank" rel="noopener">확인했습니다</a>. 저장소의 RPMB는 호스트의 모의 장치이고, 키 증명(attestation)은 설정하지 않았습니다.'],
      ['남은 일','AVB 앱에 클라이언트 4개가 연속으로 요청할 때 본 응답 유실은 원인을 찾지 못했습니다. KeyMint와 Gatekeeper를 동시에 쓴 60건에서는 <a href="../logs/310_tee_hals_parallel_use.log" target="_blank" rel="noopener">나오지 않았습니다</a>. Trusty 로그를 커널 로그로 보내는 trusty-log도 남아 있습니다.']
    ],
    quiz:['KeyMint HAL의 요청은 지금 어디에서 처리될까요?',['호스트의 secure_env','게스트의 Trusty','Android의 system_server'],1,'12월 13일부터 KeyMint와 Gatekeeper HAL은 TIPC로 게스트의 Trusty에 연결합니다. 그 전에는 virtio-console을 거쳐 호스트의 secure_env로 갔습니다.','HAL도 테스트 앱과 같은 /dev/trusty-ipc-dev0을 엽니다.'],
    source:'287_cpu8_ko_test_trusty_8cpus.log'
  }
];
// "FF-A" must not wrap after its hyphen: U+2060 (word joiner) forbids the line break.
chapters.forEach(c=>{
  c.summary=c.summary.replace(/FF-A/g,'FF-\u2060A');
  c.captions=c.captions.map(t=>t.replace(/FF-A/g,'FF-\u2060A'));
});

// Times in host seconds from adb reboot to boot_completed and launcher focus.
const bootSeries=[[
  ['4 vCPU · 파일 기반 RAM',268.6,413.6,'254_opt_reboot_original_qemu_file_ram.log'],
  ['4 vCPU · memfd RAM',172.5,319.4,'248_opt_reboot_qemu_original_memfd.log'],
  ['4 vCPU · memfd + QEMU 최적화',135.6,233.7,'266_opt_reboot_final_no_profiler.log'],
  ['8 vCPU · 추가 패치 적용',140.5,243.6,'285_cpu8_reboot_8cpus_final.log']
],[
  ['4 vCPU · 1차',117.6,216.9,'291_cpu8_reboot_4cpus_idle_start.log'],
  ['4 vCPU · 2차',127.3,194.0,'293_cpu8_reboot_4cpus_idle_start.log'],
  ['8 vCPU · 1차',105.4,179.5,'290_cpu8_reboot_8cpus_idle_start.log'],
  ['8 vCPU · 2차',105.2,187.1,'292_cpu8_reboot_8cpus_idle_start.log']
],[
  ['호스트 HAL · 1차',118.8,172.7,'317_tee_reboot_stock_hals.log'],
  ['호스트 HAL · 2차',118.1,178.3,'318_tee_reboot_stock_hals.log'],
  ['Trusty HAL · 1차',118.7,176.7,'314_tee_reboot_trusty_hals.log'],
  ['Trusty HAL · 2차',106.9,183.7,'321_tee_reboot_trusty_hals.log']
]];
// One sentence per group, shown under the bars. Rows whose label matches bootHighlight are drawn in lime.
const bootContext=[
  '각 행은 최적화 과정에서 선택한 기록입니다. ',
  '부하가 낮아진 뒤 8개와 4개를 번갈아 두 번씩 측정했습니다. ',
  '8 vCPU 기기에서 KeyMint와 Gatekeeper의 위치만 바꿔 번갈아 측정했습니다. 차이는 실행마다의 편차 안에 있습니다. 12월 14일에 Trusty HAL 구성을 다시 잰 값은 105.9초와 183.6초입니다. '
];
const bootHighlight=/^(8 vCPU|Trusty HAL)/;
const measurements=[
  ['펌웨어 단독','0.503초','첫 출력부터 LK 시작까지','같은 QEMU에서 펌웨어 최적화 전후의 중앙값이 3.547초에서 0.503초로 줄었습니다. QEMU도 최적화한 조합은 0.504초입니다. Android와 디스크 없이 실행한 시험입니다.','261_opt_fw_time.log'],
  ['전체 기기 점검','170초','8 vCPU · 재부팅과 모듈 확인','켜진 기기에서 검사한 전체 시간입니다. Launcher3, fastbootd 진입(18초), LK fastboot 진입(2초), Android 복귀(124초), 재부팅 전후 모듈 6개를 확인했습니다. KeyMint와 Gatekeeper를 Trusty로 옮긴 기기의 12월 13일 밤 기록입니다. 같은 구성의 앞선 실행은 161초, 호스트 HAL 기기는 143초였습니다. 호스트 상태에 따라 달라집니다. 위 그래프의 재부팅 시험과는 시작과 종료 조건이 다릅니다.','332_repro_original_tree_smoke.log'],
  ['Trusty 앱 통신','11.9 ms','8 vCPU · 추가 50회 평균','기기 부하가 낮아진 뒤 한 클라이언트에서 AVB 버전을 조회했습니다. 존재하지 않는 포트에는 연결할 수 없는 것도 확인했습니다.','287_cpu8_ko_test_trusty_8cpus.log'],
  ['보안 HAL','19 / 19','KeyMint · Gatekeeper · 저장소','Android의 KeyMint와 Gatekeeper HAL이 게스트의 Trusty에서 동작하는지 확인했습니다. HAL 프로세스와 SELinux 도메인, 키 생성과 서명, PIN 설정·확인·거부, 보안 저장소 기록, 재부팅 뒤 PIN으로 잠금 해제입니다. RPMB는 호스트의 모의 장치이고 키 증명은 시험하지 않았습니다.','311_tee_trusty_hals_test.log'],
  ['부팅 단계 검증','22 / 22','8 vCPU · 정상 및 오류 경로','정상 부팅과 손상된 이미지 거부, BL1과 EPBL의 제어 전달, BL2 복귀 동작을 확인했습니다. 실제 칩의 키 저장과 외부 메모리 초기화는 별도 검증이 필요합니다.','294_cpu8_tamper_ecdsa_8cpus_final_qemu.log']
];
const guides=[
  ['어디까지 부팅해야 내 수정을 확인할 수 있나요?',`<p>펌웨어만 고쳤다면 <code>python3 scripts/fw_time.py</code>로 첫 출력부터 LK 진입까지 <a href="../logs/261_opt_fw_time.log">단독으로 측정</a>합니다. Android는 시작하지 않습니다.</p>
<p>일반 시험 모듈은 실행 중인 Android에서 <code>scripts/ko_test.sh msoc_test</code>로 <a href="../logs/165_recheck_msoc_test.log">로드부터 제거까지</a> 확인합니다. 자동 로드하는 Trusty 모듈을 바꾸면 vendor_boot를 다시 만들고 새 기기로 부팅합니다.</p>
<p>자동 로드용 이미지의 재현성과 잘못된 입력 거부는 <a href="../logs/178_vendor_boot_test.log">이미지 빌드 시험</a>에서 확인할 수 있습니다.</p>`],
  ['현재 구성으로 실행하기',`<p>외부 소스와 빌드 결과가 준비된 프로젝트 루트에서 실행합니다. 먼저 <code>cvd fleet</code>으로 기존 기기를 확인하세요. 아래는 기기가 없을 때의 순서입니다. 전체 스모크 테스트는 기기를 재부팅합니다.</p>
<pre>scripts/vendor_boot_build.sh --check
scripts/trusty_hals_build.sh --check
scripts/s1_launch.sh
scripts/s1_adb_connect.sh
scripts/trusty_hals_test.sh
scripts/s1_smoke.sh
scripts/s1_adb_connect.sh
scripts/ko_test.sh trusty</pre>
<p>화면은 <code>scripts/screen_view.py</code>를 띄우고 <code>http://localhost:8600</code>에서 봅니다. adb는 <code>127.0.0.1:6620</code>, fastbootd는 <code>tcp:127.0.0.1:6520</code>, LK fastboot는 <code>tcp:192.168.98.3:5554</code>로 연결합니다. 기기 삭제 시 디스크와 로그가 함께 사라집니다.</p>`],
  ['Hafnium과 Trusty 빌드',`<p>기존 기기를 내리고 필요한 소스와 도구를 준비한 다음 실행합니다. 처음 받아서 부팅까지 가는 전체 순서는 <a href="../README.md">README.md</a>에 있습니다.</p>
<pre>TRUSTY_OUT=$PWD/build/trusty-hafnium scripts/trusty_build.sh msoc-trusty-hafnium
MSOC_SECURE_OS=hafnium MSOC_SP=trusty scripts/tfa_build.sh msoc
scripts/ko_build.sh trusty
scripts/app_build.sh trusty
scripts/vendor_boot_build.sh
scripts/trusty_hals_build.sh</pre>
<p>모듈이 바뀌면 vendor_boot 이미지를 다시 만들고 새 기기에 적용합니다. 마지막 줄은 KeyMint와 Gatekeeper를 Trusty로 돌리는 odm, super, vbmeta 이미지를 만듭니다. 일반 모듈 개발 예제는 <code>msoc_test</code>입니다. Chip ID와 ioctl 왕복을 <a href="../logs/165_recheck_msoc_test.log">시험 로그</a>에서 볼 수 있습니다.</p>`],
  ['별도 빌드에서 확인한 기능',`<p>Hafnium에서 테스트 파티션을 선택한 구성으로 FF-A 직접 요청, 공유 메모리와 양방향 알림을 <a href="../logs/110_hf213_ffa_test.log">검증했습니다</a>. Trusty 파티션을 선택하면 <code>MSOC_AUTOLOAD=0</code>으로 생성한 기기에서 raw 클라이언트 <code>msoc_trusty_test</code>를 따로 시험할 수 있습니다.</p>
<p>Hafnium 없이 Trusty를 직접 실행하는 구성은 FF-A를 제공하지 않습니다. 서명 옵션인 RSA-4096은 <a href="../logs/246_opt_tamper_rsa_opt2.log">변조 시험</a>까지 확인했습니다.</p>`],
  ['구현 범위와 남은 과제',`<p>Android와 GKI는 사전 빌드 이미지를 사용합니다. 부팅에 필요한 실제 SoC 하드웨어 블록, OTP, 실제 RPMB와 하드웨어 키, 키 증명 설정이 남아 있습니다. KeyMint와 Gatekeeper는 게스트의 Trusty에서 동작하지만 RPMB는 호스트의 모의 장치이고 Trusty의 키와 난수 구현은 시험용입니다.</p>
<p>재부팅 시 센서 처리가 멈추는 현상은 센서 채널을 제어해 우회하고 있습니다. LK가 fastboot 진입 전에도 슬롯 시도 횟수를 줄이는 문제와 다중 클라이언트 TIPC 응답 유실도 남아 있습니다.</p>
<p><a href="../README.md">시작 가이드</a> · <a href="../architecture.md">구조 문서</a> · <a href="../plan.md">진행 기록</a> · <a href="../machine/hw/arm/msoc.c">머신 구현</a> · <a href="../scripts/qemu-wrap/config.sh">실행 설정</a></p>`]
];
