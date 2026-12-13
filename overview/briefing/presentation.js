'use strict';
(() => {
  const $ = id => document.getElementById(id);
  const one = selector => document.querySelector(selector);
  const list = selector => Array.from(document.querySelectorAll(selector));
  const set = (id, text) => { $(id).textContent = text; };
  const number = i => String(i).padStart(2,'0');
  const clock = seconds => Math.floor(seconds/60) + ':' + number(seconds % 60);
  const slides = list('#frame>section');
  const MAIN = slides.findIndex(s => s.dataset.key === 'data');
  const total = NOTES.slice(0,MAIN).reduce((sum,n) => sum+n.time,0);
  const reduced = matchMedia('(prefers-reduced-motion: reduce)');
  const icons = {
    all: '<path d="M3 3h7v7H3zm11 0h7v7h-7zM3 14h7v7H3zm11 0h7v7h-7z"/>',
    prev: '<path d="M15 5l-7 7 7 7"/>', next: '<path d="M9 5l7 7-7 7"/>',
    full: '<path d="M3 9V3h6m6 0h6v6m0 6v6h-6M9 21H3v-6"/>',
    exit: '<path d="M9 3v6H3m18 0h-6V3M3 15h6v6m6 0v-6h6"/>',
    table: '<rect x="3" y="4" width="18" height="16" rx="2"/><path d="M3 10h18M9 10v10"/>',
    book: '<path d="M12 6c-3-2-6-2-10-1v14q6-2 10 1 4-3 10-1V5c-4-1-7-1-10 1v14"/>',
    help: '<circle cx="12" cy="12" r="9.5"/><path d="M9 9a3 3 0 1 1 5 2.3q-2 1-2 3M12 17h.1"/>',
    play: '<path stroke="none" fill="currentColor" d="M6 3 21 12 6 21Z"/>',
    pause: '<path stroke-width="4" d="M8 5v14M16 5v14"/>',
    close: '<path d="m5 5 14 14M19 5 5 19"/>',
    code: '<path d="m7 6-5 6 5 6m10 0 5-6-5-6M14 3l-4 18"/>',
    rtl: '<path d="M2 6h5v6h5v6h5v-6h5M2 18h5M17 6h5M12 4v3"/>',
    model: '<path d="M2.5 6.5 12 1l9.5 5.5v11L12 23l-9.5-5.5ZM3 7l9 5 9-5M12 12v10M7 4l9 5"/>',
    sw: '<rect x="1.5" y="3.5" width="21" height="17" rx="3"/><path d="m6 9 3 3-3 3m6 0h5"/>',
    check: '<rect x="4" y="4" width="16" height="16" rx="3"/><path d="M8 1v3m8-3v3M8 20v3m8-3v3M1 8h3m-3 8h3m16 0h3m-3-8h3M8 12l3 3 5-6"/>',
    restart: '<path d="M3.4 11A9 9 0 1 1 6 18M3 4v7h7"/>',
    open: '<path d="M14 3h7v7M21 3 10 14M9 4H4v16h16v-5"/>'
  };
  const icon = (name,w=1.8) => `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="${w}" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">${icons[name]}</svg>`;
  list('[data-icon]').forEach(el=>el.insertAdjacentHTML('afterbegin',icon(el.dataset.icon)));
  list('[data-art]').forEach(el=>{el.innerHTML=icon(el.dataset.art,1.45)});
  const code = n => n<MAIN ? number(n+1) : 'ABC'[n-MAIN];
  const topic = n => slides[n].dataset.title;
  slides.forEach((s,i) => {
    s.setAttribute('aria-label',topic(i));
    s.insertAdjacentHTML('afterbegin',`<div class="topline"><b class="spark"></b>MOBILE SoC<i class="cut"></i><span class="topic">${s.dataset.category}</span><span>${i<MAIN?code(i)+' / '+MAIN:'APPENDIX '+code(i)}</span></div>`);
    const seg=document.createElement('button');
    seg.title=code(i)+'　'+topic(i);
    seg.setAttribute('aria-label',seg.title);
    seg.innerHTML='<i></i>';
    seg.addEventListener('click',()=>go(i));
    seg.classList.toggle('appendix',i>=MAIN);
    $('segments').append(seg);
  });
  const segments = list('#segments button');
  let current=-1, back=0, motionTime=1.65, playing=false, elapsed=0;
  let loopIndex=0, revision=1, impact=0, mode=0, inspectIndex=7, activeDialog='', monitor=null;
  let inputs=[10,2,1], activeCanvas, sx=0,sy=0,dx=0,dy=0, entered=0;
  function select(group,index){
    list(group+' button').forEach((b,j)=>b.setAttribute('aria-pressed',String(j===index)));
  }
  function options(group,callback){
    list(group+' button').forEach((b,j)=>b.addEventListener('click',()=>{
      pause();callback(j);refreshNotes();
    }));
  }
  Silicon.map($('map'),$('blocks'));
  const block = key => one(`[data-block="${key}"]`);
  for(const key of ['PMU','ISP']) block(key).classList.add('marked','pulse');
  function changeRevision(i){
    revision=i;
    select('#rev',i);
    ['marked','gated','pulse'].forEach(c=>block('CMU').classList.toggle(c,!!i));
    one('.logic').classList.toggle('single',!i);
    set('ruleTitle',i?'클록이 늦으면 시작 요청이 무시됩니다':'기존 코드는 전원만 확인합니다');
    set('ruleBody',i?'클록이 빨리 준비되면 성공하고, 조금 늦으면 실패합니다. 시작 코드는 한 줄도 바뀌지 않았습니다.':'전원이 들어오면 곧바로 시작합니다. 이전 칩에선 이 순서로 잘 됐습니다. 위에서 새 칩을 선택해 보세요.');
  }
  options('#rev',changeRevision);
  const loopSteps=[
    ['HW 설계','새 칩의 동작을 정합니다','칩의 설계 코드(RTL)에서 시작 조건이 바뀌었습니다. HW팀이 어떤 경우에 시작 요청을 무시하는지 알려줍니다.'],
    ['플랫폼 개발','시험 환경을 한 번 만들어 공유합니다','내 PC에서 칩용 코드를 돌리는 프로그램이 QEMU입니다. 플랫폼팀이 클록을 일부러 늦출 수 있는 카메라 모델을 제공합니다.'],
    ['SW 개발','내 PC에서 실패를 반복합니다','같은 조건에서 수정 전후의 코드를 돌립니다. 가상 칩이 남긴 실행 기록을 이슈에 첨부하면 HW팀도 같은 순서를 따라갈 수 있습니다.'],
    ['HW 검증','처음 달라진 지점을 찾습니다','SW가 보낸 요청을 실제 설계 코드에 다시 넣어 봅니다. 가상 칩과 답이 다르면 그 지점부터 양쪽 팀이 함께 확인합니다.']
  ];
  function loopStep(i){
    loopIndex=i;
    select('.loopNodes',i);
    ['loopRole','loopAct','loopDetail'].forEach((id,k)=>set(id,loopSteps[i][k]));
    if(!reduced.matches&&current===3)
      one('.loopFocus').animate([{opacity:.3,transform:'translateY(10px)'},{opacity:1,transform:'none'}],{duration:340});
  }
  options('.loopNodes',loopStep);
  function impactCase(i){
    impact=i;select('#impact',i);
    for(const suffix of ['Diff','Tasks']){
      $('single'+suffix).hidden=!!i;
      $('shared'+suffix).hidden=!i;
    }
  }
  options('#impact',impactCase);
  const trials=ISP.trials, positions=trials.slice(0,5).map(t=>t.clock);
  const reg = addr => ['POWER','STATUS','START','ACTIVE'][addr/4];
  const tc = v => v===99?'미응답':'순번 '+v;
  const cases=['A · 기존 설계 기준','B · 기존 모델과 SW','B · 모델만 갱신','B · 모델과 SW 갱신'];
  // Hold hardware constant at revision B. Only the firmware condition changes.
  const checkNames=['바로 준비','시작 직전 준비','조금 늦게 준비','마지막 확인 때 준비','끝까지 미응답'];
  let patched=0, chosenTest=2;
  function replayCheck(fixed){
    return positions.map((clock,i)=>{
      const t=trials[(fixed?15:10)+i];
      const start=t.trace.findIndex(([op,addr])=>op==='W'&&addr===8);
      const polls=t.trace.filter(([op,addr])=>op==='R'&&addr===4).length;
      const pass=t.same && (clock===99
        ? start<0 && polls===6 && t.swResult==='timeout' && t.rtlResult==='no_start'
        : start>=clock && t.swResult==='active' && t.rtlResult==='active');
      const result=t.swResult==='timeout'?'시간 초과 보고':pass?'정상 시작':'너무 일찍 요청';
      return {t,start,polls,pass,result,label:checkNames[i]};
    });
  }
  function describeCheck(test){
    const {t,pass,polls,start}=test;
    if(start<0)return '여섯 번 확인해도 준비되지 않아 시작 요청을 보내지 않고 대기를 끝냈습니다.';
    if(t.clock===99)return '클록이 끝까지 오지 않았는데도 시작을 요청했습니다. 이때는 요청을 포기해야 합니다.';
    if(!pass)return '클록보다 먼저 시작을 요청해 실패했습니다. 같은 지연을 주면 이 문제를 다시 볼 수 있습니다.';
    if(polls===1)return '시작할 때 이미 클록이 준비됐습니다. 이 조건만 시험하면 기존 코드의 문제가 보이지 않습니다.';
    return '준비 상태를 '+polls+'번 확인한 뒤 시작했습니다. 지연 조건은 그대로 두고 코드만 바꾼 결과입니다.';
  }
  function pickCheck(i){
    chosenTest=i;
    const row=replayCheck(patched)[i];
    select('#testList',i);
    set('patchInsight',describeCheck(row));
  }
  function patch(i){
    patched=i;
    const rows=replayCheck(i), passed=rows.filter(row=>row.pass).length;
    const desk=one('.patchDesk');
    desk.classList.toggle('fixed',!!i);
    set('guard',i?'전원과 클록이 모두 준비되면':'전원만 준비되면');
    set('applyFix',i?'기존 코드로 되돌리기':'클록도 확인하도록 고치기 →');
    set('testScore',passed+' / 5 통과');
    $('testList').innerHTML=rows.map((r,j)=>
      '<button class="'+(r.pass?'pass':'fail')+'" style="--order:'+j+'"><span>'+r.label+
      '</span><span>'+r.result+'</span><b>'+(r.pass?'✓ 통과':'× 실패')+'</b></button>').join('');
    list('#testList button').forEach((b,j)=>b.onclick=()=>{pause();pickCheck(j);refreshNotes()});
    pickCheck(chosenTest);
  }
  $('applyFix').onclick=()=>{pause();patch(1-patched);refreshNotes()};
  $('tryFix').onclick=()=>go(2);
  $('patchProof').onclick=()=>dialog('review');
  function review(){
    const body=$('drawerBody'), a=replayCheck(0), b=replayCheck(1);
    const before=a[chosenTest],after=b[chosenTest];
    const sequence=({start,polls,t})=>'전원 켜기 → 준비 확인 '+polls+'회 → '+
        (start===-1?'시작 생략 → 시간 초과 보고':'시작 요청 → '+(t.swResult==='active'?'정상 시작':'시작 실패'));
    body.innerHTML='<h3>카메라 시작 조건에 클록 확인 추가</h3>'+
      '<p>기존 코드는 전원이 켜지면 바로 시작했습니다. 수정한 코드는 클록도 준비될 때까지 기다리고, 여섯 번 확인해도 준비되지 않으면 대기를 끝냅니다.</p>'+
      '<div class="beforeAfter"><b>'+before.label+'　·　같은 조건에서 비교</b><p>수정 전　'+sequence(before)+'</p><p>수정 후　'+sequence(after)+'</p></div>'+
      '<p>클록 준비 시점 다섯 가지 중 기존 코드가 통과한 조건은 '+a.filter(r=>r.pass).length+'개, 수정한 코드가 통과한 조건은 '+b.filter(r=>r.pass).length+'개입니다. 네 번의 시작과 한 번의 안전한 중단을 확인했습니다.</p>'+
      '<div class="codeLegend">실행한 예제 펌웨어의 시작 조건 상수 FW_MASK를 1에서 3으로 변경했습니다. 두 버전 모두 새 설계를 반영한 가상 칩에서 실행한 뒤 RTL과 대조했습니다. 실제 카메라 영상은 시험하지 않았습니다.</div>'+
      '<div class="rawActions"><button class="outline" id="seeSW">펌웨어 코드 보기</button><button class="outline" id="seeTrace">현재 선택의 원본 기록</button></div>';
    $('seeSW').onclick=()=>{dialog('code');codeTour(2)};
    $('seeTrace').onclick=()=>{inspect((patched?15:10)+chosenTest);go(MAIN)};
  }
  let workIndex=0;
  const workChoices=list('#workModes button').map(b=>b.textContent);
  function showWork(i){
    workIndex=i;
    select('#workModes',i);
    list('#workResults article').forEach((el,j)=>el.hidden=i!==j);
  }
  options('#workModes',showWork);
  const tests=[
    ['기존 모델만 성공을 알립니다','모델과 RTL이 불일치합니다','기존 SW는 전원만 확인하고 순번 2에 시작합니다. 새 RTL은 클록이 아직 준비되지 않아 시작 요청을 무시합니다.','#ffab88'],
    ['모델을 갱신하니 실패가 재현됩니다','두 쪽 모두 거절합니다','새 모델에 클록 조건을 반영했습니다. 기존 SW의 시작 순서가 문제라는 사실을 이제 가상 환경에서도 확인할 수 있습니다.','#ffce8e'],
    ['클록을 기다리자 양쪽 모두 시작합니다','두 쪽 모두 성공합니다','수정한 SW는 순번 4에서 전원과 클록을 모두 확인합니다. 순번 5에 시작을 요청하고 양쪽에서 실행 상태를 읽습니다.','#6dffe0']
  ];
  const svgText=(x,y,content,color='#d1daeb',cls='',anchor='middle')=>`<text x="${x}" y="${y}" fill="${color}" class="${cls}" text-anchor="${anchor}">${content}</text>`;
  const rect=(x,y,width,height,color,r=0)=>`<rect x="${x}" y="${y}" width="${width}" height="${height}" fill="${color}" rx="${r}"/>`;
  // Show actual, recorded accesses and their independent read results. Unused
  // positions on the axis are deliberately empty, not interpolated CPU cycles.
  function showCase(i,animate=true){
    mode=i;select('#testModes',i);
    const t=trials[5*(i+1)+positions.indexOf(4)];
    const [headline,verdict,detail,accent]=tests[i];
    set('demoTitle',headline);set('verdictTitle',verdict);set('verdictBody',detail);
    $('verdictTitle').style.color=accent;
    const x=j=>212+j*124, split=x(t.clock)-62, padding=153;
    let out=`<svg viewBox="0 0 1420 294" role="img" aria-label="${verdict}. ${detail}">`;
    out+=svgText(32,48,'접근 순번','#9eb0c6','minor','start')+
         svgText(32,107,'클록 상태','#b9cbe2','','start')+
         svgText(32,185,'SW 요청','#b9cbe2','','start')+
         svgText(32,250,'접근 값','#b9cbe2','','start');
    out+=rect(padding,74,split-padding,50,'#2d3546',8)+rect(split,74,x(6)+61-split,50,'#164440',8)+
         svgText((split+padding)/2,107,'대기 중','#c8d0df')+svgText((split+x(6)+61)/2,107,'준비 완료','#84ffe1');
    out+=`<path d="M${split} 57V271" fill="none" stroke="#87fce2" stroke-dasharray="5 5" opacity=".7" stroke-width="2"/>`;
    out+=rect(padding,214,864,1,'#415065');
    for(let k=0;k<7;k++){
      const row=t.trace[k];
      out+=svgText(x(k),48,k,row?'#ffffff':'#6f819a','mon');
      if(!row){out+=svgText(x(k),185,'·','#5b687b');continue;}
      const [op,addr,q,r]=row, isStart=addr===8, mismatch=op==='R'&&q!==r;
      const color=isStart?accent:op==='W'?'#c2baff':addr===12?accent:'#cfe7ff';
      out+=`<g class="tick" style="--step:${k}">`;
      if(isStart)out+=rect(x(k)-56,145,112,57,'#ffffff12',7);
      out+=svgText(x(k),181,reg(addr),color,'mon');
      out+=svgText(x(k),250,op==='W'?'쓰기 '+q:mismatch?q+' / '+r:addr===4?q.toString(2).padStart(2,'0'):q,color,'');
      out+='</g>';
    }
    const [, ,q,r]=t.trace.at(-1);
    out+=rect(1062,22,1,250,'#35455b')+svgText(1101,48,'ACTIVE','#b4c3db','mon','start');
    out+=svgText(1100,127,'QEMU','#dae5f5','','start')+svgText(1100,222,'RTL B','#dae5f5','','start');
    out+=`<g class="tick" style="--step:${t.trace.length}">`;
    [q,r].forEach((v,k)=>{
      const c=v?'#6dffe0':'#ffb38e', y=119+95*k;
      out+=rect(1217,y-31,163,62,v?'#123b38':'#402923',10)+svgText(1299,y+8,v?'1  ·  시작':'0  ·  멈춤',c);
    });
    out+='</g></svg>';
    $('wave').innerHTML=out;
    $('wave').classList.toggle('sweep',animate&&!reduced.matches);
  }
  options('#testModes',showCase);
  $('replay').addEventListener('click',()=>{pause();showCase(mode)});
  function makeMatrix(){
    const cells=['<div class="col matrixLabel">설계와 SW 조합</div>'];
    positions.forEach(p=>cells.push(`<div class="col">${tc(p)}</div>`));
    $('casePicker').innerHTML=cases.map((c,i)=>`<option value="${i}">${c}</option>`).join('');
    $('clockPicker').innerHTML=positions.map((v,k)=>`<option value="${k}">${tc(v)}</option>`).join('');
    trials.forEach((t,i)=>{
      const row=Math.floor(i/5);
      if(i%5===0)cells.push(`<div class="matrixLabel"><small>RTL ${t.rtl}</small>${cases[row].slice(4)}</div>`);
      const [kind,result]=!t.same?['miss','모델만 성공']:t.rtlResult==='rejected'?['reject','모두 거절']:t.rtlResult==='active'?['ok','모두 시작']:['timeout','SW 시간 초과'];
      cells.push(`<button class="cell-${kind}" style="--i:${i}" aria-label="${cases[row]}, ${tc(t.clock)}, ${result} 기록 열기" title="레지스터 접근 기록 열기">${result}</button>`);
    });
    $('matrix').innerHTML=cells.join('');
    list('#matrix button').forEach((b,i)=>b.addEventListener('click',()=>{inspect(i);go(MAIN)}));
    ['casePicker','clockPicker'].forEach(id=>$(id).onchange=()=>{inspect(+$('casePicker').value*5 + +$('clockPicker').value);refreshNotes()});
  }
  function inspect(i){
    inspectIndex=i;
    $('casePicker').value=Math.floor(i/5);$('clockPicker').value=i%5;
    const row=(arr,bad=false)=>`<div role="row" class="tr ${bad?'mis':''}">${arr.map(s=>`<span role="cell">${s}</span>`).join('')}</div>`;
    $('traceTable').setAttribute('role','table');
    $('traceTable').setAttribute('aria-label','레지스터 접근 순서와 판독값');
    $('traceTable').innerHTML=row(['순번','레지스터','쓰기 값','QEMU 읽기','RTL 읽기'])+
      trials[i].trace.map(([op,addr,q,r],k)=>row([k,reg(addr),op==='W'?q:'–',op==='R'?q:'–',r??'–'],op==='R'&&q!==r)).join('');
  }
  function saveJSON(){
    const a=document.createElement('a');
    a.href=URL.createObjectURL(new Blob([JSON.stringify(ISP,null,2)],{type:'application/json'}));
    a.download='ISP-QEMU-RTL.json';a.click();
    setTimeout(()=>URL.revokeObjectURL(a.href),2000);
  }
  $('saveData').addEventListener('click',saveJSON);

  const presets=[[10,2,1],[1,2,1],[10,2,7]];
  const vars=['Wait','Prep','Fix'];
  function calculate([wait,prep,fix]){
    const base=wait+6+2, parallel=Math.max(wait,prep+6)+fix+2;
    const savings=base-parallel;
    return {base,parallel,savings};
  }
  function schedule(values){
    inputs=[...values];
    const [w,p,f]=inputs;
    const {base,parallel,savings}=calculate(inputs);
    vars.forEach((v,i)=>{$('d'+v).value=inputs[i];set('val'+v,inputs[i]+'일')});
    select('#presets',presets.findIndex(a=>a.every((v,k)=>v===inputs[k])));
    const delta=savings===0?'차이 없음':Math.abs(savings)+(savings>0?'일 단축':'일 지연');
    set('delta',delta);
    $('delta').className=savings>0?'':savings<0?'loss':'same';
    const overlap=w-p;
    set('earlyStart',overlap===0?'같은 날':Math.abs(overlap)+'일 '+(overlap>0?'먼저':'늦게'));
    $('earlyStart').className=overlap===0?'same':overlap<0?'loss':'';
    const explain=overlap>0?`가상 칩이 ${p}일 뒤 준비돼 내 코드를 ${overlap}일 먼저 돌릴 수 있습니다.`:
       overlap===0?'통합본과 가상 칩을 같은 날 받습니다.':`전체 통합본이 가상 칩보다 ${p-w}일 먼저 준비됩니다.`;
    set('deltaNote',`${explain} 추가 재작업 ${f}일을 포함한 검증 완료까지는 기존 ${base}일, 선개발 ${parallel}일입니다.`);
    const colors=['#7a889b','#6756c4','#00877a','#c76433','#212e48'];
    const labels=['HW 통합 대기','모델 준비','SW 개발','재작업','RTL 대조'];
    const m= Math.max(base,parallel);
    const step=m<=12?2:m<=20?4:5;
    const last=Math.ceil(m/step)*step;
    const width=677/last,x=t=>114+t*width;
    let svg=`<svg viewBox="0 0 930 320" role="img" aria-label="기존 ${base}일, 선개발 ${parallel}일, ${delta}">`;
    colors.forEach((c,i)=>{
      const x0=[0,206,383,553,713][i];
      svg+=rect(x0,4,17,17,c,4)+svgText(x0+26,20,labels[i],c,'mini','start');
    });
    for(let t=0;t<=last;t+=step){
      svg+=rect(x(t),70,1,196,'#ccd3df')+svgText(x(t),300,t+'일','#4e6173','mini');
    }
    function bar(t,d,y,index,height=48){
      if(d===0)return;
      const len=d*width;
      svg+=rect(x(t)+.65,y,len-1.3,height,colors[index],Math.min(5,len/4));
      if(len>19)svg+=svgText(x(t)+len/2,y+height/2+8,d,'white');
    }
    const label=(str,y,d)=>{
      svg+=svgText(1,y,str,'#1a2741','','start')+svgText(905,y,d+'일','#1a2741','','end');
    };
    label('기존',110,base);
    bar(0,w,78,0);bar(w,6,78,2);bar(w+6,2,78,4);
    const m1=Math.max(w,p+6);
    label('선개발',222,parallel);
    bar(0,w,166,0,43);bar(0,p,216,1,43);bar(p,6,216,2,43);
    if(w!==p+6)svg+=`<path d="M${x(Math.min(w,p+6))+3} ${w<p+6?187:237}H${x(m1)-1}" fill="none" stroke="#62718e" stroke-width="2.5" stroke-dasharray="4 4"/>`;
    bar(m1,f,188,3);bar(m1+f,2,188,4);
    $('gantt').innerHTML=svg+'</svg>';
  }
  function choosePreset(i){schedule(presets[i])}
  options('#presets',choosePreset);
  vars.forEach(v=>$('d'+v).addEventListener('input',()=>{
    pause();schedule(vars.map(k=>+$('d'+k).value));refreshNotes();
  }));
  const motionScenes = {0:'package',8:'layers',11:'closeArt'};
  const bounds = (v,min,max) => Math.min(max,Math.max(v,min));
  function fit(){
    const el=$('display');
    $('frame').style.setProperty('--scale',Math.min(el.clientWidth/1600,el.clientHeight/900));
  }
  function parsed(){
    let h=location.hash.substring(1).toUpperCase();
    if(/^[ABC]$/.test(h))return MAIN+'ABC'.indexOf(h);
    if(/^\d+$/.test(h))return bounds(+h-1,0,slides.length-1);
    return 0;
  }
  function go(index,automatic=false,hash=true){
    if(!automatic)pause();
    index=bounds(index,0,slides.length-1);
    if(current<MAIN&&current>=0&&index>=MAIN)back=current;
    if($('drawer').open)$('drawer').close();
    if(current===index)return;
    const focused=document.activeElement;
    if(focused&&focused.closest('section'))focused.blur();
    const returning=current>=MAIN&&index===back;
    current=index;elapsed=0;
    slides.forEach((s,k)=>{
      s.classList.toggle('on',k===index);
      s.inert=index!==k;
      s.setAttribute('aria-hidden',String(k!==index));
      segments[k].classList.toggle('past',k<index);
      segments[k].style.setProperty('--progress',0);
      if(k===index)segments[k].setAttribute('aria-current','step');
      else segments[k].removeAttribute('aria-current');
    });
    if(hash&&parsed()!==current){
      const dest='#'+(current<MAIN?current+1:code(current));
      try{history.replaceState(null,'',dest)}catch{location.hash=dest}
    }
    const main=index<MAIN;
    activeCanvas=$(motionScenes[index]||'');
    entered=motionTime;
    if(activeCanvas)Silicon.scene(activeCanvas,motionTime,sx,sy,reduced.matches?1:0);
    $('prev').disabled=index===0;$('next').disabled=index===slides.length-1;
    set('count',code(index)+' / '+(main?MAIN:'C'));
    $('drill').innerHTML=icon(main?'table':'prev')+`<span>${main?'부록':'본문 복귀'}</span>`;
    $('drill').setAttribute('title',main?'부록 열기  A':'본문 복귀  A');
    $('drill').setAttribute('aria-label',main?'부록 열기':'본문 복귀');
    $('play').disabled=!main;
    if(index===2&&!returning) {chosenTest=2;patch(0)}
    if(index===5)showWork(0);
    if(index===6)showCase(0);
    if(index===4)impactCase(0);
    if(index===1)changeRevision(0);
    if(index===3)loopStep(0);
    if(index===9)choosePreset(0);
    set('announce',code(current)+' '+topic(current));
    refreshNotes();updatePlay();
    if(playing)direct(0,true);
    if(window.scrollY)window.scrollTo(0,0);
  }
  function jump(step){go(current+step)}
  function drill(){go(current>=MAIN?back:MAIN)}
  function builds(){
    const preset=presets.findIndex(a=>a.every((v,i)=>v===inputs[i]));
    return ({
      1:[revision,changeRevision,['기존 조건','클록 조건 추가']],
      2:[patched,patch,['기존 코드','클록도 확인하기']],
      3:[loopIndex,loopStep,['RTL 변경','QEMU 모델','SW 실행','RTL 검증']],
      4:[impact,impactCase,['ISP 단독 변경','공유 클록 변경']],
      5:[workIndex,showWork,workChoices],
      6:[mode,showCase,['기존 모델','모델 갱신','SW 수정']],
      9:[preset,choosePreset,['기본 가정','짧은 대기','재작업 증가']]
    })[current];
  }
  function advance(delta=1){
    pause();
    const [n,selectStep,labels]=builds()||[];
    if(labels&&n>=0&&labels[n+delta]){
      selectStep(n+delta);refreshNotes();return;
    }
    jump(delta);
    if(delta<0&&builds()){
      const [,fn,steps]=builds();fn(steps.length-1);refreshNotes();
    }
  }
  function buildHint(){
    const [n,,labels]=builds()||[];
    const show=labels&&n>=0&&labels[n+1]&&!playing;
    return show? (n+2)+'/'+labels.length+'　'+labels[n+1]:'';
  }
  function updateBuild(){
    const hint=buildHint();
    $('buildNext').hidden=!hint;
    $('buildNext').innerHTML=hint?'<kbd>Space</kbd>'+hint+icon('next'):'';
  }
  $('buildNext').onclick=()=>advance();
  function updatePlay(){
    const label=playing?'일시 정지':'자동 재생';
    $('play').innerHTML=icon(playing?'pause':'play')+'<span>'+label+'</span>';
    $('play').setAttribute('aria-label',label);
    $('play').setAttribute('aria-pressed',String(playing));
    $('play').title=label+'  P';
    set('timer',current<MAIN?clock(remaining()):'');
    $('timer').title='남은 자동 재생 시간';
    document.body.classList.toggle('playing',playing);
    updateBuild();
  }
  function remaining(){
    return Math.max(0,Math.ceil(NOTES.slice(Math.max(current,0),MAIN).reduce((s,n)=>s+n.time,0)-elapsed));
  }
  function pause(){
    if(!playing)return;
    playing=false;updatePlay();refreshMonitor();
  }
  function play(){
    if(current>=MAIN)return;
    if(playing)return pause();
    if($('drawer').open)$('drawer').close();
    if(elapsed>=NOTES[current].time)go(0);
    playing=true;
    updatePlay();direct(elapsed,true);refreshMonitor();ensureFrame();
  }
  // Cues fire once on each section of the demonstration. Manual input pauses the tour.
  function direct(t,force=false){
    let changed=false;
    function adjust(value,last,fn){
      if(force||value!==last){fn(value);changed=true}
    }
    if(current===1)adjust(t<10?0:1,revision,changeRevision);
    if(current===2){
      adjust(t<12?0:1,patched,patch);
      adjust(t<20?2:4,chosenTest,pickCheck);
    }
    if(current===3)adjust(Math.min(3,Math.floor(t/8)),loopIndex,loopStep);
    if(current===4)adjust(t<21?0:1,impact,impactCase);
    if(current===5)adjust(t<11?0:t<21?1:2,workIndex,showWork);
    if(current===6)adjust(t<16?0:t<31?1:2,mode,showCase);
    if(current===9){
      const pick=t<15?0:t<24?1:t<33?2:0;
      if(force||!inputs.every((v,i)=>v===presets[pick][i])){
        choosePreset(pick);changed=true;
      }
    }
    if(changed)refreshNotes();
  }
  let raf=0,last=0,drawAt=0;
  function ensureFrame(){
    if(!raf&&!document.hidden&&!$('drawer').open&&!$('theatre').open&&(playing||activeCanvas&&!reduced.matches)){
      last=performance.now();raf=requestAnimationFrame(frame);
    }
  }
  function frame(t){
    raf=0;
    if(document.hidden||$('drawer').open||$('theatre').open||!$('pitch').hidden)return;
    const d=Math.min(.5,Math.max(0,t-last)/1000);
    last=t;motionTime+=d;
    if(playing){
      elapsed+=d;
      if(elapsed>=NOTES[current].time){
        if(current<MAIN-1)go(current+1,true);
        else{elapsed=NOTES[current].time;pause()}
      }else direct(elapsed);
      if(!$('timer').textContent.endsWith(clock(remaining())))set('timer',clock(remaining()));
      segments[current].style.setProperty('--progress',Math.min(1,elapsed/NOTES[current].time));
      if(monitor&&!monitor.closed){
        const out=monitor.document.getElementById('remain');
        if(out)out.textContent=clock(remaining());
      }
    }
    if(activeCanvas&&!reduced.matches&&t-drawAt>41){
      drawAt=t;
      sx+=(dx-sx)*.076;sy+=(dy-sy)*.076;
      const u=bounds((motionTime-entered)/1.75,0,1);
      Silicon.scene(activeCanvas,motionTime,sx,sy,u*u*(3-2*u));
    }
    if(!raf&&(playing||activeCanvas&&!reduced.matches))raf=requestAnimationFrame(frame);
  }
  function syncMotion(){
    if(reduced.matches&&activeCanvas)Silicon.scene(activeCanvas,1.65,0,0);
    ensureFrame();
  }
  const resize=new ResizeObserver(fit);
  resize.observe($('display'));
  reduced.addEventListener('change',syncMotion);
  document.addEventListener('visibilitychange',ensureFrame);
  $('display').addEventListener('pointermove',e=>{
    if(e.pointerType==='touch')return;
    dx=bounds(e.clientX/innerWidth-.5,-.5,.5);dy=bounds(e.clientY/innerHeight-.5,-.5,.5);
  });
  $('display').addEventListener('pointerleave',()=>{dx=dy=0});
  for (const s of slides) s.addEventListener('transitionend',ev=>{if(ev.target===s&&s.classList.contains('on'))ensureFrame()});
  let touchStart;
  const control=el=>el.closest('button,a,input,select,label,option,dialog');
  $('display').addEventListener('touchstart',e=>{
    touchStart=e.touches.length===1&&!control(e.target)?e.touches[0]:null;
  },{passive:true});
  $('display').addEventListener('touchend',e=>{
    if(!touchStart||e.touches.length)return;
    const end=e.changedTouches[0],x=end.clientX-touchStart.clientX,y=end.clientY-touchStart.clientY;
    if(Math.abs(x)>45&&Math.abs(x)>Math.abs(y)*1.45)jump(x<0?1:-1);
    touchStart=null;
  },{passive:true});
  $('display').addEventListener('click',e=>{
    if(control(e.target)||window.getSelection()?.toString()||e.detail===0)return;
    const r=$('frame').getBoundingClientRect();
    if(e.clientX>r.right-0.07*r.width)jump(1);
    else if(e.clientX<r.left+.07*r.width)jump(-1);
  });
  function guide(i){
    const n=NOTES[i];
    return `<div class="noteText"><small>발표 원고　·　${n.time}초</small><p>${n.say}</p><div class="cue">${n.cue}</div><h4>${n.ask}</h4><p>${n.answer}</p></div>`;
  }
  function mobile(){
    const host=$('mobileNotes');
    let detail='',choices=[],fn;
    if(current===0){
      choices=['직접 고쳐보기','90초 브리핑','상세 자동 재생'];
      fn=i=>i===2?play():i===1?window.briefing.open(false):go(2);
    }else if(current===1){
      choices=['이전 칩','새 칩'];
      fn=changeRevision;detail=$('ruleBody').textContent;
    }else if(current===2){
      choices=[patched?'기존 코드로 복귀':'클록도 확인하기','지연','미응답','수정 전후 비교'];
      fn=i=>i===0?patch(1-patched):i===3?dialog('review'):pickCheck(i===1?2:4);
      detail=$('testScore').textContent+'　·　'+checkNames[chosenTest]+'<br>'+$('patchInsight').textContent;
    }else if(current===3){
      choices=['RTL','QEMU','SW','RTL 검증'];fn=loopStep;detail=loopSteps[loopIndex][2];
    }else if(current===4){
      choices=['ISP 단독 변경','공유 클록 변경','코드 추적'];fn=i=>i===2?dialog('code'):impactCase(i);
      detail=one(impact?'#sharedTasks>div:last-child p':'#singleTasks>div:last-child p').textContent;
    }else if(current===5){
      choices=[...workChoices,'실제 로그 보기'];fn=i=>i===3?dialog('proof'):showWork(i);
      const active=one('#workResults article:not([hidden])');
      detail=active.querySelector('h3').textContent+'<br>'+active.querySelector('p').textContent+'<br>'+
        (workIndex===0?'3.547초 → 0.503초 · ':'')+active.querySelector('small').textContent;
    }else if(current===6){
      choices=['기존 모델','모델 갱신','SW 수정'];fn=showCase;detail=tests[mode][2];
    }else if(current===9){
      choices=['기본 가정','짧은 대기','재작업 증가'];fn=choosePreset;detail=$('deltaNote').textContent;
    }else if(current===7){
      choices=['실험 기록 열기'];fn=()=>{inspect(7);go(MAIN)};
    }else if(current===MAIN){
      choices=['이전 기록','다음 기록','전체 저장'];
      fn=i=>i===2?saveJSON():inspect((inspectIndex+(i?1:19))%20);
      const t=trials[inspectIndex];
      detail=`${inspectIndex+1}/20　${cases[Math.floor(inspectIndex/5)]}　·　${tc(t.clock)}<br>${t.trace.map(([op,a,q,r],k)=>`${k}　${reg(a)}　${op==='W'?'쓰기 '+q:'QEMU '+q+'　RTL '+r}`).join('<br>')}`;
    }else if(current===MAIN+2){
      detail=list('.sources a').map(a=>a.outerHTML).join('');
    }
    host.innerHTML=`<h3>${current===6?tests[mode][0]:topic(current)}</h3>
      <div class="mobileActions">${choices.map(c=>`<button>${c}</button>`).join('')}</div>
      ${detail?`<div class="live">${detail}</div>`:''}${guide(current)}`;
    Array.from(host.querySelectorAll('button')).forEach((b,i)=>{
      b.addEventListener('click',()=>{pause();fn(i);refreshNotes()});
      const choice=({1:revision,3:loopIndex,4:impact,6:mode,9:presets.findIndex(a=>a.every((v,k)=>v===inputs[k]))})[current];
      if(choice!==undefined)b.setAttribute('aria-pressed',String(i===choice));
    });
  }
  function refreshNotes(){
    updateBuild();mobile();refreshMonitor();ensureFrame();
  }
  function refreshMonitor(){
    if(!monitor||monitor.closed)return;
    const w=monitor.document;
    const main=w.querySelector('main');
    if(!main)return;
    const movie=window.briefing;
    if(movie?.state.active){
      const {lab,choice,slot,running}=movie.state;
      const {title,detail,next}=movie.summary;
      main.innerHTML=`<div class="monitorBar"><span>${lab?'ISP 제어 실험':'90초 브리핑'}</span>
        <b id="remoteStamp">${$('filmTime').textContent}</b></div><h2>${title}</h2>
        <nav><button id="mPrev">← 이전</button><button id="mPlay">${running?'일시 정지':'재생'}</button>
        <button id="mNext">다음 →</button><button id="mExit">본문 복귀</button></nav>
        <div class="noteText"><small>발표 포인트</small><p>${detail}</p>
        <div class="cue">${lab?'두 환경의 응답을 대조합니다. 시작 쓰기 위치와 마지막 읽기 값에 주목해 주세요.':'좌우 키로 장면 이동, Space로 재생과 일시 정지, L로 직접 실험을 열 수 있습니다.'}</div></div>
        <div id="remoteLab"></div><div class="monitorNext">${next}</div>`;
      if(lab){
        for(const [id,index,fn] of [['labVersions',choice,movie.version],['labClocks',slot,movie.change]]){
          const nav=w.createElement('nav');
          Array.from($(id).children).forEach((item,k)=>{
            const b=w.createElement('button');b.textContent=item.textContent;
            b.setAttribute('aria-pressed',String(k===index));b.onclick=()=>fn(k);nav.append(b);
          });
          w.getElementById('remoteLab').append(nav);
        }
      }
      w.getElementById('mPrev').onclick=()=>movie.step(-1);
      w.getElementById('mNext').onclick=()=>movie.step(1);
      w.getElementById('mPlay').onclick=movie.play;
      w.getElementById('mExit').onclick=movie.leave;
      return;
    }
    main.innerHTML=`<div class="monitorBar"><span>${code(current)}　/　${current<MAIN?MAIN:'C'}</span>
      <span>자동 재생 잔여　<b id="remain">${clock(remaining())}</b></span></div>
      <h2>${current===6?tests[mode][0]:topic(current)}</h2>
      <nav><button id="mPrev" ${current===0?'disabled':''}>← 이전</button>
      <button id="mPlay" ${current>=MAIN?'disabled':''}>${playing?'정지':'자동 재생'}</button>
      ${buildHint()?'<button id="mStep">'+buildHint()+' ›</button>':''}
      <button id="mNext" ${current===slides.length-1?'disabled':''}>다음 →</button></nav>
      ${guide(current)}
      <div class="monitorNext">다음　${current===MAIN-1?'본 발표 마무리':current<slides.length-1?topic(current+1):'부록 마무리'}</div>
      <nav><button id="mFilm">90초 브리핑</button><button id="mLab">직접 실험</button></nav>`;
    w.getElementById('mPrev').onclick=()=>jump(-1);
    w.getElementById('mNext').onclick=()=>jump(1);
    w.getElementById('mPlay').onclick=play;
    if(w.getElementById('mStep'))w.getElementById('mStep').onclick=()=>advance();
    w.getElementById('mFilm').onclick=()=>window.briefing.open(false);
    w.getElementById('mLab').onclick=()=>window.briefing.open(true);
  }
  function openMonitor(){
    if(!monitor||monitor.closed){
      monitor=window.open('','_blank','popup,width=715,height=855');
      if(!monitor){
        set('popup','팝업이 차단됐습니다. 이 창에서 원고를 읽을 수 있습니다.');return;
      }
      const d=monitor.document;
      d.documentElement.lang='ko';d.title='발표자 전용 · 모바일 SoC';
      const style=one('style[data-deck]')||one('link[rel="stylesheet"]');
      d.head.append(style.cloneNode(true));
      d.body.className='monitor';d.body.innerHTML='<main></main>';
      d.addEventListener('keydown',e=>{
        if(e.ctrlKey||e.metaKey||e.altKey)return;
        const movie=window.briefing;
        if(movie.state.active){
          const action=({arrowright:()=>movie.step(1),pagedown:()=>movie.step(1),
            arrowleft:()=>movie.step(-1),pageup:()=>movie.step(-1),
            ' ':movie.play,p:movie.play,l:movie.swap,escape:movie.leave})[e.key.toLowerCase()];
          if(action){e.preventDefault();action()}
          return;
        }
        if(['v','l'].includes(e.key.toLowerCase()))movie.open(e.key.toLowerCase()==='l');
        if(e.key==='ArrowRight'){e.preventDefault();jump(1)}
        if(e.key==='ArrowLeft'){e.preventDefault();jump(-1)}
        if(e.key==='PageDown'||e.key===' '){e.preventDefault();advance(1)}
        if(e.key==='PageUp'){e.preventDefault();advance(-1)}
        if(e.key.toLowerCase()==='p')play();
      });
    }
    $('drawer').close();refreshMonitor();monitor.focus();
  }
  window.addEventListener('pagehide',()=>{if(monitor&&!monitor.closed)monitor.close()});
  function codeTour(active){
    const explanations=[
      ['시작 조건을 정하는 두 비트','전원 준비는 01, 클록까지 준비되면 11입니다. 설계 B는 두 비트를 모두 확인한 경우에만 활성 상태로 바뀝니다.'],
      ['조건을 QEMU 장치 모델에 반영합니다','전처리한 예제 RTL에서 상수 하나를 추출합니다. 모델은 레지스터 쓰기 때 이 값을 참조합니다. 상태, 주소와 동작 코드는 예제에 맞춰 별도로 작성했습니다.'],
      ['펌웨어가 대기하고 시작을 요청합니다','설계 B에 맞춘 펌웨어는 FW_MASK에 3을 사용합니다. 준비되지 않으면 최대 6번 읽고 시작 명령을 생략합니다. 예제에서 한 번의 읽기는 고정된 물리 시간을 뜻하지 않습니다.'],
      ['읽기 결과를 RTL에서 다시 얻습니다','재생 파일에는 접근 종류, 주소, 쓰기 값만 보냅니다. 같은 외부 조건에서 RTL의 읽기 결과를 별도로 얻고 QEMU의 기록과 비교합니다.']
    ];
    const host=$('drawerBody');
    host.innerHTML='<div class="tourNav">'+['RTL','QEMU','SW','RTL 검증'].map((title,i)=>
      '<button aria-pressed="'+(active===i)+'">'+(i+1)+'　'+title+'</button>').join('')+
      '</div><h3>'+explanations[active][0]+'</h3><p>'+explanations[active][1]+'</p><div id="snips"></div>'+
      '<div class="codeLegend">발표용 ISP 시작 예제에서 발췌했습니다. 파일명 옆 숫자는 실제 소스 행입니다.</div>';
    list('.tourNav button').forEach((b,i)=>{b.onclick=()=>{codeTour(i);list('.tourNav button')[i].focus()}});
    for(const {name,start,lines} of EXCERPTS[active]){
      const box=document.createElement('article');
      const cap=document.createElement('b');
      cap.textContent=name+'　'+start+'–'+(start+lines.length-1);
      box.append(cap);
      const pre=document.createElement('pre');
      const base=Math.min(...lines.filter(l=>l.trim()).map(l=>l.match(/^ */)[0].length));
      for(const [i,content] of lines.entries()){
        const row=document.createElement('span');
        row.dataset.n=start+i;
        row.textContent=content.slice(base)||' ';
        if(/START_MASK|FW_MASK|s->mask|v if op|if \(!wr\) \$display/.test(content))row.className='lit';
        pre.append(row);
      }
      box.append(pre);$('snips').append(box);
    }
  }
  function dialog(kind){
    const d=$('drawer'),body=$('drawerBody');
    if(d.open&&activeDialog===kind){d.close();return}
    activeDialog=kind;pause();
    d.className=kind;
    set('drawerTitle',({all:'목차',notes:'발표 노트',code:'ISP 시작 조건을 코드로 추적하기',review:'코드 리뷰 예시　·　카메라 시작',proof:'msoc 실행 기록　·　펌웨어부터 Android까지',help:'발표 조작'})[kind]);
    if(kind==='review'){
      review();
    }else if(kind==='proof'){
      body.replaceChildren($('projectExcerpt').content.cloneNode(true));
    }else if(kind==='code'){
      codeTour(0);
    }else if(kind==='all'){
      body.innerHTML=`<p class="menuTitle">본 발표 ${MAIN}장　·　자동 재생 ${clock(total)}　·　부록 ${slides.length-MAIN}장</p>
        <div id="toc">${slides.map((s,i)=>`<button ${i===current?'aria-current="step"':''}><b>${code(i)}</b><span>${topic(i)}</span></button>`).join('')}</div>`;
      list('#toc button').forEach((b,i)=>b.onclick=()=>go(i));
    }else if(kind==='notes'){
      body.innerHTML=`<h3>${code(current)}　${topic(current)}</h3>${guide(current)}
        <button id="popup" class="popup">${icon('open')} 발표자 전용 창 열기</button>`;
      $('popup').onclick=openMonitor;
    }else{
      const shortcuts=[
        ['←　→','이전 장과 다음 장으로 이동'],['Space','시연을 한 단계씩 진행하고 다음 장으로 이동'],['PgUp · PgDn','리모컨으로 시연 단계까지 앞뒤로 이동'],['G','목차에서 장 선택'],
        ['V　L','90초 브리핑 열기 · 조건을 직접 바꿔 보기'],['M','90초 브리핑과 실험에서 효과음 켜기 또는 끄기'],
        ['C','설계 변경부터 RTL 대조까지 실제 예제 코드 보기'],['P',`본 발표 자동 재생 또는 멈춤 · 총 ${clock(total)} · 음성 없음`],['N','발표 노트와 발표자 전용 창'],['A','부록 열기 또는 본문 복귀'],
        ['F','전체 화면 전환'],['1　2　3','7장에서 모델과 SW 조합 변경 · 10장에서 일정 가정 변경'],['Esc','열린 메뉴 닫기 또는 전체 화면 종료']
      ];
      body.innerHTML=`<div class="keys">${shortcuts.map(([k,v])=>`<div><kbd>${k}</kbd>${v}</div>`).join('')}</div>
        <p>화면 양 끝을 누르거나 좌우로 쓸어 넘길 수 있습니다. 8장 결과표에서 원하는 칸을 누르면 접근 기록이 열립니다. 조작하면 자동 재생이 멈춥니다.</p>
        <p>발표자 전용 창은 보조 화면으로 옮긴 다음 본 발표 창만 공유하십시오. 공개 자료 링크는 인터넷 연결이 필요합니다.</p>`;
    }
    if(!d.open)d.showModal();
    body.scrollTop=0;
  }
  $('drawer').setAttribute('aria-labelledby','drawerTitle');
  $('drawer').addEventListener('close',()=>{activeDialog='';ensureFrame()});
  $('drawer').addEventListener('click',e=>{
    if(e.target!==$('drawer'))return;
    const box=e.target.getBoundingClientRect();
    if(e.clientX<box.left||e.clientX>box.right||e.clientY<box.top||e.clientY>box.bottom)e.target.close();
  });
  $('close').onclick=()=>$('drawer').close();
  $('codeProof').onclick=()=>dialog('code');
  $('logProof').onclick=()=>dialog('proof');
  for(const id of ['all','help','notes'])$(id).onclick=()=>dialog(id);
  $('notes').setAttribute('aria-label','발표 노트');
  $('prev').onclick=()=>jump(-1);
  $('next').onclick=()=>jump(1);
  $('drill').onclick=drill;$('play').onclick=play;
  function fullState(){
    const full=!!document.fullscreenElement||document.body.classList.contains('theater');
    document.body.classList.toggle('fullView',full);
    $('full').innerHTML=icon(full?'exit':'full');
    const label=full?'전체 화면 종료':'전체 화면';
    $('full').title=label+'  F';
    $('full').setAttribute('aria-label',label);
    wake();fit();ensureFrame();
  }
  async function full(){
    if(document.fullscreenElement){await document.exitFullscreen();return}
    if(document.body.classList.contains('theater')){document.body.classList.remove('theater');fullState();return}
    try{await document.documentElement.requestFullscreen()}
    catch{document.body.classList.add('theater');fullState()}
  }
  let hideTimer;
  function wake(){
    document.body.classList.remove('quiet');clearTimeout(hideTimer);
    if(document.body.classList.contains('fullView'))hideTimer=setTimeout(()=>{
      if(!$('bar').matches(':hover')&&!$('drawer').open)document.body.classList.add('quiet');
    },2750);
  }
  document.addEventListener('fullscreenchange',fullState);
  document.addEventListener('pointermove',wake);
  document.addEventListener('pointerdown',wake);
  $('full').onclick=full;
  document.addEventListener('keydown',e=>{
    if($('theatre').open||e.altKey||e.ctrlKey||e.metaKey||e.defaultPrevented)return;
    const k=e.key.toLowerCase();
    if(e.target.closest('input,select,textarea'))return;
    if($('drawer').open){
      if(k==='escape')return;
      if(k==='n'||k==='g'||k==='?')dialog(({n:'notes',g:'all','?':'help'})[k]);
      return;
    }
    if(k===' '&&e.target.closest('button,a')&&e.target.matches(':focus-visible'))return;
    const action={
      arrowright:()=>jump(1),pagedown:()=>advance(),' ':()=>advance(),
      arrowleft:()=>jump(-1),pageup:()=>advance(-1),home:()=>go(0),end:()=>go(MAIN-1),
      g:()=>dialog('all'),n:()=>dialog('notes'),c:()=>dialog('code'),'?':()=>dialog('help'),f:full,a:drill,p:play,
      escape:()=>{pause();if(document.body.classList.contains('theater'))full()}
    }[k];
    if(action){e.preventDefault();action();wake();return}
    if(/^[1-4]$/.test(k)){
      const [,choose,labels]=builds()||[], n=+k-1;
      if(!labels?.[n])return;
      pause();choose(n);refreshNotes();
    }
  });
  window.addEventListener('hashchange',()=>go(parsed(),false,false));
  makeMatrix();inspect(7);changeRevision(1);loopStep(0);impactCase(0);showCase(0,false);choosePreset(0);
  fit();go(parsed(),false,false);
  // Expose the recorded experiment to the interactive lab and the presentation controls.
  window.deck={
    go,patch,replayCheck,changeRevision,loopStep,impactCase,showCase,inspect,schedule,choosePreset,calculate,
    slides, total, guide, pause, play, direct,
    get state(){return {current,patched,chosenTest,mode,playing,elapsed,revision,loopIndex,impact,inputs,inspectIndex}},
    ensureFrame,fit,full,refreshMonitor, get notes(){return NOTES},get data(){return ISP},
    stamp(value){
      if(monitor&&!monitor.closed){
        const stamp=monitor.document.getElementById('remoteStamp');
        if(stamp)stamp.textContent=value;
      }
    }
  };
})();
