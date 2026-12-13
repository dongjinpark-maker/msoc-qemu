'use strict';
// Snapshots from observed.txt and firmware.txt, not a live QEMU connection.
const probes = [
  ['CHIP ID','10000000','LK가 읽은 칩 번호는 어디서 왔을까?',
   'LK · REG32','msoc.chipid','offset 0x0','0xE3830000','32-bit read',
   'LK의 platform_init()이 물리 주소에 대응하는 가상 주소를 읽습니다. TCG는 ARM 명령을 호스트 코드로 번역합니다. 이 접근은 MMIO여서 주소 변환 뒤 MemoryRegion의 읽기 함수로 전달됩니다.',
   'msoc_chipid_read()는 offset 0에 상수 0xE3830000을 반환합니다. LK와 커널 모듈이 같은 값을 읽어도 실제 칩 리비전이나 퓨즈를 읽었다는 증거는 없습니다.',
   '상위 버스의 base와 mask부터 내부 offset, read mux, 데이터가 오는 신호를 찾습니다. 그 신호가 상수인지, strap을 래치한 값인지, 퓨즈 로드가 끝나야 유효한지 확인합니다.',
   'firmware.txt','bootloader/platform/msoc/platform.c','LK 호출부'],
  ['iROM','00000000','첫 명령이 실행되기 전의 상태',
   'EL3h · PC = 0','virt.flash0','Secure','MOV X0, #0x830','rom.bin + 0',
   '현재 빌드를 -S로 시작해 CPU 0의 PC와 PSTATE, Secure 주소 공간을 확인했습니다. rom.bin의 첫 워드를 디스어셈블하면 X0에 값을 만드는 명령이 나옵니다.',
   'virt.c는 Secure 주소 공간에 flash0과 별도 secure RAM을 배치합니다. 펌웨어가 제공되면 QEMU 내부 PSCI를 끄고 보조 코어도 실행시키므로 초기 코어 구분은 ROM의 책임입니다.',
   '부트 코어 선택, 리셋 벡터 입력, ROM alias, 보조 코어의 reset 해제 시점, 초기 SRAM 접근 조건을 확인합니다. C 런타임을 쓰기 전에 stack과 초기화 데이터의 위치도 검토합니다.',
   'observed.txt','src/qemu/hw/arm/virt.c','머신 초기화'],
  ['EPBL 슬롯','01003000','저장장치 제어 없이 다음 이미지를 읽는 이유',
   'iROM (TF-A BL1)','virt.flash1','0x01000000','EPBL 슬롯','0x98 × 512 B',
   'EPBL의 원본은 flash1 시작 주소에 0x18 × 512바이트를 더한 0x01003000에 있습니다. 원본 이미지의 위치와 로드 후 실행되는 주소는 다릅니다.',
   'TF-A가 io_memmap으로 슬롯을 읽고 검증합니다. 서명 검증 코드는 실제로 실행됩니다. 이 접근에는 eMMC 명령, 큐 처리, DMA 완료가 필요하지 않습니다.',
   '실제 ROM이 어떤 매체와 프로토콜을 쓰는지, 컨트롤러와 PHY가 언제 준비되는지, 블록의 목적지와 오류 복구 절차를 확인합니다.',
   'firmware.txt','tfa/plat/msoc/include/msoc_boot0.h','슬롯 정의'],
  ['Secure RAM','02020000','같은 물리 주소라도 누구에게 보이는가?',
   'Secure CPU','secure-memory','Secure view','virt.secure-ram','0x02020000 …',
   'QEMU의 info mtree -f에서 CPU 0의 Secure 뷰에는 이 RAM이 있고 일반 뷰에는 없습니다. 일반 뷰에도 보이는 flash1과 비교해 보세요.',
   'TF-A는 0x02020000부터 SRAM, 0x02200000부터 Secure DRAM으로 구분합니다. QEMU는 두 부분을 하나의 별도 RAM으로 만들며 처음부터 Secure 쪽에 배치합니다.',
   '실제 메모리 보호 블록과 interconnect에서 접근 주체, 보안 속성, 초기 권한, 설정이 적용되는 시점과 DMA 접근 경로를 확인합니다. CPU 주소 공간만으로 전체 접근 정책을 판단할 수 없습니다.',
   'observed.txt','tfa/plat/msoc/include/platform_def.h','TF-A 메모리 정의'],
  ['미구현 SFR','10001000','읽은 값이 0이면 준비가 끝났을까?',
   'STR → LDR','msoc.sfr','priority −1000','0x00000000','write ignored',
   '테스트 ROM이 0x12345678을 썼지만 읽은 값은 0입니다. 로그에는 unimplemented device write와 read가 남았습니다.',
   '0x10000000~0x13FFFFFF에서 구체적인 장치가 차지하지 않은 부분은 낮은 우선순위의 msoc.sfr로 연결됩니다. BUSY가 0이 되길 기다리면 즉시 통과하고, READY가 1이 되길 기다리면 계속 대기할 수 있습니다.',
   '미할당 접근의 버스 응답과 status 비트의 실제 구동 조건을 찾습니다. 폴링 루프에는 제한 시간과 실패 처리를 두고 시험에서는 신호가 끝까지 바뀌지 않는 경우도 확인합니다.',
   'observed.txt','src/qemu/hw/misc/unimp.c','미구현 장치'],
  ['GICv3','10400000','인터럽트 컨트롤러와 IRQ 발생원',
   'CPU 0 · LDR','gicv3_dist','GICD_CTLR','0x00000030','32-bit read',
   '현재 펌웨어는 Distributor 0x10400000과 Redistributor 0x10440000 영역에 접근했습니다. 첫 번째 GICR_TYPER 접근은 0x10440008의 64비트 읽기입니다.',
   'virt의 GICv3 모델을 재사용합니다. 기본 PCIe MSI는 GICv2m 프레임을 사용합니다. 장치가 보내는 IRQ 선과 GIC가 CPU에 전달하는 인터럽트는 별도로 확인해야 합니다.',
   'IP의 sticky status와 mask, IRQ 출력, 상위 interrupt combiner, GIC 입력 번호, 극성 및 레벨·에지 방식을 추적합니다. 원인 비트를 지운 뒤 IRQ가 언제 내려가는지도 확인합니다.',
   'firmware.txt','machine/hw/arm/msoc.c','GIC 주소 배치'],
  ['PMU · RST_STAT','11860404','소프트웨어 리셋이 실제로 바꾸는 값',
   'TF-A · PSCI','msoc.pmu','+0x3A00 ← 2','RST_STAT[29]','same process',
   'TF-A의 reset 함수는 SYSTEM_CONFIGURATION의 bit 1을 씁니다. 별도 테스트 ROM으로 같은 쓰기를 재현했습니다. 다음 리셋에서 RST_STAT은 0x20000000이 됐고 요청 비트는 0이었습니다.',
   'msoc_pmu_write()는 요청 비트를 저장하지 않고 RST_STAT을 갱신한 뒤 QEMU 시스템 리셋을 요청합니다. RST_STAT 자체에 0을 써도 값은 유지됩니다. 아래에서 프로세스 재시작과 비교하세요.',
   'reset cause가 누적되는지, 어떤 reset에 지워지는지, 원인 비트를 어떻게 clear하는지 확인합니다. reset 요청이 영향을 주는 도메인과 always-on 레지스터의 유지 조건도 구분합니다.',
   'observed.txt','tfa/plat/msoc/msoc_pm.c','TF-A 리셋 코드'],
  ['PMU · 미정의','11860C00','존재하지 않을 수도 있는 레지스터가 응답한다',
   'STR → LDR','msoc.pmu','+0x0C00','0x12345678','readback OK',
   '이 offset에는 msoc.c가 정의한 레지스터 이름이나 별도 동작이 없습니다. 그런데 방금 쓴 값이 그대로 돌아옵니다.',
   'PMU 영역 전체가 uint32_t 배열입니다. 주소가 이 안에 들어오면 기본 쓰기 분기가 배열에 저장합니다. msoc.sfr와 달리 미구현 경고도 남지 않습니다.',
   '이 주소가 실제 RTL에서 선택되는지, 쓰기 허용 비트가 무엇인지, readback과 실제 기능 수행이 같은 조건인지 확인합니다. PMU에 쓴 값이 돌아와도 전원 전환의 증거가 되지는 않습니다.',
   'observed.txt','machine/hw/arm/msoc.c','PMU 구현'],
  ['UART0','13820000','UART를 켜지 않았는데도 글자가 나왔다',
   'STR · UARTDR','pl011','offset 0','호스트 출력','chardev',
   '프로젝트 펌웨어는 UARTCR에 0x301을 쓴 뒤 문자 N(0x4E)을 보냈습니다. 테스트 ROM은 UART 설정 없이 같은 데이터 레지스터에 문자를 썼습니다. 두 경우 모두 출력됐습니다.',
   'pl011_write_txdata()는 UARTEN이 0이면 경고를 남기고도 qemu_chr_fe_write_all()을 호출합니다. 테스트 로그의 “PL011 data written to disabled UART”가 그 증거입니다.',
   '주소가 같아도 목표 SoC의 UART IP가 PL011인지부터 확인합니다. 클록 게이트, reset 해제, baud 분주기, FIFO, TX enable, pinmux와 패드까지 각각 확인해야 합니다.',
   'observed.txt','src/qemu/hw/char/pl011.c','PL011 구현'],
  ['DRAM','81000000','DRAM 초기화 없이 메모리가 동작한다',
   'STR → LDR','mach-virt.ram','base 0x80000000','0x12345678','readback OK',
   '프로젝트 머신은 첫 명령 전부터 0x80000000~0x17FFFFFFF에 4 GiB RAM을 매핑합니다. 테스트 ROM은 DDR 설정 없이 0x81000000에 쓰고 읽었습니다.',
   'RAM 접근은 보통 TCG의 주소 변환 캐시를 통해 호스트 메모리로 연결됩니다. MMIO 콜백 추적에 이 접근이 나타나지 않아도 UART의 readback으로 확인할 수 있습니다. boot0의 dram_train 슬롯은 사용하지 않습니다.',
   '초기 SRAM에 코드와 스택이 들어가는지 확인하고 DDR 컨트롤러, PHY, 외부 메모리의 초기화와 training 완료 조건을 추적합니다. DRAM 준비 전에 링크된 전역변수를 건드리는지도 검사합니다.',
   'observed.txt','tfa/plat/msoc/include/msoc_boot0.h','DRAM 슬롯']
];

const menu=document.getElementById('menu');
const panel=document.getElementById('panel');
const node=(name,detail)=>'<div class="node">'+name+'<small>'+detail+'</small></div>';
function selectProbe(i){
  const [name,pa,title,src,block,offset,val,detail,action,model,rtl,record,file,ref]=probes[i];
  [...menu.children].forEach((b,k)=>b.setAttribute('aria-pressed',k===i));
  panel.innerHTML='<div class="kicker">'+name+' · 0x'+pa+'</div><h2>'+title+'</h2>'+
    '<div id="flow">'+[node(src,'0x'+(i===6?'11863A00':pa)),node(block,offset),node(val,detail)].join('<div class="wire"></div>')+'</div>'+
    '<p>'+action+'</p><h3>QEMU가 처리한 동작</h3><p>'+model+'</p>'+
    '<h3>목표 칩의 RTL에서 찾을 조건</h3><p>'+rtl+'</p>'+
    '<a href="'+record+'">관찰 기록 ↗</a><a href="../../'+file+'">'+ref+' ↗</a>';
}
probes.forEach(([name,pa],i)=>{
  const b=document.createElement('button');
  b.innerHTML=name+'<small>0x'+pa+'</small>';
  b.onclick=()=>selectProbe(i);
  menu.append(b);
});
selectProbe(0);

const modes=[
  ['00010000','12345678','12345678','처음 시작한 프로세스에서 RST_STAT은 PIN_RESET(bit 16)입니다. 두 위치에 0x12345678을 쓰고 읽은 직후입니다.'],
  ['20000000','12345678','12345678','같은 QEMU 프로세스에서 소프트웨어 리셋을 거쳤습니다. 원인은 SWRESET(bit 29)으로 바뀌고 두 값은 유지됐습니다. DRAM 한 워드의 관찰 결과를 실제 칩의 유지 보장으로 해석할 수는 없습니다.'],
  ['00010000','00000000','00000000','새 QEMU 프로세스에서 테스트 ROM을 다시 시작한 직후입니다. Cuttlefish 래퍼도 게스트 재부팅 때 QEMU를 다시 띄웁니다. 이 경로에서는 이전 프로세스의 PMU 배열이 사라집니다.']
];
const buttons=[...document.querySelectorAll('#resetModes button')];
buttons.forEach((b,i)=>b.onclick=()=>{
  buttons.forEach((o,k)=>o.setAttribute('aria-pressed',k===i));
  document.querySelector('.readout').innerHTML=['RST_STAT','INFORM0','DRAM · 0x81000000'].map((label,k)=>'<div>'+label+'<b>0x'+modes[i][k]+'</b></div>').join('');
  document.getElementById('explain').textContent=modes[i][3];
});
buttons[1].click();

function updateGates(){
  const [rst,en,full,active,mux]=[...document.querySelectorAll('#gates input')].map(c=>c.checked);
  const push=rst&&en&&!full,tx=active&&mux;
  document.getElementById('conditions').textContent='fifo_push = '+Number(push)+'　/　tx_to_pad = '+Number(tx);
  document.getElementById('hint').textContent=(push?'FIFO에 새 쓰기가 들어갑니다. ':'FIFO에 새 쓰기가 들어가지 않습니다. ')+(tx?'현재 송신 신호가 패드로 전달됩니다.':'현재 패드에서 송신을 볼 수 없습니다.');
}
document.getElementById('gates').onchange=updateGates;
updateGates();
