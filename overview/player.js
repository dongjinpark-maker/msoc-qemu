'use strict';
const $=id=>document.getElementById(id);
const icons={
  play:'<path d="M6 4Q6 2 8 3L21 11Q22 12 21 13L8 21Q6 22 6 20Z" fill="currentColor" stroke="none"/>',
  pause:'<path d="M6 4h4v16H6zM14 4h4v16h-4z" fill="currentColor" stroke="none"/>',
  prev:'<path d="M4 5h3v14H4zM20 5 8 12l12 7Z" fill="currentColor" stroke="none"/>',
  next:'<path d="M17 5h3v14h-3zM4 5l12 7-12 7Z" fill="currentColor" stroke="none"/>',
  layers:'<path d="m2 7 10-5 10 5-10 5zM2 12l10 5 10-5M2 17l10 5 10-5"/>',
  rotate:'<path d="M7 7C-2 9 0 17 12 17c11 0 14-8 4-10M9 14l3 3-3 3M12 3v8"/>',
  list:'<path d="M8 6h13M8 12h13M8 18h13M3 6h.7M3 12h.7M3 18h.7"/>',
  grid:'<path d="M3 3h7v7H3zM14 3h7v7h-7zM3 14h7v7H3zM14 14h7v7h-7z"/>',
  keys:'<rect x="1.5" y="5" width="21" height="14" rx="3"/><path d="M6 9h.1M10 9h.1M14 9h.1M18 9h.1M6 12h.1M10 12h.1M14 12h.1M18 12h.1M8 15.5h8"/>',
  cc:'<rect x="2" y="4.5" width="20" height="15" rx="3"/><path d="M10 10a2.4 2.4 0 0 0-4 2 2.4 2.4 0 0 0 4 2M18 10a2.4 2.4 0 0 0-4 2 2.4 2.4 0 0 0 4 2"/>',
  full:'<path d="M3 9V4h5M16 4h5v5M21 15v5h-5M8 20H3v-5"/>',
  exit:'<path d="M8 4v5H3M16 4v5h5M8 20v-5H3M16 20v-5h5"/>',
  quiz:'<path d="M12 22c6-3 9-8 9-16l-9-4-9 4c0 8 3 13 9 16Z"/><path d="M10 9a2.1 2.1 0 1 1 3 2l-1 1v.4M12 15.5v.1"/>',
  mute:'<path d="M3 9h4l5-4v14l-5-4H3zM16 10l5 5M16 15l5-5"/>',
  sound:'<path d="M3 9h4l5-4v14l-5-4H3zM16 8q4 4 0 8M19 5q7 7 0 14"/>',
  close:'<path d="m6 6 12 12M6 18 18 6"/>',
  replay:'<path d="M4 11a8 8 0 1 1 2 7M4 5v6h6"/>'
};
const icon=name=>'<svg width="21" height="21" viewBox="0 0 24 24" stroke-width="1.9" stroke="currentColor" stroke-linecap="round" stroke-linejoin="round" fill="none" aria-hidden="true">'+icons[name]+'</svg>';
const pad=n=>String(n).padStart(2,'0');
const fmt=t=>pad(Math.floor(t/60))+':'+pad(Math.floor(t%60));
const chapterSeconds=15,total=chapters.length*chapterSeconds;
const shot=i=>'shots/'+pad(i+1)+'.webp';
const reduce=matchMedia('(prefers-reduced-motion: reduce)').matches;
const player=$('player'), modal=$('modal');
const clamp=(v,min,max)=>Math.max(min,Math.min(v,max));
let index=-1, time=0, playing=false, rate=1, cc=true, sound=false, audio, beat=-1;
let gl, yaw=0,pitch=0, dragging, dirty=true, visible=true;
const solved=new Set();

document.querySelectorAll('[data-icon]').forEach(b=>b.insertAdjacentHTML('afterbegin',icon(b.dataset.icon)));
function describe(button,label){
  button.title=label;
  button.setAttribute('aria-label',label);
}
document.querySelectorAll('button[aria-label]').forEach(b=>b.title=b.getAttribute('aria-label'));
$('duration').textContent=fmt(total);
$('count').textContent=chapters.length+'개 챕터';
$('seek').max=total;
const cards=chapters.map((c,i)=>{
  const b=document.createElement('button');
  b.className='card';
  b.innerHTML='<span class="thumb"><img alt="" src="'+shot(i)+'"><small>'+pad(i+1)+'</small><time>'+fmt(i*chapterSeconds)+'</time></span><span><strong>'+c.name+'</strong><em>'+c.summary+'</em></span>';
  b.onclick=()=>{seek(i*chapterSeconds);player.scrollIntoView({block:'nearest',behavior:reduce?'instant':'smooth'})};
  $('cards').append(b);
  $('segments').append(document.createElement('i'));
  return b;
});
$('mode').onclick=()=>{
  const list=$('cards').classList.toggle('list');
  $('mode').innerHTML=list?icon('grid')+'카드 보기':icon('list')+'목록 보기';
};
function link(file){
  return '<a href="../logs/'+file+'" target="_blank" rel="noopener">원본 로그 ↗ '+file+'</a>';
}
const timingButtons=[...$('milestone').children], groupButtons=[...$('bootGroup').children];
let groupIndex=bootSeries.length-1, milestoneIndex=1;
const timingRows=bootSeries[0].map(()=>{
  const row=document.createElement('a');
  row.target='_blank';
  row.rel='noopener';
  row.innerHTML='<span></span><i></i><strong></strong>';
  $('timingRows').append(row);
  return row;
});
function showTimes(group,step){
  groupIndex=group;
  milestoneIndex=step;
  const data=bootSeries[group];
  timingButtons.forEach((b,k)=>b.setAttribute('aria-pressed',String(step===k)));
  groupButtons.forEach((b,k)=>b.setAttribute('aria-pressed',String(group===k)));
  const max=Math.max(...data.map(r=>r[2]));
  timingRows.forEach((row,k)=>{
    const seconds=data[k][step+1];
    row.href='../logs/'+data[k][3];
    row.querySelector('span').textContent=data[k][0]+' ↗';
    row.querySelector('i').style.setProperty('--fraction',seconds/max);
    row.querySelector('strong').textContent=seconds.toFixed(1)+'초';
    row.classList.toggle('eight',bootHighlight.test(data[k][0]));
  });
  const [,ready,home]=data.at(-1);
  const context=bootContext[group];
  $('timingNote').textContent=context+(step
    ? '마지막 실행에서 부팅 완료 신호 뒤 홈 화면이 포커스를 얻기까지 '+(home-ready).toFixed(1)+'초가 더 걸렸습니다.'
    : 'Android가 sys.boot_completed를 1로 바꾼 시점입니다. 이때도 홈 화면은 준비 중일 수 있습니다.');
}
timingButtons.forEach((b,i)=>b.onclick=()=>showTimes(groupIndex,i));
groupButtons.forEach((b,i)=>b.onclick=()=>showTimes(i,milestoneIndex));
showTimes(groupIndex,milestoneIndex);
measurements.forEach(([name,value,info,text,file],i)=>{
  const b=document.createElement('button');
  b.innerHTML='<span>'+name+' ↘</span><strong>'+value+'</strong><small>'+info+'</small>';
  b.onclick=()=>openEvidence(i);
  $('metrics').append(b);
});
function openEvidence(i){
  const [name,value,info,text,file]=measurements[i];
  $('evidence').innerHTML='<div class="prose"><p>'+text+'</p><p>'+link(file)+'</p></div>';
  [...$('metrics').children].forEach((b,k)=>b.setAttribute('aria-pressed',k===i));
}
openEvidence(0);
$('guides').innerHTML=guides.map(([title,html])=>'<details><summary>'+title+'</summary><div class="prose">'+html+'</div></details>').join('');
document.querySelectorAll('nav a').forEach(a=>a.onclick=()=>setPlay(false));
function scrollState(){
  const area=$('guide').getBoundingClientRect().top<innerHeight*.52||scrollY+innerHeight>=document.body.scrollHeight-2?'guide':$('results').getBoundingClientRect().top<innerHeight*.4?'results':'player';
  document.querySelectorAll('nav a').forEach(a=>a.hash==='#'+area?a.setAttribute('aria-current','location'):a.removeAttribute('aria-current'));
}
addEventListener('scroll',scrollState,{passive:true});
scrollState();

// A quiet optional synth cue marks chapter changes. No audio or network dependency.
function chime(pitch=0){
  if(!audio||!sound)return;
  [0,7,12].forEach((note,i)=>{
    const osc=audio.createOscillator(), gain=audio.createGain(), t=audio.currentTime+i*.085;
    osc.frequency.value=260*Math.pow(2,(note+pitch)/12);
    gain.gain.setValueAtTime(.0001,t);gain.gain.exponentialRampToValueAtTime(.042,t+.016);gain.gain.exponentialRampToValueAtTime(.0001,t+.48);
    osc.connect(gain).connect(audio.destination);osc.start(t);osc.stop(t+.5);
  });
}
$('audio').innerHTML=icon('mute');
$('audio').onclick=()=>{
  if(!audio) audio=new AudioContext();
  audio.resume();sound=!sound;
  $('audio').setAttribute('aria-pressed',sound);
  describe($('audio'),sound?'효과음 끄기':'효과음 켜기');
  $('audio').innerHTML=icon(sound?'sound':'mute');chime();
};
function sync(){
  const done=time>=total;
  const symbol=icon(playing?'pause':done?'replay':'play');
  $('start').innerHTML=symbol+(playing?'일시정지':done?'다시 재생':time>0?'이어 재생':'전체 재생');
  $('play').innerHTML=symbol;
  describe($('play'),playing?'일시정지':done?'다시 재생':'재생');
  $('prev').disabled=index===0&&time===0;
  $('next').disabled=index===chapters.length-1;
  $('caption').hidden=!(cc&&time>0&&!done);
  $('steps').hidden=!(time>0&&!done);
  player.classList.toggle('watching',time>0&&!done);
}
function update(t){
  const wasZero=time===0, wasEnd=time===total;
  time=clamp(t,0,total);
  const i=Math.min(Math.floor(time/chapterSeconds),chapters.length-1);
  const c=chapters[i];
  if(index!==i){
    index=i;
    $('chapter').textContent='CHAPTER '+pad(i+1);
    $('category').textContent=c.category;
    $('steps').replaceChildren(...c.steps.map((name,k)=>{
      const b=document.createElement('button');
      b.textContent=name;
      b.onclick=()=>seek(i*chapterSeconds+5*k);
      return b;
    }));
    $('title').innerHTML=c.title;
    $('summary').textContent=c.summary;
    $('poster').src=shot(i);
    player.style.setProperty('--accent',c.color);
    cards.forEach((b,k)=>i===k?b.setAttribute('aria-current','step'):b.removeAttribute('aria-current'));
    if(playing)chime(i);
    sync();
  }
  if(wasEnd!==(time===total)||wasZero!==(time===0))sync();
  const nextBeat=Math.min(Math.floor(time/5),chapters.length*3-1);
  if(beat!==nextBeat){
    beat=nextBeat;
    $('art').classList.toggle('rejected',beat===5);
    [...$('steps').children].forEach((b,k)=>b.setAttribute('aria-pressed',k===beat%3));
    $('caption').firstElementChild.textContent=c.captions[beat%3];
  }
  $('clock').textContent=fmt(time);
  $('seek').value=time;
  $('seek').setAttribute('aria-valuetext',fmt(time)+' '+c.name);
  [...$('segments').children].forEach((part,k)=>part.style.setProperty('--progress',clamp((time/chapterSeconds-k)*100,0,100)+'%'));
  dirty=true;
}
function seek(t){yaw=0;pitch=0;update(t);if(time>=total)setPlay(false)}
let last=0;
function setPlay(state){
  if(state&&time>=total)seek(0);
  playing=state;
  last=performance.now();
  if(playing)chime(index);
  sync();
}
$('play').onclick=$('start').onclick=()=>setPlay(!playing);
$('prev').onclick=()=>seek((index-1)*chapterSeconds);
$('next').onclick=()=>seek((index+1)*chapterSeconds);
$('speed').onclick=()=>{
  rate=({1:1.25,1.25:1.5,1.5:2,2:.75,.75:1})[rate];
  $('speed').textContent=rate+'×';
};
$('cc').onclick=()=>{
  cc=!cc;$('cc').setAttribute('aria-pressed',cc);describe($('cc'),cc?'자막 끄기':'자막 켜기');sync();
};
$('seek').oninput=e=>seek(+e.target.value);
$('track').onpointermove=e=>{
  const r=$('track').getBoundingClientRect(),x=clamp(e.clientX-r.x,0,r.width), t=total*x/r.width;
  const tip=$('preview');tip.hidden=false;
  tip.textContent=fmt(t)+' · '+chapters[Math.min(chapters.length-1,Math.floor(t/chapterSeconds))].name;
  tip.style.left=clamp(x,tip.offsetWidth/2,r.width-tip.offsetWidth/2)+'px';
};
$('track').onpointerleave=()=>$('preview').hidden=true;
function fullState(){
  const full=!!document.fullscreenElement||player.classList.contains('expanded');
  $('full').innerHTML=icon(full?'exit':'full');describe($('full'),full?'전체 화면 종료':'전체 화면');
}
$('full').onclick=async()=>{
  if(document.fullscreenElement)return document.exitFullscreen();
  if(player.requestFullscreen&&!player.classList.contains('expanded')){
    try{await player.requestFullscreen();return}catch{}
  }
  player.classList.toggle('expanded');fullState();
};
document.addEventListener('fullscreenchange',fullState);
function popup(label,title,body){
  setPlay(false);
  $('label').textContent=label;
  $('body').innerHTML='<h2 id="modalTitle">'+title+'</h2>'+body;
  if(!modal.open)modal.showModal();
  modal.scrollTop=0;
}
$('close').onclick=()=>modal.close();
modal.onclick=e=>{
  if(e.target===modal){
    const r=modal.getBoundingClientRect();
    if(e.clientX<r.left||e.clientX>r.right||e.clientY<r.top||e.clientY>r.bottom)modal.close();
  }
};
$('detail').onclick=()=>{
  const c=chapters[index];
  let extra='';
  if(index===1)extra='<h3>이미지 상태별 로그 비교</h3><select id="scenario" aria-label="시험 조건"><option>원본 이미지</option><option>EPBL 한 바이트 변경</option><option>최소 롤백 값 미달</option></select><pre id="trace"></pre>';
  if(index===3)extra='<img src="../logs/shots/s5_p384_home.png" alt="S5 Android 홈 화면 캡처">';
  if(index===4)extra='<pre>4.147775  ffa-core.ko\n4.178849  ffa-module.ko\n4.196906  trusty-core.ko\n4.283212  trusty-ffa.ko\n4.297960  trusty-ipc.ko\n4.356181  trusty-virtio.ko</pre>';
  popup('CHAPTER '+pad(index+1)+' / '+c.category,c.name,'<div class="prose"><pre>'+c.route+'</pre>'+c.notes.map(([head,text])=>'<h3>'+head+'</h3><p>'+text+'</p>').join('')+extra+'<p>'+link(c.source)+'</p></div><button class="outline" id="toQuiz">이 챕터 퀴즈 풀기 →</button>');
  if(index===1){
    const scenario=$('scenario');
    scenario.onchange=()=>$('trace').textContent=[
      'SB: fwbl1: signature OK (ECDSA P-384, key 0/0, rollback count 0)\nSB: epbl: signature OK (ECDSA P-384, key 0/0, rollback count 0)\niROM: Booting BL1\nSB: bl2: signature OK (ECDSA P-384, key 0/0, rollback count 0)\nEPBL: Booting BL2\nBL2: system initialisation at EL1: nothing to do on this machine\nEPBL: BL2 returned by SMC from non-secure EL1\n…\nEPBL: Booting EL3_Monitor\nwelcome to lk',
      'ERROR:   SB: epbl: signature verification failed\nERROR:   Failure in post image load handling of EPBL (-80)',
      'ERROR:   SB: fwbl1: rollback count 0 is below the minimum 1\nERROR:   Failure in pre image load handling of EPBL (-80)'
    ][scenario.selectedIndex];
    scenario.onchange();
  }
  $('toQuiz').onclick=()=>quiz(index);
};
function quiz(i){
  const [q,opts,answer,why,hint]=chapters[i].quiz;
  popup('QUIZ '+pad(i+1)+' / '+pad(chapters.length)+' · '+chapters[i].name,q,
    opts.map((o,k)=>'<button class="answer">'+(k+1)+'. '+o+'</button>').join('')+
    '<p id="feedback" aria-live="polite"></p><button class="solid" hidden id="advance"></button>');
  const choices=[...modal.querySelectorAll('.answer')];
  choices.forEach((b,k)=>b.onclick=()=>{
    if(k!==answer){
      b.classList.add('bad');$('feedback').textContent='다시 생각해 보세요. '+hint;
      return;
    }
    b.classList.add('good');choices.forEach(o=>o.disabled=true);
    chime(7);solved.add(i);$('score').textContent=solved.size+'/'+chapters.length;
    const next=Array.from({length:chapters.length},(_,k)=>(i+k+1)%chapters.length).find(n=>!solved.has(n));
    $('feedback').textContent='정답입니다! '+why;
    $('advance').hidden=false;
    $('advance').textContent=next===undefined?'6개 챕터 완료 ✓':'다음 퀴즈 →';
    $('advance').onclick=()=>next===undefined?modal.close():quiz(next);
    $('advance').focus();
  });
}
$('quiz').onclick=()=>quiz(index);
$('keys').onclick=()=>popup('CONTROLS','키보드 단축키','<div class="prose"><p><kbd>Space</kbd> 또는 <kbd>K</kbd> 재생 및 일시정지</p><p><kbd>←</kbd> <kbd>→</kbd> 5초 이동</p><p><kbd>1</kbd> ~ <kbd>6</kbd> 챕터 이동</p><p><kbd>C</kbd> 자막　<kbd>M</kbd> 효과음　<kbd>F</kbd> 전체 화면</p><p><kbd>Q</kbd> 퀴즈　<kbd>Esc</kbd> 닫기</p></div>');
document.addEventListener('keydown',e=>{
  if(modal.open||e.ctrlKey||e.metaKey||e.altKey)return;
  if(e.key==='Escape'&&player.classList.contains('expanded'))$('full').click();
  if(!visible)return;
  if(e.key===' '&&e.target.closest('button,summary,a'))return;
  if(e.target.tagName==='INPUT'&&e.key.startsWith('Arrow'))return;
  const key=e.key.toLowerCase();
  const target={' ':'play',k:'play',f:'full',m:'audio',c:'cc',q:'quiz'}[key];
  if(target)$(target).click();
  else if(/^[1-6]$/.test(key))seek((Number(key)-1)*chapterSeconds);
  else if(key==='arrowleft'||key==='arrowright')seek(time+(key==='arrowleft'?-5:5));
  else return;
  e.preventDefault();
});
update(0);
function fallback(){
  gl=null;$('view').hidden=true;$('rotate').hidden=true;$('poster').hidden=false;$('art').style.cursor='default';
}
$('view').addEventListener('webglcontextlost',fallback);
$('view').onpointerdown=e=>{
  dragging={x:e.clientX,y:e.clientY,yaw,pitch};$('view').setPointerCapture(e.pointerId);
};
$('view').onpointermove=e=>{
  if(!dragging)return;
  yaw=dragging.yaw-(e.clientX-dragging.x)*.008;
  pitch=clamp(dragging.pitch+(e.clientY-dragging.y)*.005,-.2,.45);
  dirty=true;
};
$('view').onlostpointercapture=()=>dragging=null;
$('reset').onclick=()=>{pitch=yaw=0;dirty=true};
new ResizeObserver(()=>{gl?.resize();dirty=true}).observe($('art'));
new IntersectionObserver(([entry])=>{
  visible=entry.isIntersecting;if(!visible)setPlay(false);
}).observe(player);
document.addEventListener('visibilitychange',()=>{if(document.hidden)setPlay(false)});
let drawn=0;
function frame(now){
  if(playing){
    update(time+Math.max(0,now-last)*.001*rate);
    if(time===total)setPlay(false);
  }
  last=now;
  if(visible&&gl&&(dirty||(!reduce&&!modal.open&&now-drawn>65))){
    gl.draw(index,time-index*chapterSeconds,reduce?0:now/1000,yaw,pitch);
    drawn=now;dirty=false;
  }
  requestAnimationFrame(frame);
}
document.fonts.ready.then(()=>{
  try{
    if(!$('view').getContext('webgl2',{antialias:true,powerPreference:'low-power'}))return fallback();
    gl=bootScene($('view'));gl.draw(index,0,0,0,0);$('poster').hidden=true;
  }catch(err){console.warn(err);fallback()}
});
requestAnimationFrame(frame);
