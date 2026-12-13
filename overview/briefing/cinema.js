/*
 * Ninety-second, scrubbable briefing. All timelines are pure functions of time.
 * Lab selections load captured trials. No network, HDL simulation or fabricated
 * intermediate register reads are used by the browser.
 */
'use strict';
(() => {
  const $=id=>document.getElementById(id);
  const modal=$('theatre'), surface=$('storyCanvas'), g=surface.getContext('2d');
  const reduced=matchMedia('(prefers-reduced-motion: reduce)');
  const palette={text:'#f6f8ff',mint:'#77ffe0',violet:'#c0b2ff',orange:'#ffa486',mute:'#beccde',sub:'#93a9c1',gold:'#ffcf91'};
  const {text:ivory,mint,violet,orange,mute,sub,gold}=palette;
  const TAU=Math.PI*2;
  const clamp=(x,lo=0,hi=1)=>Math.max(lo,Math.min(x,hi));
  const ramp=(t,a,b)=>clamp((t-a)/(b-a));
  const smooth=x=>x*x*(3-2*x);
  const ease=x=>1-Math.pow(1-clamp(x),3);
  const on=(t,a,b)=>ease(ramp(t,a,b));
  const lerp=(a,b,x)=>a+(b-a)*x;
  const int2=n=>String(n).padStart(2,'0');
  const mm=t=>Math.floor(t/60)+':'+int2(Math.floor(t%60));
  const slots=ISP.trials.slice(0,5).map(t=>t.clock);
  const variants=['기존 모델','모델 갱신','SW 수정'];
  const names=['POWER','STATUS','START','ACTIVE'];
  const stim=s=>s===99?'미응답':'순번 '+s;
  const trial=(m,c)=>ISP.trials[(m+1)*5+c];
  const walkthrough=[[1,0],[1,2],[2,2]];
  const scenes=[
    [0,'“카메라가 가끔 안 켜져요”','내 PC에서는 늘 성공합니다. 다시 실패할 때까지 기다리지 않고 같은 문제를 만들 수 있을까요?'],
    [9,'전원이 들어와도 조금 더 기다려야 합니다','새 카메라 회로는 전원과 클록이 모두 준비돼야 동작합니다. 기존 코드는 전원만 확인합니다.'],
    [21,'열흘 뒤에 받을 환경을 기다리는 동안','전체 통합에 10일, 가상 칩 준비에 2일이 걸린다고 가정하면 개발자는 8일 먼저 코드를 돌릴 수 있습니다.'],
    [34,'평소처럼 돌리면 성공합니다','클록이 바로 준비되면 전원만 확인한 코드도 동작합니다. 이 조건만 시험하면 버그를 놓칩니다.'],
    [42,'클록을 조금 늦추자 실패합니다','코드는 그대로입니다. 준비되기 전에 시작을 요청하는 순간이 보입니다. 이 조건을 테스트로 남깁니다.'],
    [50,'시작 조건 한 줄을 고칩니다','아까 실패한 조건에서 다시 실행합니다. 클록까지 확인한 코드는 네 번 상태를 읽고 나서 시작합니다.'],
    [59,'수정 코드와 테스트를 같이 올립니다','클록 준비 시점을 바꾼 다섯 조건을 다시 봅니다. 네 번은 시작했고 한 번은 시작 요청 없이 대기를 끝냈습니다.'],
    [70,'다음 변경 때도 같은 시험을 돌립니다','드라이버 개발자는 테스트를 재사용합니다. HW팀은 실패 기록의 요청을 설계 코드에 넣고 응답을 대조합니다.'],
    [80,'실제 변경 한 건부터 확인합시다','먼저 한 건을 재현하고 통과하면 6주간 10건으로 늘립니다. 제안한 세 기준을 모두 충족하면 다음 IP로 확대합니다.']
  ];
  const chapter=t=>scenes.reduce((a,s,i)=>t>=s[0]?i:a,0);
  let lab=false, choice=0, slot=2, playhead=0, bookmark=0, duration=90, running=false;
  let handle=0,began=0,lastFrame=-500,hoverX=0,hoverY=0,preview=null,key='',active=false;
  let firstOpen=true,processing=false;
  const board=Silicon.die();
  const cache={};
  // Opt-in sonification. Equal results resolve to an open fifth, a divergent
  // read is two close notes, and a bounded timeout fades down.
  let sound=null,bus=null,soundEnabled=false,previous=-1;
  function ping(hz,length=.16,delay=0,level=.44){
    if(!soundEnabled||!sound||sound.state!=='running')return;
    const osc=sound.createOscillator(),gain=sound.createGain(),time=sound.currentTime+delay;
    osc.type='sine';osc.frequency.setValueAtTime(hz,time);
    gain.gain.setValueAtTime(0,time);gain.gain.linearRampToValueAtTime(level,time+.015);
    gain.gain.exponentialRampToValueAtTime(.0001,time+length);
    osc.connect(gain);gain.connect(bus);osc.start(time);osc.stop(time+length+.05);
  }
  function chord(tones){tones.forEach((f,j)=>ping(f,.85,.095*j,.58))}
  async function toggleSound(){
    try{
      if(!sound){
        sound=new (window.AudioContext||window.webkitAudioContext)();
        bus=sound.createGain();bus.gain.value=.105;bus.connect(sound.destination);
      }
      await sound.resume();soundEnabled=!soundEnabled;
      bus.gain.setTargetAtTime(soundEnabled?.105:0,sound.currentTime,.012);
      const label=soundEnabled?'효과음 끄기':'효과음 켜기';
      $('sound').setAttribute('aria-pressed',String(soundEnabled));
      $('sound').setAttribute('aria-label',label);$('sound').title=label+'  M';
      if(soundEnabled)chord([293.66,440]);
    }catch{$('sound').disabled=true;$('sound').title='브라우저가 효과음을 지원하지 않습니다'}
  }
  function playEvents(time,idx){
    if(!running||!soundEnabled||previous<0||time<previous||time-previous>.6){previous=time;return}
    if(lab||(idx>=3&&idx<=5)){
      const tr=lab?trial(choice,slot):trial(...walkthrough[idx-3]);
      const n=tr.trace.length,start=lab?0:scenes[idx][0],length=lab?duration:scenes[idx+1][0]-start;
      const a=progressAt(previous-start,n,length),b=progressAt(time-start,n,length);
      if(a<n-.1&&b>=n-.1){
        chord(!tr.same?[392,415.3]:tr.swResult==='active'?[293.66,440,587.33]:
          tr.swResult==='timeout'?[330,246,196]:[246,196]);
      }else if(Math.floor(a+.8)!==Math.floor(b+.8)&&b<n-.1)ping(tr.trace[Math.floor(b)][0]==='W'?440:659,.18,0,.27);
    }else if(!lab){
      for(const [when,hz] of [[.18,147],[2.32,392],[2.92,415.3],[9.15,196],[12.65,294],[14.25,440],[21.3,147],[25.4,294],[27.1,440],[29.3,587],[59.4,196],[61.2,294],[63.1,440],[70.3,147],[72,294],[74.1,440],[76.8,587],[81,196],[82.7,294],[83.8,392],[86.4,587]]){
        if(previous<when&&time>=when)ping(hz,1.18,0,.62);
      }
    }
    previous=time;
  }
  function drawing(id,w,h){
    if(!cache[id]){
      const c=document.createElement('canvas');c.width=w;c.height=h;c.id=id;cache[id]=c;
    }
    return cache[id];
  }
  function withOpacity(alpha,fn){
    if(alpha<=0)return;
    g.save();g.globalAlpha*=clamp(alpha);fn();g.restore();
  }
  function font(sz,weight,mono=false){
    return weight+' '+sz+'px '+(mono?'"SFMono-Regular",Consolas,"DejaVu Sans Mono",monospace':'Deck,"Malgun Gothic",sans-serif');
  }
  function text(str,x,y,size=24,color=ivory,weight=620,align='left',tracking=-.028,mono=false){
    g.font=font(size,weight,mono);g.textAlign=align;g.textBaseline='middle';
    g.letterSpacing=(size*tracking)+'px';g.fillStyle=color;g.fillText(str,x,y);
  }
  function mono(str,x,y,size=23,color=ivory,align='left'){
    text(str,x,y,size,color,550,align,0,true);
  }
  function line(points,color,width=2){
    g.strokeStyle=color;g.lineWidth=width;g.lineCap='round';g.lineJoin='round';
    g.beginPath();points.forEach(([x,y])=>g.lineTo(x,y));g.stroke();
  }
  function box(x,y,w,h,color,r=0,stroke=null,width=1){
    g.beginPath();g.roundRect(x,y,w,h,r);
    if(color){g.fillStyle=color;g.fill()}
    if(stroke){g.lineWidth=width;g.strokeStyle=stroke;g.stroke()}
  }
  function dot(x,y,r,color){
    g.beginPath();g.arc(x,y,r,0,TAU);g.fillStyle=color;g.fill();
  }
  function glow(x,y,w,h,color,alpha=1){
    g.save();g.translate(x,y);g.scale(w,h);g.globalCompositeOperation='lighter';
    g.globalAlpha*=alpha;
    const ctx=g.createRadialGradient(0,0,0,0,0,1);
    ctx.addColorStop(0,color);ctx.addColorStop(.25,color+'74');ctx.addColorStop(1,color+'00');
    g.fillStyle=ctx;g.fillRect(-1,-1,2,2);g.restore();
  }
  function ray(x,y,color,k=1){
    glow(x,y,58*k,22*k,color,.6);glow(x,y,42*k,3*k,color,.9);
    dot(x,y,4*k,'#ffffff');
  }
  function trace(nodes,t,color,width=2){
    const lengths=[],dist=nodes.slice(1).reduce((a,p,i)=>{
      lengths[i]=Math.hypot(p[0]-nodes[i][0],p[1]-nodes[i][1]);return a+lengths[i];
    },0);
    line(nodes,color+'44',width);
    if(t<=0)return;
    let left=dist*clamp(t);
    const drawn=[nodes[0]];
    for(let i=0;i<lengths.length;i++){
      const a=nodes[i],b=nodes[i+1],d=lengths[i];
      if(left>=d){drawn.push(b);left-=d;continue}
      drawn.push([lerp(a[0],b[0],left/d),lerp(a[1],b[1],left/d)]);break;
    }
    line(drawn,color,width);const [x,y]=drawn.at(-1);
    if(t<1)ray(x,y,color,1.07);
  }
  function badge(label,x,y,color=mint,size=21){
    g.font=font(size,680);g.letterSpacing='0px';
    const w=g.measureText(label).width+35;
    box(x,y-21,w,42,color+'13',9,color+'60',1.3);
    text(label,x+w/2,y+1,size,color,665,'center',-.018);
    return w;
  }
  function move(t,start,x,y,fn){
    const v=on(t,start,start+(reduced.matches?.08:.66));
    withOpacity(v,()=>{g.translate(x,y+(1-v)*24);fn()});
  }
  function header(position,title,t,subline=''){
    const num=position+1;
    mono(lab?'ISP LAB':'MOBILE SoC',79,58,21,mint);
    line([[225,58],[271,58]],'#537585',1.5);
    text(lab?'예제 RTL  ·  실행 기록 탐색':(['카메라 드라이버 개발 사례','새 칩의 변경 사항','내 PC에서 시험하기','기존 코드　/　예제 기록','실패 재현　/　예제 기록','수정한 코드　/　예제 기록','코드 리뷰　/　예제 기록','HW와 SW의 협업','의사결정 요청'][position]),295,58,22,mute,620);
    if(!lab)mono(int2(num)+'  /  09',1521,58,19,sub,'right');
    else text('AArch64 펌웨어  ·  QEMU  +  RTL 별도 재생',1521,58,21,sub,600,'right');
    move(t,-.2,78,139,()=>text(title,0,0,65,ivory,772,'left',-.053));
    if(subline)move(t,.1,81,214,()=>text(subline,0,0,29,mute,520));
  }
  function caption(head,detail,color=mint,limit=false){
    line([[80,779],[1520,779]],'#66839866',1.5);
    text(head,82,832,27,color,715);
    g.font=font(27,715);g.letterSpacing='-.75px';
    const x=83+g.measureText(head).width+37;
    text(detail,x,832,limit?23:25,'#d1dcea',530);
  }

  // A small custom WebGL shader moves a perspective circuit surface behind the
  // story. The same timeline and foreground work when WebGL is unavailable.
  function makeFloor(){
    const plane=$('etch');
    let gl;
    try{gl=plane.getContext('webgl2',{alpha:false,antialias:false,powerPreference:'low-power'})}catch{return null}
    if(!gl)return null;
    const vert=`#version 300 es
    out vec2 uv;
    void main(){
      vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2);
      uv=p;gl_Position=vec4(2.*p-1.,0.,1.);
    }`;
    const frag=`#version 300 es
    precision highp float;
    precision highp sampler2D;
    uniform sampler2D tex;
    uniform vec4 cam;
    in vec2 uv;
    out vec4 rgb;
    float lineMask(float x, float width){ return 1.0-smoothstep(0.,width,abs(x)); }
    void main(){
      float t=cam.x;
      vec2 d=uv-vec2(.5,.44);
      vec2 a=vec2((d.x+cam.z*.05)*1.85, d.y-cam.w*.04);
      float z=1./max(.4,1.-a.y*.92);
      vec2 p=mat2(.86,.5,-.5,.86)*a*z*.57+vec2(.033*t,.012*t);
      vec3 mat=texture(tex,p).rgb;
      float edge=smoothstep(.23,.86,length(a));
      float m=.12+.22*edge;
      float w=fract(p.y*33.)-.5;
      float x=fract(p.x*22.)-.5;
      float g=lineMask(w,.019)+lineMask(x,.012);
      float spot=pow(max(0.,cos(6.283*(p.x*4.-t*.33+floor(p.y*33.)*.22))),50.);
      vec3 light=mix(vec3(.27,.96,.85),vec3(.55,.39,1.),.5+.48*sin(uv.x*7.+t*.36));
      vec3 col=vec3(.019,.039,.066)+vec3(.04,.074,.129)*exp(-2.8*dot(a,a));
      col+=cam.y*(m*mat*mat+light*g*(.055+.72*spot)*(.1+edge));
      col*=1.-.38*dot(d,d);
      rgb=vec4(col,1.);
    }`;
    const program=gl.createProgram();
    for(const [kind,code] of [[gl.VERTEX_SHADER,vert],[gl.FRAGMENT_SHADER,frag]]){
      const shader=gl.createShader(kind);gl.shaderSource(shader,code);gl.compileShader(shader);
      if(!gl.getShaderParameter(shader,gl.COMPILE_STATUS))return null;
      gl.attachShader(program,shader);
    }
    gl.linkProgram(program);if(!gl.getProgramParameter(program,gl.LINK_STATUS))return null;
    gl.useProgram(program);
    gl.bindTexture(gl.TEXTURE_2D,gl.createTexture());
    gl.texImage2D(gl.TEXTURE_2D,0,gl.RGBA,gl.RGBA,gl.UNSIGNED_BYTE,board);
    gl.generateMipmap(gl.TEXTURE_2D);
    const param=gl.getUniformLocation(program,'cam');
    plane.addEventListener('webglcontextlost',()=>{plane.hidden=true;preview=null});
    // A software renderer can still animate the 2D layers at a comfortable rate.
    const ext=gl.getExtension('WEBGL_debug_renderer_info');
    const renderer=ext?gl.getParameter(ext.UNMASKED_RENDERER_WEBGL):'';
    const soft=/swiftshader|llvmpipe|software/i.test(renderer);
    if(soft){plane.width=640;plane.height=360}
    let last=-2;
    return (t,k)=>{
      if(soft&&Math.abs(t-last)<.13)return;
      gl.viewport(0,0,plane.width,plane.height);
      gl.uniform4f(param,t,k,hoverX,hoverY);gl.drawArrays(gl.TRIANGLES,0,3);last=t;
    };
  }

  function backdrop(t){
    if(preview){preview(reduced.matches?1:t,.63);return}
    withOpacity(.058,()=>{
      g.translate(765,520);
      g.transform(1,.49,-.93,.53,0,0);
      g.drawImage(board,-1080+(t%90)*.7,-1080,2160,2160);
    });
  }
  function chip(x,y,w,t,lift=1,assembled=false){
    const c=assembled?drawing('closeArt',1114,1054):drawing('package',1248,1080);
    Silicon.scene(c,reduced.matches?1.6:t,hoverX*.4,hoverY*.4,lift);
    const h=w*(assembled?958/1013:900/1040);
    g.drawImage(c,x-w/2,y-h/2,w,h);
  }
  function opening(t){
    const v=on(t,0,1.5);
    header(0,'“카메라가 가끔 안 켜져요”',t);
    move(t,.7,82,214,()=>text('카메라 드라이버를 맡았습니다. 그런데 내 PC에서는 몇 번을 돌려도 잘 됩니다.',0,0,29,mute,540));
    const u=reduced.matches?0:Math.sin(t*.45);
    glow(803,505,415,312,'#3e65cc',.28);
    const y=493;
    chip(796,446,501+v*59+7*u,t*.67,v);
    badge('같은 코드',733,728,ivory,23);
    const answers=[['내가 돌리면','성공',mint],['가끔은','실패',orange]];
    for(let i=0;i<2;i++){
      const sign=i?1:-1,x=800+sign*510,[name,result,color]=answers[i];
      const pulse=ramp(t,1.05+i*.6,2.32+i*.6);
      trace([[800+sign*204,y+40],[800+sign*278,y+40],[800+sign*318,y],[800+sign*359,y]],pulse,color,3);
      move(t,.32+.24*i,x,358,()=>text(name,0,0,32,'#c8d7e7',660,'center'));
      if(pulse<1)withOpacity(.75,()=>text('···',x,y,80,sub,680,'center'));
      const arrival=2.32+i*.6;
      move(t,arrival,x,486,()=>{
        glow(0,0,202,148,color,.16);
        text(result,0,0,116,color,790,'center',-.074);
        
      });
    }
    withOpacity(on(t,3.4,4.1),()=>caption('내가 원하는 것', '원할 때마다 같은 버그를 재현하고, 내가 고친 코드로 한 번 더 돌려보는 겁니다.',mint));
  }

  function dieZoom(t){
    const active=on(t,3.2,4.3);
    header(1,'전원이 들어와도 조금 더 기다려야 합니다',t);
    const scale=reduced.matches?1:1+.18*smooth(ramp(t,0,11));
    const x=80,y=235,w=755,h=464;
    g.save();g.beginPath();g.roundRect(x,y,w,h,15);g.clip();
    g.translate(x+w*.5,y+h*.62);g.scale(scale,scale);g.translate(-w*.5,-h*.62);
    g.drawImage(board,0,0,w,h);box(0,0,w,h,'#030d1bd5');
    const pins={};
    for(const [name,l,top,ww,hh] of Silicon.units){
      const u=l*w/100,v=top*h/100,p=ww*w/100,q=hh*h/100;
      const cx=u+p/2,cy=v+q/2;pins[name]=[cx,cy];
      const focus=name==='ISP'||name==='PMU'||name==='CMU'&&active>0;
      const color=name==='CMU'?violet:mint;
      if(focus){
        g.save();g.beginPath();g.rect(u+1.5,v+1.5,p-3,q-3);g.clip();g.drawImage(board,0,0,w,h);
        box(u,v,p,q,name==='CMU'?'#49248197':'#055453ac');
        glow(cx,cy,p*.7,q*.78,color,.2);g.restore();
      }
      box(u+.5,v+.5,p-1,q-1,null,2,focus?color:'#aac4e541',focus?2.5:1);
      text(name,name==='NoC'?w*.78:cx,cy,focus?23:17,focus?ivory:'#9daec1',focus?735:530,'center');
    }
    const [xp,yp]=pins.PMU,[xc,yc]=pins.CMU,[xi,yi]=pins.ISP;
    trace([[xp,yp-24],[xp,yp-73],[xi,yp-73],[xi,yi-26]],on(t,.5,2.3),mint,3.5);
    withOpacity(active,()=>trace([[xc,yc+24],[xc,yc+77],[xi,yc+77],[xi,yi+27]],ramp(t,3.4,5.2),violet,4));
    if(active>0)glow(xc,yc+26,40,16,violet,.72*active);
    g.restore();
    box(x,y,w,h,null,15,'#7191aa62',2);
    text('모바일 SoC 구성 예시',x,y+h+36,20,sub,570);
    const col=934;
    move(t,.2,col,284,()=>text('카메라 회로가 보내는 신호',0,0,29,mute,600));
    move(t,.58,col,385,()=>{
      dot(14,0,10,mint);glow(14,0,40,40,mint,.3);
      text('전원이 들어왔습니다',47,0,44,mint,740);
    });
    withOpacity(active,()=>{
      dot(col+14,490,10,violet);glow(col+14,490,40,40,violet,.33);
      text('클록이 안정됐습니다',col+47,490,44,violet,740);
    });
    line([[col,563],[1517,563]],'#55708575');
    move(t,5.25,col,626,()=>text('새 칩은 두 신호가 모두 필요합니다.',0,0,31,ivory,640));
    move(t,5.8,col,686,()=>text('기존 코드는 첫 신호만 봅니다.',0,0,31,orange,640));
    caption('클록','칩 안에서 동작의 박자를 맞추는 신호입니다. 준비되는 시점에 따라 같은 코드의 결과가 달라집니다.',violet,true);
  }
  function early(t){
    header(2,'새 칩을 기다리는 동안 내 PC에서 시험합니다',t,
      'AI가 설계 변경을 읽고 시험할 조건을 찾습니다. 플랫폼팀이 검토한 가상 칩을 QEMU로 실행합니다.');
    const a=368,d=106,ready=a+d*2,full=a+d*10;
    text('일정 예시',86,307,23,sub);
    for(let k=0;k<=10;k++){
      const x=a+k*d;
      line([[x,340],[x,622]],'#66839c48',1);
      if(k%2===0)text(k?k+'일 뒤':'변경일',x,306,22,sub,540,'center');
    }
    text('전체 통합 대기',87,411,32,violet,710);
    text('가상 칩 준비',87,560,32,mint,710);
    const f=ramp(t,.45,7.45),top=a+10*d*f,bottom=Math.min(ready,top);
    box(a,386,top-a,50,'#7462c8',6);
    box(a,535,bottom-a,50,'#16aa93',6);
    ray(top,411,violet);ray(bottom,560,mint);
    move(t,2,ready+25,560,()=>text('여기서 내 코드 실행',0,0,30,mint,675));
    withOpacity(on(t,3,4.1),()=>{
      trace([[ready,610],[ready,663],[full,663],[full,610]],ramp(t,3.4,7.45),mint,2);
      text('8일 먼저 시험 시작',1004,714,39,mint,730,'center');
    });
    caption('가정','전체 통합 10일, 가상 칩 준비 2일. 개발자가 첫 시험을 시작할 수 있는 날짜를 비교한 예입니다.',mute,true);
  }

  function reading(tr){
    const start=tr.trace.findIndex(row=>row[1]===8);
    if(!tr.same)return ['기존 모델만 성공을 알립니다','실패를 놓칩니다',orange,
      '기존 SW가 클록 안정 전에 시작을 요청했습니다. 두 환경의 실행 상태가 서로 다릅니다.'];
    if(tr.swResult==='rejected')return ['모델을 갱신하자 실패가 재현됩니다','거절까지 일치합니다',gold,
        '시작을 너무 일찍 요청했습니다. 이제 가상 환경에서도 이 문제를 재현할 수 있습니다.'];
    if(tr.swResult==='timeout')return ['클록이 오지 않으면 시작하지 않습니다','시간 초과를 보고합니다',violet,
      'SW는 상태를 6회 읽고 종료합니다. START 쓰기가 한 번도 없습니다.'];
    if(tr.fw==='B')return ['두 조건을 확인하자 양쪽 모두 시작합니다','정상 시작',mint,
      `SW가 전원과 클록을 모두 확인한 뒤 순번 ${start}에 시작했습니다. 두 환경에서 ACTIVE가 1입니다.`];
    return ['클록이 빨리 오면 문제가 드러나지 않습니다','정상 시작',mint,
      '순번 2에 클록이 이미 안정돼 있습니다. 늦게 준비되거나 응답하지 않는 조건도 확인해야 합니다.'];
  }
  const offset=.08;
  function progressAt(time,len,total){
    const span=total*(lab?.72:.66);
    return clamp((time-total*offset)/span,0,1)*len;
  }
  function slotTime(i,len,total){
    return total*(offset+(i+.92)/len*(lab?.72:.66));
  }
  function commandLabel(row,binary=false){
    if(row[0]==='W')return '쓰기 '+row[2];
    if(row[1]===4)return binary?row[2].toString(2).padStart(2,'0'):(row[2]===3?'전원 + 클록':'전원만 준비');
    return row[2]===row[3]?'읽기 '+row[2]:row[2]+' / '+row[3];
  }
  function compare(t,k,m,c,len){
    const tr=trial(m,c),rows=tr.trace,ctr=rows.length;
    const position=progressAt(t,ctr,len),index=Math.min(ctr-1,Math.floor(position));
    const ready=position>=ctr-.1,frac=clamp(position-index);
    const [headline,name,color,detail]=reading(tr);
    const [op,addr,q,r]=rows[index];
    const activeColor=addr===8?gold:addr===12?color:addr===4?violet:mint;
    if(lab)header(3,'클록을 늦추면 어떤 일이 생길까요?',2);
    else{
      header(k,headline,t);
      const v=badge(variants[m],80,228,mint,23);
      text('전원은 순번 1부터, 클록은 순번 4부터 준비됩니다.',v+105,228,26,mute,560);
      mono('MODEL '+tr.model+'   /   SW '+tr.fw+'   /   RTL B',1518,228,22,sub,'right');
    }
    // The two paths receive the same MMIO transaction. A light pulse is a
    // visual cue only. It never encodes a simulated latency or CPU clock.
    const ys=[367,519],left=79,source=424;
    glow(309,443,312,215,'#5477cb',.19);
    const clockOK=index>=tr.clock,powerOK=index>=1;
    [0,1].forEach((val,j)=>{
      const x=left+j*149,active=j?clockOK:powerOK,color=j?violet:mint;
      dot(x+8,324,7,active?color:'#46536c');
      if(active)glow(x+8,324,21,22,color,.3);
      text((j?'클록':'전원')+(active?' 준비':' 대기'),x+26,324,21,active?color:sub,630);
    });
    const power=on(frac,0,.32);
    mono('SW  /  '+int2(index),left,393,24,sub);
    withOpacity(.63+.37*power,()=>{
      mono(names[addr/4],left-1,463,62,activeColor);
      text(op==='W'?'1 쓰기':addr===4?'준비 상태 읽기':'실행 상태 읽기',left+1,536,27,ivory,625);
    });
    for(let path=0;path<2;path++){
      const y=ys[path],clr=path?violet:mint;
      const guide=[[source-40,444],[source+31,444],[source+108,y],[source+245,y]];
      trace(guide,.18+.82*ramp(frac,.02,.56),clr,2.8);
      dot(source-40,444,6,activeColor);
      const label=path?'RTL B':'QEMU '+tr.model;
      const begin=699,end=911;
      const fill=path?'#1b203e':'#0b3135';
      box(begin-31,y-43,226,86,fill,14,clr+'95',1.6);
      text(label,begin+82,y+2,31,clr,730,'center');
      trace([[end-17,y],[1046,y]],ramp(frac,.5,.81),clr,2.7);
      const have=frac>=.77||ready;
      const value=path?r:q;
      const state=path?tr.rtlResult:tr.swResult;
      const info=state==='no_start'?['대기',violet,'START 없음']:
        state==='timeout'?['시간 초과',violet,'SW 종료']:
        state==='active'?['시작',mint,'ACTIVE  1']:['거절',orange,'ACTIVE  0'];
      if(ready){
        const [result,tone,desc]=info;
        glow(1215,y,264,95,tone,.106);dot(1073,y,9,tone);
        text(result,1100,y+1,50,tone,751);
        text(desc,1519,y+2,27,tone,640,'right');
      }else if(have){
        const desc=op==='W'?'명령 전달':addr===4&&value===1?'전원만 준비':addr===4?'두 조건 준비':value===1?'시작':'대기';
        text(desc,1081,y+1,37,ivory,678);
        mono(op==='W'?'WRITE  1':'READ  '+(addr===4?value.toString(2).padStart(2,'0'):value),1519,y+1,23,clr,'right');
      }else{
        text(op==='W'?'쓰기 요청 중':'읽기 요청 중',1081,y+1,32,sub,608);
        for(let n=0;n<3;n++)dot(1436+n*24,y,4.3,frac*4>=n?clr:'#33465e');
      }
    }
    const xl=80,xr=1520,y0=635,cell=(xr-xl)/ctr,marker=tr.clock;
    line([[xl,y0],[xr,y0]],'#4d647d',2);
    if(marker<ctr){
      const x=xl+(marker+.5)*cell;
      line([[x,608],[x,637]],violet,2.5);text('클록 준비',x,594,19,violet,610,'center');
    }
    for(let i=0;i<ctr;i++){
      const x=xl+(i+.5)*cell,passed=i<index,here=i===index;
      const row=rows[i],w=Math.min(140,cell-9);
      const clr=row[1]===8?gold:row[1]===12?color:row[1]===4?violet:mint;
      if(i>0)line([[x-cell/2,661],[x-cell/2,746]],'#60769049',1);
      if(here)box(x-w/2,647,w,112,clr+'17',11);
      dot(x,y0,here?7:4,i<=index?clr:'#5a6a80');
      if(here)glow(x,y0,40,12,clr,.52);
      mono(i,x,670,18,here?ivory:sub,'center');
      mono(names[row[1]/4],x,702,22,here||passed?clr:sub,'center');
      const visible=passed||here&&frac>=.77;
      text(visible?commandLabel(row,true):'·',x,737,20,visible?ivory:sub,560,'center');
    }
    if(lab){
      if(ready){
        const summary=!tr.same?'QEMU는 1, RTL은 0을 반환했습니다.':tr.swResult==='timeout'?'6회 확인 후 시작 명령 없이 종료했습니다.':tr.swResult==='rejected'?'문제를 재현했습니다. SW 수정을 눌러 보세요.':'클록이 안정된 상태에서 시작했습니다.';
        text(name,80,832,29,color,716);
        text(summary,357,833,24,mute,550);
      }else{
        text('레지스터 접근 순번',80,832,25,mint,690);
        text('아래 기록을 눌러 이동하세요.  01은 전원 준비, 11은 전원과 클록 준비입니다.',320,832,23,mute,545);
      }
      line([[80,779],[1520,779]],'#66839866',1.5);
    }else if(ready)caption(name,detail,color,true);
    else caption('실행 기록 재생','상태 비트 01은 전원 준비, 11은 전원과 클록 준비입니다. 순번은 레지스터 접근 순서입니다.',mint,true);
  }
  // The short story uses the same transaction records as the detailed lab.
  function driverRun(t,k,len){
    const [m,c]=walkthrough[k-3],tr=trial(m,c);
    const start=tr.trace.findIndex(([,addr])=>addr===8);
    const progress=progressAt(t,tr.trace.length,len);
    const point=clamp(Math.floor(progress),0,tr.trace.length-1);
    const done=progress>=tr.trace.length-.1;
    const fixed=m===2,tone=tr.swResult==='active'?mint:orange;
    header(k,scenes[k][1],t);
    const msg=['클록이 바로 준비되는 조건입니다.','시작 코드는 그대로 두고 클록만 늦춥니다.','아까 실패한 조건을 그대로 다시 돌립니다.'][k-3];
    text(msg,81,216,30,mute,538);
    const x=n=>410+165*n;
    const steps=[['전원 준비',1,mint],['클록 준비',tr.clock,violet],['내 코드의 시작 요청',start,tone]];
    steps.forEach(([label,index,color],n)=>{
      const y=340+n*100;
      text(label,86,y,30,ivory,640);
      line([[x(0),y],[x(6),y]],'#4d667e',2);
      const reached=point>=index;
      const u=x(index);
      if(reached){
        line([[u,y],[x(Math.min(6,progress)),y]],color,6);
        glow(u,y,56,40,color,.4);dot(u,y,12,color);
      }else{
        dot(u,y,12,'#0c1721');g.beginPath();g.arc(u,y,12,0,TAU);g.strokeStyle=color;g.lineWidth=2;g.stroke();
      }
      const tag=n===2?(reached?(tr.swResult==='active'?'시작 성공':'너무 일찍 요청'):'요청 예정'):(reached?'준비 완료':'준비 예정');
      const tx=u+27;
      const w=tag==='너무 일찍 요청'?206:145;
      box(tx-6,y-24,w,48,'#0d1a2b',6);
      text(tag,tx+6,y,25,reached?color:mute,650);
    });
    const cursor=x(Math.min(6,Math.max(0,progress-.4)));
    g.save();g.setLineDash([4,8]);line([[cursor,279],[cursor,603]],'#e5eeff8c',2);g.restore();
    ray(cursor,287,ivory,.59);
    const left=fixed?'전원과 클록이 모두 준비되면 시작':'전원만 준비되면 시작';
    box(82,635,1435,102,'#101e30',12,'#6076907a');
    text('시작 조건',113,686,26,sub,640);
    text(left,279,686,34,fixed?mint:ivory,728);
    if(done)text(tr.swResult==='active'?'카메라 회로 시작':'시작 실패',1482,686,39,tone,748,'right');
    else text('시험 중',1482,686,30,mute,670,'right');
    caption('실행 순서',scenes[k][2],tone,true);
  }
  function results(t){
    header(6,'수정 코드와 테스트를 함께 올립니다',t,'준비 시점을 다섯 가지로 바꿔 돌린 결과입니다. 다음 변경 때도 이 조건을 그대로 씁니다.');
    const before=deck.replayCheck(0),after=deck.replayCheck(1);
    const count=rows=>rows.filter(r=>r.pass).length;
    const xs=[520,740,960,1180,1400];
    text('클록 준비 시점',86,327,25,mute,650);
    ['바로','시작 직전','조금 늦게','마지막 확인 때','끝까지 미응답'].forEach((v,j)=>text(v,xs[j],327,24,mute,635,'center'));
    [before,after].forEach((items,j)=>{
      const y=437+j*154;
      line([[85,y-68],[1515,y-68]],'#6d83975e',1);
      move(t,j*2,86,y,()=>{text(j?'수정 후':'수정 전',0,0,31,ivory,680);text(count(items)+' / 5',166,0,44,j?mint:orange,740)});
      items.forEach(({pass,t:entry},i)=>{
        const tone=pass?mint:orange;
        move(t,.32+j*2+i*.23,xs[i],y,()=>{
          glow(0,0,94,52,tone,.12);
          text(pass?'통과':'실패',0,0,34,tone,720,'center');
          if(entry.swResult==='timeout')text('시작 요청 생략',0,42,21,violet,600,'center');
        });
      });
    });
    move(t,4.4,86,714,()=>text('클록이 오지 않으면 여섯 번 확인하고 대기를 끝냅니다. 이때는 시작하지 않아야 통과입니다.',0,0,28,ivory,610));
    caption('확인 범위','카메라 시작 제어용 예제 펌웨어입니다. 실제 영상과 칩의 동작 속도는 별도로 확인해야 합니다.',mute,true);
  }

  function joint(t){
    header(7,'다음 변경 때도 같은 시험을 돌립니다',t);
    const nodes=[211,594,977,1360],row=400;
    const loop=[[211,row],[1360,row],[1438,row+78],[1438,row+127],[1374,row+191],[198,row+191],[133,row+126],[133,row+78],[211,row]];
    const dist=on(t,0,7.3);
    withOpacity(.46,()=>trace(loop,1,'#639aaf',2));
    trace(loop,ramp(t,.4,6.9),mint,3);
    line([[780,578],[765,591],[780,604]],mint,3);
    for(const x of [395,778,1161])line([[x-12,386],[x+3,400],[x-12,414]],'#83e7d9',3);
    const actions=['RTL','QEMU','SW','RTL 검증'],subline=['칩 설계 변경','가상 칩 준비','내 코드 실행','설계와 대조'];
    nodes.forEach((x,j)=>{
      const v=on(t,.81*j,.81*j+.7),tone=j===0||j===3?violet:mint;
      withOpacity(.6+.4*v,()=>{
        text(subline[j],x,277,26,mute,585,'center');
        glow(x,row,163,138,tone,.18*v);
        dot(x,row,91,'#0c1926');g.beginPath();g.arc(x,row,91,-TAU/4,TAU*(v-.25));
        g.strokeStyle=tone;g.lineWidth=2;g.stroke();
        text(actions[j],x,row+3,j===3?34:42,tone,745,'center');
      });
    });
    withOpacity(dist,()=>text('HW팀은 SW가 보낸 명령을 설계 코드(RTL)에 다시 넣어 결과를 확인합니다.',796,648,28,ivory,580,'center'));
    withOpacity(on(t,5.52,6.63),()=>{
      text('HW   ·   실패를 재현하는 실행 기록',468,724,33,violet,705,'center');
      text('SW   ·   내 PC에서 반복할 테스트',1133,724,33,mint,705,'center');
    });
    caption('판정 책임','HW 검증팀이 별도 시험으로 확인합니다. 전체 칩 검증과 실리콘의 전력·성능 시험을 유지합니다.',mint,true);
  }
  function close(t){
    const v=smooth(ramp(t,0,3.25));
    chip(1307,485,858,t*.59,v,true);
    const a=80;
    mono('MOBILE SoC   /   PILOT',83,70,22,mint);
    move(t,-.13,a,193,()=>text('실제 변경 한 건부터',0,0,91,ivory,776,'left',-.066));
    move(t,.24,a,302,()=>text('확인합시다',0,0,91,mint,775,'left',-.066));
    move(t,.8,a+4,410,()=>text('첫 사례 통과 후　/　HW 검증 · 플랫폼 · SW 각 1명, 6주간 10건',0,0,27,mute,580));
    const items=[['0건','놓친 중대 오류'],['30% 이상','첫 유효 시험까지 걸린 시간의 단축률 중앙값'],['증가 없음','모델 구축과 재작업까지 포함한 합산 공수']];
    items.forEach(([goal,measure],i)=>{
      move(t,1.38+i*1.07,86,515+79*i,()=>{
        line([[0,-38],[760,-38]],'#4f687d9f',1.25);
        text(goal,0,4,33,mint,720);
        text(measure,225,4,25,ivory,567);
      });
    });
    move(t,4.95,87,744,()=>text('10건 평가 기준　·　세 기준을 모두 충족하고 미해결 불일치가 없을 때만 확대합니다.',0,0,21,mute,520));
  }

  function paint(){
    if(!active)return;
    const idx=chapter(playhead), cue=lab?0:scenes[idx][0], t=playhead-cue;
    playEvents(playhead,idx);
    g.setTransform(surface.width/1600,0,0,surface.height/900,0,0);
    g.clearRect(0,0,1600,900);
    backdrop(playhead);
    if(lab)compare(t,3,choice,slot,duration);
    else{
      const to=idx===8?90:scenes[idx+1][0];
      const blend=(idx>=3&&idx<=5)||reduced.matches?1:(idx===8?1:1-.86*ramp(playhead,to-.23,to));
      withOpacity(blend,()=>{
        if(idx>=3&&idx<=5)driverRun(t,idx,to-cue);
        else ({0:opening,1:dieZoom,2:early,6:results,7:joint,8:close})[idx](t);
      });
      if(t<.64&&idx!==0&&!reduced.matches&&!(idx===4||idx===5)){
        const u=ramp(t,0,.64);
        glow(1700*ease(u)-50,469,174,835,idx%2?violet:mint,.115*Math.sin(u*Math.PI));
      }
    }
    $('endActions').hidden=lab||playhead<86.35;
    const point=lab?Math.min(trial(choice,slot).trace.length,
      Math.floor(progressAt(t,trial(choice,slot).trace.length,duration))):idx;
    const k=lab?`lab-${choice}-${slot}-${point}`:'film-'+idx+'-'+(playhead>=90);
    if(k!==key){key=k;announce()}
    $('filmSeek').value=playhead;
    $('filmSeek').style.setProperty('--at',playhead/duration*100+'%');
    const timecode=lab?'순번 '+Math.min(point,trial(choice,slot).trace.length-1)+' / '+(trial(choice,slot).trace.length-1):mm(playhead)+' / 1:30';
    $('filmSeek').setAttribute('aria-valuetext',timecode);
    if($('filmTime').textContent!==timecode){
      $('filmTime').textContent=timecode;deck.stamp(timecode);
    }
  }
  function announce(){
    const idx=chapter(playhead),tr=trial(choice,slot),data=reading(tr);
    const title=lab?data[0]:scenes[idx][1],desc=lab?data[3]:scenes[idx][2];
    const main=title+'. '+desc;
    deck.refreshMonitor();
    surface.setAttribute('aria-label',main);
    if(!lab||!running||playhead>=duration)$('filmAnnounce').textContent=main;
    const mobile=$('filmMobile');
    const mobileKey=lab?'lab-'+choice+'-'+slot:key;
    if(mobile.dataset.active===mobileKey)return;
    mobile.dataset.active=mobileKey;
    const buttons=(group,labels,value)=>`<div class="filmChoice" id="${group}">${labels.map((l,j)=>`<button aria-pressed="${j===value}">${l}</button>`).join('')}</div>`;
    const inputs=lab?`${buttons('smallVariants',variants,choice)}<p>클록 준비 순번</p>${buttons('smallSlots',slots.map(n=>n===99?'미응답':n),slot)}`:'';
    mobile.innerHTML=`<small>${lab?'ISP 제어 실험  ·  기록 재생':int2(idx+1)+' / 09　90초 브리핑'}</small>
      <h3>${title}</h3>${inputs}<p>${desc}</p>`+
      (lab?'<button class="outline" id="smallInspect">원본 기록 열기 ↗</button>':
        '<button class="outline" id="smallBrief">직접 고쳐보기</button>');
    if(lab){
      setControls('smallVariants',i=>version(i));setControls('smallSlots',i=>change(i));
      $('smallInspect').onclick=inspectSelected;
    }else $('smallBrief').onclick=()=>{leave();deck.go(2)};
  }
  function resize(){
    const v=$('filmViewport'),s=Math.min(v.clientWidth/1600,v.clientHeight/900);
    $('filmFrame').style.setProperty('--fit',s);
    if(active){
      const pixels=Math.max(1,Math.min(1.5,Math.round(s*devicePixelRatio*4)/4));
      if(surface.width!==1600*pixels){surface.width=1600*pixels;surface.height=900*pixels}
      paint();
    }
  }
  function state(){
    const btn=$('filmPlay');
    const icon=running?'M7 5v14M17 5v14':playhead>=duration?'M3 10A9 9 0 1 1 5 18M3 4v6h6':'M6 3 21 12 6 21Z';
    btn.innerHTML=`<svg viewBox="0 0 24 24" stroke="currentColor" fill="${!running&&playhead<duration?'currentColor':'none'}" stroke-linejoin="round" stroke-width="${running?4:2}" aria-hidden="true"><path d="${icon}"/></svg>`;
    const label=running?'일시 정지':playhead>=duration?'다시 재생':'재생';
    btn.title=label+'  Space';btn.setAttribute('aria-label',label);
    $('filmSwap').textContent=lab?'90초 브리핑':'직접 실험';
    $('filmBack').title=lab?'이전 접근':'이전 장면';
    $('filmForward').title=lab?'다음 접근':'다음 장면';
    $('filmFull').title='전체 화면 전환  F';
    $('filmSeek').max=duration;
  }
  function freeze(){
    running=false;if(handle)cancelAnimationFrame(handle);handle=0;state();
    if(active)deck.refreshMonitor();
  }
  function tick(now){
    if(!running)return;
    playhead=Math.min(duration,(now-began)*.001);
    if(playhead>=duration){freeze();paint();return}
    if(now-lastFrame>(reduced.matches?110:32)){paint();lastFrame=now}
    handle=requestAnimationFrame(tick);
  }
  function play(){
    if(running){freeze();return}
    if(playhead>=duration)playhead=0;
    began=performance.now()-playhead*1000;
    lastFrame=-500;running=true;state();deck.refreshMonitor();
    handle=requestAnimationFrame(tick);
  }
  function seek(to){
    playhead=clamp(to,0,duration);
    previous=playhead;
    if(playhead>=duration)freeze();
    began=performance.now()-1000*playhead;
    state();paint();
  }
  function step(delta){
    freeze();
    if(lab){
      const size=trial(choice,slot).trace.length;
      const j=progressAt(playhead,size,duration);
      const n=clamp(Math.min(size-1,Math.floor(j))+delta,0,size-1);
      seek(slotTime(n,size,duration));
    }else{
      const idx=chapter(playhead);
      const n=idx+delta;
      seek(n<0?0:n>=scenes.length?duration:(scenes[n+1]?.[0]||duration)-.62);
    }
  }
  function setControls(id,callback){
    Array.from($(id).children).forEach((b,i)=>{b.onclick=()=>callback(i)});
  }
  function selected(id,value){
    Array.from($(id).children).forEach((b,i)=>b.setAttribute('aria-pressed',String(value===i)));
  }
  function prepare(start,auto=true){
    freeze();
    $('labPanel').hidden=!lab;
    $('filmFrame').classList.toggle('lab',lab);
    const ln=trial(choice,slot).trace.length;
    duration=lab?Math.max(3.7,ln*.71+1.1):90;
    selected('labVersions',choice);selected('labClocks',slot);
    const marks=lab?Array.from({length:ln},(_,i)=>slotTime(i,ln,duration)):scenes.slice(1).map(s=>s[0]);
    $('cueMarks').innerHTML=marks.map(time=>`<i style="left:${time/duration*100}%"></i>`).join('');
    key='';seek(start);
    if(auto&&playhead<duration)play();
  }
  function version(i){choice=i;prepare(0)}
  function change(i){slot=i;prepare(0)}
  function swap(){
    if(lab){lab=false;prepare(bookmark>=90?0:bookmark);return}
    bookmark=playhead;[choice,slot]=walkthrough[chapter(playhead)-3]||[chapter(playhead)>=6?2:1,2];lab=true;prepare(0);
  }
  function open(isLab){
    if(processing||active)return;
    processing=true;deck.pause();
    if($('drawer').open)$('drawer').close();
    lab=isLab;choice=deck.state.current===6?deck.state.mode:0;slot=2;bookmark=0;
    if(firstOpen){
      try{preview=makeFloor()}catch{preview=null}
      $('etch').hidden=!preview;firstOpen=false;
    }
    modal.showModal();
    active=true;prepare(0);resize();processing=false;
    modal.scrollTop=0;
    if(!lab)$('filmPlay').focus({preventScroll:true});
  }
  function leave(){
    freeze();active=false;
    if($('evidenceSheet').open)$('evidenceSheet').close();
    if(modal.open)modal.close();
    deck.fit();deck.ensureFrame();deck.refreshMonitor();
  }
  function inspectSelected(){
    freeze();
    const tr=trial(choice,slot), [title,,,explanation]=reading(tr);
    const format=a=>'0x'+a.toString(16).toUpperCase().padStart(2,'0');
    $('evidenceTitle').textContent='실행 기록　'+int2(6+choice*5+slot)+' / 20';
    $('rawTitle').textContent=title;
    $('rawMeta').textContent='모델 '+tr.model+'　/　SW '+tr.fw+'　/　RTL B　·　클록 '+stim(tr.clock);
    const cols=arr=>arr.map(v=>'<span>'+v+'</span>').join('');
    $('rawRows').innerHTML='<div>'+cols(['순번','레지스터','쓰기','QEMU','RTL'])+'</div>'+
      tr.trace.map(([op,a,q,r],i)=>'<button title="이 접근으로 이동" class="'+(op==='R'&&q!==r?'rawMismatch':'')+'">'+
        cols([i,names[a/4]+'  '+format(a),op==='W'?q:'–',op==='R'?q:'–',r??'–'])+'</button>').join('');
    $('rawRows').querySelectorAll('button').forEach((b,i)=>b.onclick=()=>{
      $('evidenceSheet').close();seek(slotTime(i,tr.trace.length,duration));
    });
    $('rawExplain').textContent=explanation+' 표의 숫자는 십진수이며 주소는 기준 주소에서의 거리입니다. 행을 누르면 해당 순번에서 멈춥니다.';
    $('evidenceSheet').showModal();
  }
  $('evidenceClose').onclick=$('returnLab').onclick=()=>$('evidenceSheet').close();
  $('exportRaw').onclick=()=>$('saveData').click();
  function fullBrief(){leave();deck.go(0);deck.play()}
  new ResizeObserver(()=>{if(active)resize()}).observe($('filmViewport'));
  setControls('labVersions',i=>version(i));
  setControls('labClocks',i=>change(i));
  $('filmPlay').onclick=play;$('filmSwap').onclick=swap;
  $('sound').onclick=toggleSound;
  $('filmBack').onclick=()=>step(-1);$('filmForward').onclick=()=>step(1);
  $('filmClose').onclick=leave;$('filmFull').onclick=deck.full;
  $('filmPatch').onclick=()=>{leave();deck.go(2)};
  $('filmMain').onclick=fullBrief;$('endLab').onclick=swap;
  $('labInspect').onclick=inspectSelected;
  $('filmSeek').oninput=e=>{freeze();seek(+e.target.value)};
  $('filmSeek').onpointerdown=freeze;
  surface.addEventListener('click',e=>{
    const r=surface.getBoundingClientRect();
    const y=(e.clientY-r.top)*900/r.height,x=(e.clientX-r.left)*1600/r.width;
    if(lab&&y>630&&y<771&&x>=80&&x<1520){
      const len=trial(choice,slot).trace.length;
      const i=Math.floor((x-80)*len/1440);
      freeze();seek(slotTime(i,len,duration));return;
    }
    play();
  });
  surface.addEventListener('pointermove',e=>{
    hoverX=e.clientX/innerWidth-.5;hoverY=e.clientY/innerHeight-.5;
  });
  modal.addEventListener('cancel',e=>{e.preventDefault();leave()});
  modal.addEventListener('keydown',e=>{
    if(e.metaKey||e.ctrlKey||e.altKey)return;
    const k=e.key.toLowerCase();
    if(e.target.matches('input')&&['arrowleft','arrowright','home','end','arrowup','arrowdown'].includes(k))return;
    const action={
      ' ':play,p:play,arrowright:()=>step(1),arrowleft:()=>step(-1),
      pagedown:()=>step(1),pageup:()=>step(-1),home:()=>seek(0),end:()=>seek(duration),
      escape:leave,f:deck.full,l:swap,m:toggleSound
    }[k];
    if(action){e.preventDefault();e.stopPropagation();action();return}
    if(lab&&/^[123]$/.test(k))version(+k-1);
  });
  document.addEventListener('visibilitychange',()=>{if(active&&document.hidden)freeze()});
  document.querySelectorAll('[data-film]').forEach(b=>b.onclick=()=>open(false));
  document.querySelectorAll('[data-lab]').forEach(b=>b.onclick=()=>open(true));
  document.addEventListener('keydown',e=>{
    if(active||e.defaultPrevented||e.altKey||e.metaKey||e.ctrlKey||$('drawer').open||e.target.matches('input,select'))return;
    if(['v','l'].includes(e.key.toLowerCase())){e.preventDefault();open(e.key.toLowerCase()==='l')}
  });
  window.briefing={open,leave,swap,seek,freeze,play,change,version,step,
    get summary(){
      const i=chapter(playhead);
      const [title,,,detail]=reading(trial(choice,slot));
      if(lab)return {title,detail,next:'모델과 클록 조건을 선택하면 해당 기록이 재생됩니다.'};
      return {title:scenes[i][1],detail:scenes[i][2],next:scenes[i+1]?'다음　'+scenes[i+1][1]:'이어서 상세 발표를 시작하거나 직접 실험을 열 수 있습니다.'};
    },
    get state(){return {active,lab,running,choice,slot,playhead,duration,webgl:!!preview}}};
  if(['#film','#lab'].includes(location.hash))document.fonts.ready.then(()=>open(location.hash==='#lab'));
})();
