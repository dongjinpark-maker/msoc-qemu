// The short presentation and the engineering appendix share the same saved runs.
'use strict';
(() => {
  const el=id=>document.getElementById(id);
  const view=el('pitch'), dialog=el('pitchRecord');
  const controls=[...el('pitchNav').children];
  const labels=['즉시','시작 직전','조금 늦게','마지막 확인 때','끝까지 미응답'];
  // Keep the new RTL fixed throughout. First change only the model, then only SW.
  const runs=['AAB','BAB','BBB'].map(key=>ISP.trials.filter(t=>t.model+t.fw+t.rtl===key));
  const missed=runs[0].filter(t=>!t.same).length;
  const pages=[
    ['카메라 시작 시험　/　같은 코드, 같은 다섯 조건',
      '가상 칩은 모두 통과,<br><em>새 설계는 '+missed+'건 거절.</em>',
      '카메라 시작 조건이 바뀌었습니다. 기존 QEMU 결과만 보고 코드를 승인하면, 통합 뒤에야 문제가 드러날 수 있습니다.',
      '통합본을 받기 전에 SW팀이 이 오류를 찾을 수 있을까요?',
      '새 조건만 QEMU에 반영하기 →'],
    ['플랫폼팀이 모델을 갱신　/　SW는 그대로',
      '이제 내 PC에서도<br><em>같은 실패가 납니다.</em>',
      '새 설계는 전원이 켜져도 클록이 준비될 때까지 시작 요청을 받지 않습니다. 이 조건을 QEMU에 옮겼습니다.',
      '이제 SW팀은 통합본이 나오기 전에 클록을 늦춰 가며 직접 코드를 시험할 수 있습니다.',
      '시작 조건 한 줄 고치기 →'],
    ['SW팀이 고친 한 줄　/　같은 조건으로 재시험',
      '클록까지 기다리자<br><em>다섯 건 모두 통과.</em>',
      '네 번은 정상 시작했습니다. 클록이 끝내 오지 않은 한 번은 시작을 포기하고 시간 초과를 알렸습니다.',
      'HW팀은 SW가 남긴 요청 순서로 수정 전후를 RTL에서 다시 확인할 수 있습니다.',
      '우리 제품에서 확인할 것 →'],
    ['RTL → QEMU → SW → RTL 검증',
      '통합 전에<br><em>찾을 수 있었을까요?</em>',
      '카메라 초기화 오류가 있었던 설계 변경 한 건으로 시험합시다. 당시의 RTL과 SW를 쓰고 수정 이력은 가립니다.',
      'AI가 변경과 관련된 함수와 테스트를 제안합니다. SW팀이 실패를 재현하면 HW팀이 RTL로 확인합니다.',
      '처음부터 다시 보기 ↺']
  ];
  let page=0, slot=2;
  const status=value=>({active:'시작',rejected:'거절',timeout:'시간 초과',no_start:'요청 없음'})[value];
  const targets=['display','bar','mobileNotes'];
  const reduced=matchMedia('(prefers-reduced-motion: reduce)');
  const guardText=[
    '기존 SW　전원이 켜지면 시작',
    '기존 SW　전원이 켜지면 시작',
    '수정 SW　전원과 클록이 준비되면 시작'
  ];
  function step(n){
    const previous=page;
    page=Math.max(0,Math.min(n,pages.length-1));
    const [label,title,reason,take,next]=pages[page];
    view.dataset.page=page;
    controls.forEach((b,i)=>b.setAttribute('aria-pressed',String(i===page)));
    el('pitchLabel').textContent=label;
    el('pitchTitle').innerHTML=title;
    el('pitchReason').textContent=reason;
    el('pitchTake').textContent=take;
    el('pitchNext').textContent=next;
    el('pitchPrev').disabled=page===0;
    el('pitchAsk').hidden=page!==3;
    el('pitchTable').hidden=page===3;
    if(page!==3){
      el('pitchGuard').textContent=guardText[page];
      el('modelName').textContent=page?'갱신한 QEMU':'기존 QEMU';
      el('pitchCount').textContent=[missed+'건의 실패를 놓침',missed+'건의 실패를 재현',deck.replayCheck(1).filter(r=>r.pass).length+'개 조건 모두 통과'][page];
      el('pitchRows').replaceChildren(...runs[page].map((t,i)=>{
        const row=document.createElement('button');
        row.className='pitchLine'+(t.same?'':' mismatch');
        const cell=value=>'<b class="'+value+'">'+status(value)+'</b>';
        row.innerHTML='<span>'+labels[i]+'</span>'+cell(t.swResult)+cell(t.rtlResult);
        if(previous!==page&&previous<3){
          const old=runs[previous][i];
          if(old.swResult!==t.swResult)row.children[1].classList.add('changed');
          if(old.rtlResult!==t.rtlResult)row.children[2].classList.add('changed');
        }
        row.style.setProperty('--row',i);
        row.onclick=()=>record(i);
        return row;
      }));
    }
    if(!reduced.matches)el('pitchCopy').animate([{opacity:.3,transform:'translateY(9px)'},{opacity:1,transform:'none'}],{duration:300});
    view.scrollTop=0;
  }
  function record(i){
    slot=i;
    el('prSlot').selectedIndex=i;
    el('prResults').innerHTML=runs.map((group,j)=>{
      const t=group[i], start=t.trace.findIndex(([op,a])=>op==='W'&&a===8);
      const polls=t.trace.filter(([op,a])=>op==='R'&&a===4).length;
      const action=start<0?'시작 생략':'시작 요청';
      return '<div><strong>'+['기존 모델 + 기존 SW','갱신 모델 + 기존 SW','갱신 모델 + 수정 SW'][j]+'</strong>'+
        '<span>전원 켜기 → 상태 확인 '+polls+'회 → '+action+'</span>'+
        '<b class="'+(t.same?'':'off')+'">QEMU '+status(t.swResult)+'　/　RTL '+status(t.rtlResult)+'</b></div>';
    }).join('');
    el('prRaw').textContent=['기존 모델','갱신 모델','수정한 SW'][page]+' 원본 기록 보기 ↗';
    if(!dialog.open)dialog.showModal();
  }
  function visible(on){
    view.hidden=!on;
    targets.forEach(id=>el(id).inert=on);
    document.body.classList.toggle('briefOnly',on);
  }
  function details(n=0){
    if(dialog.open)dialog.close();
    visible(false);
    deck.go(n);
    deck.fit();deck.ensureFrame();
    if(!n)history.replaceState(null,'','#1');
    el('toPitch').focus({preventScroll:true});
  }
  function start(n){
    deck.pause();
    visible(true);
    Silicon.scene(el('pitchDie'),2,.1,.05,1);
    step(n);
  }
  el('toPitch').onclick=()=>{
    history.replaceState(null,'',location.pathname+location.search);
    start(page);
    controls[page].focus({preventScroll:true});
  };
  el('openDetail').onclick=()=>details();
  el('pitchTrace').onclick=()=>record(page===2?4:2);
  el('prClose').onclick=()=>dialog.close();
  el('prRaw').onclick=()=>{
    const trial=runs[page][slot];
    details(7);deck.inspect(ISP.trials.indexOf(trial));deck.go(12);
  };
  el('prSlot').replaceChildren(...labels.map((label,i)=>new Option(label,i)));
  el('prSlot').onchange=e=>record(e.target.selectedIndex);
  controls.forEach((b,i)=>b.onclick=()=>step(i));
  el('pitchNext').onclick=()=>step((page+1)%4);
  el('pitchPrev').onclick=()=>step(page-1);
  document.addEventListener('keydown',e=>{
    if(view.hidden||e.ctrlKey||e.metaKey||e.altKey)return;
    e.stopImmediatePropagation();
    if(dialog.open)return;
    if(e.key===' '&&e.target.closest('button')&&e.target.matches(':focus-visible'))return;
    const key=e.key.toLowerCase();
    if(['arrowright','pagedown',' '].includes(key))step(page+1);
    else if(['arrowleft','pageup'].includes(key))step(page-1);
    else if(key==='home')step(0);
    else if(key==='end')step(3);
    else if(key==='f')deck.full();
    else if(['v','l'].includes(key)){details();briefing.open(key==='l')}
    else if(/^[1234]$/.test(key))step(+key-1);
    else return;
    e.preventDefault();
  },true);
  if(!location.hash)start(0);
})();
