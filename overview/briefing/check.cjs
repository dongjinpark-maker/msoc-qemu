// Offline functional checks. Set PLAYWRIGHT_MODULE and CHROMIUM_PATH if needed.
'use strict';
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const {pathToFileURL}=require('node:url');
const root=path.resolve(__dirname,'../..');
const source=path.join(__dirname,'index.html');
const packed=path.join(root,'build/briefing/Mobile-SoC.html');
const original=JSON.parse(fs.readFileSync(path.join(__dirname,'experiment/observed.json'),'utf8'));
async function verify(b){
  const p=await b.newPage({viewport:{width:1366,height:768}});
  const errors=[];
  p.setDefaultTimeout(5500);
  p.on('pageerror',e=>errors.push(e.stack));
  p.on('requestfailed',r=>errors.push('failed '+r.url().slice(0,100)));
  p.on('request',r=>{if(/^https?:/i.test(r.url()))errors.push('unexpected remote request')});
  await p.context().setOffline(true);
  const load=async file=>{
    await p.goto(pathToFileURL(file).href);
    await p.evaluate(()=>document.fonts.ready);
    assert.deepEqual(await p.evaluate(()=>deck.data),original);
    assert.ok(await p.evaluate(()=>document.fonts.check('700 40px Deck','가나다')));
    assert.equal(await p.evaluate(()=>document.images[0].naturalWidth),720);
  };
  const key=k=>p.keyboard.press(k);
  const state=()=>p.evaluate(()=>deck.state);
  const film=()=>p.evaluate(()=>briefing.state);
  const click=selector=>p.locator(selector).click();
  await load(packed);
  assert.deepEqual(await p.evaluate(()=>[deck.slides.length,deck.notes.length,deck.total]),[15,15,383]);
  assert.equal((await state()).current,0);
  assert.equal(await p.locator('#pitchRows .mismatch').count(),3);
  await click('#pitchNext');assert.equal(await p.locator('#pitchRows .rejected').count(),6);
  await key('ArrowRight');
  assert.match(await p.locator('#pitchCount').innerText(),/5개 조건/);
  await click('#pitchTrace');
  assert.match(await p.locator('#prResults').innerText(),/시작 생략/);
  await p.selectOption('#prSlot','2');
  await click('#prRaw');assert.equal((await state()).inspectIndex,17);
  await click('#toPitch');await key('End');
  assert.ok(await p.locator('#pitchAsk').isVisible());
  await click('#pitchNext');
  await click('#openDetail');
  await click('#tryFix');assert.equal((await state()).current,2);
  assert.equal(await p.locator('#testScore').innerText(),'2 / 5 통과');
  assert.deepEqual(await p.evaluate(()=>deck.replayCheck(0).map(x=>x.pass)),[true,true,false,false,false]);
  await click('#applyFix');
  assert.equal(await p.locator('#testScore').innerText(),'5 / 5 통과');
  await click('#testList button:last-child');
  assert.match(await p.locator('#patchInsight').innerText(),/여섯 번/);
  await click('#patchProof');
  assert.match(await p.locator('#drawerBody').innerText(),/시작 생략/);
  await click('#seeTrace');assert.equal((await state()).inspectIndex,19);
  await click('#drill');assert.equal((await state()).current,2);
  assert.equal((await state()).patched,1);
  await click('#applyFix');assert.equal((await state()).patched,0);
  await key('Home');
  await key('PageDown');assert.equal((await state()).revision,0);
  await key('PageDown');assert.equal((await state()).revision,1);
  await key('PageUp');assert.equal((await state()).revision,0);
  await key('g');await p.locator('#toc button').nth(3).click();
  assert.equal((await state()).current,3);
  for(let i=1;i<=3;i++){await key('PageDown');assert.equal((await state()).loopIndex,i)}
  await key('ArrowRight');await key('2');assert.equal((await state()).impact,1);
  await click('#codeProof');
  for(let i=0;i<4;i++){
    await p.locator('.tourNav button').nth(i).click();
    assert.ok(await p.locator('#snips .lit').count()>0);
  }
  await key('Escape');await key('n');
  const popupPromise=p.waitForEvent('popup');await click('#popup');const popup=await popupPromise;
  popup.on('pageerror',e=>errors.push(e.stack));
  await popup.keyboard.press('ArrowRight');assert.equal((await state()).current,5);
  await popup.click('#mFilm');assert.ok((await film()).active);
  await popup.keyboard.press('ArrowRight');assert.equal((await film()).running,false);
  await popup.keyboard.press('l');assert.ok((await film()).lab);
  await popup.locator('#remoteLab nav:first-child button').last().click();
  await popup.locator('#remoteLab nav:last-child button').last().click();
  assert.equal((await film()).slot,4);assert.equal((await film()).choice,2);
  await popup.click('#mExit');assert.ok(!(await film()).active);
  await popup.close();
  const activeWork=p.locator('#workResults article:visible');
  assert.match(await activeWork.innerText(),/0\.503초/);
  await click('#workModes button:nth-child(2)');assert.match(await activeWork.innerText(),/41 → 42/);
  await key('3');assert.match(await activeWork.innerText(),/50회/);
  await click('#logProof');assert.equal(await p.locator('.proofLogs pre').count(),5);
  await key('Escape');await key('ArrowRight');assert.equal((await state()).current,6);
  for(let n=0;n<3;n++){
    await key(String(n+1));
    assert.equal((await state()).mode,n);
    const result=await p.locator('#wave svg .tick:last-child text').allTextContents();
    assert.deepEqual(result.map(v=>v[0]),[['1','0'],['0','0'],['1','1']][n]);
  }
  await key('l');assert.equal((await film()).choice,2);
  await click('#labClocks button:last-child');await p.evaluate(()=>briefing.seek(50));
  await click('#labInspect');
  assert.equal(await p.locator('#rawRows button').count(),7);
  assert.ok(!(await p.locator('#rawRows').innerText()).includes('START'));
  assert.ok((await p.locator('#rawTitle').innerText()).includes('시작하지'));
  await p.locator('#rawRows button').nth(3).click();
  assert.equal((await film()).running,false);assert.ok((await p.locator('#filmTime').textContent()).includes('3 / 6'));
  await click('#filmBack');assert.ok((await p.locator('#filmTime').textContent()).includes('2 / 6'));
  await click('#filmForward');
  await key('m');assert.equal(await p.locator('#sound').getAttribute('aria-pressed'),'true');await key('m');
  // Verify every trial exposed in the lab, including a SW timeout without START.
  const matrix=await p.evaluate(()=>{
    const result=[];
    for(let m=0;m<3;m++)for(let c=0;c<5;c++){
      briefing.version(m);briefing.change(c);briefing.seek(99);
      document.getElementById('labInspect').click();
      result.push([...document.querySelectorAll('#rawRows button')].map(el=>
        [...el.children].map(k=>k.textContent)));
      document.getElementById('returnLab').click();
    }
    return result;
  });
  for(const [i,entries] of matrix.entries()){
    const t=original.trials[i+5];
    assert.equal(entries.length,t.trace.length);
    entries.forEach((arr,j)=>{
      const [op,a,q,r]=t.trace[j];
      assert.deepEqual(arr.slice(2),op==='W'?[String(q),'–','–']:['–',String(q),String(r)]);
      assert.ok(arr[1].endsWith(a.toString(16).toUpperCase().padStart(2,'0')));
    });
  }
  await key('Escape');assert.ok(!(await film()).active);
  await key('ArrowRight');assert.equal((await state()).current,7);
  await p.locator('#matrix button').nth(7).click();
  assert.equal((await state()).inspectIndex,7);
  assert.equal(await p.locator('#traceTable .mis').count(),1);
  const download=p.waitForEvent('download');
  await click('#saveData');const json=await download;
  assert.deepEqual(JSON.parse(fs.readFileSync(await json.path(),'utf8')),original);
  await click('#drill');assert.equal((await state()).current,7);
  await key('ArrowRight');await key('ArrowRight');
  assert.equal(await p.locator('#earlyStart').innerText(),'8일 먼저');
  for(const [k,txt] of [['1','5일 단축'],['2','2일 지연'],['3','1일 지연']]){
    await key(k);assert.equal(await p.locator('#delta').innerText(),txt);
  }
  assert.ok(await p.evaluate(()=>{
    for(let w=0;w<=18;w++)for(let p=1;p<=10;p++)for(let f=0;f<=10;f++){
      const a=deck.calculate([w,p,f]);
      if(a.savings!==Math.min(w-p,6)-f||a.base-a.parallel!==a.savings)return false;
    }
    deck.schedule([8,2,6]);return document.querySelector('#delta').textContent==='차이 없음';
  }));
  await key('f');
  await p.waitForFunction(()=>document.body.classList.contains('fullView'));
  await key('f');
  await p.waitForFunction(()=>!document.body.classList.contains('fullView'));
  await key('Home');
  await click('[data-film]');await key('Space');assert.equal((await film()).running,false);
  for(const t of [1,7,13,19,27,33,36,41,45,48,52,58,61,68,74,79,82,89,90]){
    await p.evaluate(t=>briefing.seek(t),t);
    assert.ok((await p.locator('#storyCanvas').getAttribute('aria-label')).length>10);
  }
  const gl=(await film()).webgl;
  await click('#filmPatch');assert.equal((await state()).current,2);
  assert.equal((await film()).active,false);
  await key('v');await p.evaluate(()=>{briefing.freeze();briefing.seek(90)});
  await click('#endLab');assert.equal((await film()).lab,true);
  await click('#filmClose');
  await p.emulateMedia({reducedMotion:'reduce'});
  for(const [width,height] of [[320,640],[390,844],[844,390],[1024,768],[1366,768],[1920,1080]]){
    await p.setViewportSize({width,height});await p.waitForTimeout(70);
    const bad=await p.evaluate(()=>{
      const conflicts=[];
      deck.slides.forEach((s,i)=>{
        deck.go(i);
        const f=s.getBoundingClientRect(),limit=document.querySelector('#display').getBoundingClientRect();
        if(f.width>limit.width+1||f.height>limit.height+1)conflicts.push(['frame',i]);
        if(document.querySelector('.transport').scrollWidth>innerWidth+2)conflicts.push(['controls',i]);
        const h=s.querySelector('header h2');
        if(h&&h.offsetHeight>76)conflicts.push(['title',i]);
        const top=s.querySelector('.baseline')?.offsetTop;
        if(top)for(const el of s.querySelectorAll('.patchDesk,.aiTasks p,.boundaries p,.changeText p,.demoInfo,.matrixTake,.verdict,.pilotBudget,.scheduleResult,.inspect,.criteria,.sources,.expMeta,.platform,.mapFoot')){
          if(el.offsetHeight&&el.getBoundingClientRect().bottom>f.top+top*f.height/900+1)conflicts.push(['overlap',i,el.innerText.slice(0,18)]);
        }
      });
      deck.go(0);return conflicts;
    });
    assert.deepEqual(bad,[],width+'x'+height+' '+JSON.stringify(bad));
    if(width===390){
      await key('l');await click('#smallSlots button:last-child');await click('#smallVariants button:last-child');
      assert.equal((await film()).slot,4);assert.equal((await film()).choice,2);
      await click('#smallInspect');assert.equal(await p.locator('#rawRows button').count(),7);
      await key('Escape');await key('Escape');
    }
  }
  await p.addInitScript(()=>{
    const get=HTMLCanvasElement.prototype.getContext;
    HTMLCanvasElement.prototype.getContext=function(type,...args){
      return type.startsWith('webgl')?null:get.apply(this,[type,...args]);
    };
  });
  await load(source);
  await key('v');assert.equal((await film()).webgl,false);
  await p.evaluate(()=>{briefing.freeze();briefing.seek(45)});
  assert.ok((await p.locator('#storyCanvas').getAttribute('aria-label')).includes('실패'));
  await key('Escape');assert.deepEqual(errors,[]);
  console.log('PASS  offline source + bundle, 15 sections, case records, 2,090 schedules, keyboard, notes, 6 viewports, WebGL='+gl+' and fallback');
}
module.exports=verify;
if(require.main===module)(async()=>{
  const {chromium}=require(process.env.PLAYWRIGHT_MODULE||'playwright-core');
  const b=await chromium.launch({executablePath:process.env.CHROMIUM_PATH||undefined});
  try{await verify(b)}finally{await b.close()}
})().catch(e=>{console.error(e);process.exit(1)});

