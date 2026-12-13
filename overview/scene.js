// Orthographic, procedural circuit board. World units are illustrative, not addresses.
function bootScene(canvas) {
  const T = THREE, V = T.Vector3;
  const renderer = new T.WebGLRenderer({ canvas, antialias:true, powerPreference:'low-power' });
  const camera = new T.OrthographicCamera(-8,8,5,-5,.1,80);
  const scene = new T.Scene();
  scene.background = new T.Color(0x080c12);
  scene.fog = new T.FogExp2(0x080d16,.018);
  const group = (host=scene) => {const g=new T.Group();host.add(g);return g};
  const board=group(), model=group();
  let seed=6732;
  const rnd=()=> (seed = seed*16807%2147483647)/2147483647;
  function texture(w,h,paint){
    const c=document.createElement('canvas');c.width=w;c.height=h;
    paint(c.getContext('2d'),w,h);
    const map=new T.CanvasTexture(c);
    map.colorSpace=T.SRGBColorSpace;map.anisotropy=4;
    return map;
  }
  function noise(ctx,w,h,n) {
    for(let i=0;i<n;i++){
      ctx.fillStyle=rnd()>.5?'#ffffff10':'#00000025';
      ctx.fillRect(rnd()*w,rnd()*h,1.5,1.5);
    }
  }
  const soft=texture(128,128,c=>{
    const g=c.createRadialGradient(64,64,0,64,64,64);
    g.addColorStop(0,'white');g.addColorStop(.25,'#ffffff72');g.addColorStop(1,'#ffffff00');
    c.fillStyle=g;c.fillRect(0,0,128,128);
  });
  function light(g,x,y,z,size,color,opacity=.6){
    const s=new T.Sprite(new T.SpriteMaterial({map:soft,color,opacity,blending:T.AdditiveBlending,depthWrite:false}));
    s.position.set(x,y,z);s.scale.setScalar(size);g.add(s);return s;
  }
  const steel=new T.MeshPhongMaterial({color:0x435266,specular:0xcbd8f4,shininess:28});
  const black=new T.MeshPhongMaterial({color:0x131c2a,specular:0x52637a,shininess:23});
  const alloy=new T.MeshPhongMaterial({color:0x8393ad,specular:0xf3fcff,shininess:16});
  const neon=new T.MeshBasicMaterial({fog:false}), pale=neon.clone();
  const wash=new T.PointLight(0xffffff,24,8);wash.position.set(0,2,0);scene.add(wash);
  const key=new T.DirectionalLight(0xc3dfff,2.5);key.position.set(-4,6,-4);
  const rim=new T.DirectionalLight(0x9ab8eb,1.3);rim.position.set(3,2,5);
  scene.add(new T.HemisphereLight(0xcadfff,0x232934,1.25),key,rim);
  const cube = new T.BoxGeometry(),plane = new T.PlaneGeometry();
  function mesh(g,geo,mat,x,y,z){
    const m=new T.Mesh(geo,mat);g.add(m);m.position.set(x,y,z);return m;
  }
  function box(g,mat,x,y,z,w,h,d){
    const m=mesh(g,cube,mat,x,y,z);m.scale.set(w,h,d);return m;
  }
  function horizontal(g,mat,x,y,z,w,d){
    const m=mesh(g,plane,mat,x,y,z);m.rotation.x=-Math.PI/2;m.scale.set(w,d,1);return m;
  }
  function slab(g,mat,w,d,y,h,r=.09) {
    const p = new T.Shape(),a=w/2-r,b=d/2-r;
    p.moveTo(-a,-b-r);p.lineTo(a,-b-r);p.quadraticCurveTo(a+r,-b-r,a+r,-b);
    p.lineTo(a+r,b);p.quadraticCurveTo(a+r,b+r,a,b+r);p.lineTo(-a,b+r);
    p.quadraticCurveTo(-a-r,b+r,-a-r,b);p.lineTo(-a-r,-b);p.quadraticCurveTo(-a-r,-b-r,-a,-b-r);
    const geo=new T.ExtrudeGeometry(p,{depth:h,bevelSegments:2,bevelSize:.016,bevelThickness:.016,curveSegments:4});
    const m=mesh(g,geo,mat,0,y-h/2,0);m.rotation.x=-Math.PI/2;return m;
  }
  // Routed signal paths and copper pads. Store the same paths for packet animation.
  const paths=[];
  for(let side=0;side<4;side++)for(let i=-20;i<=20;i++){
    const x=i*.135, s=Math.sign(x)||1, t=3.1+Math.floor(Math.abs(i)/4)*.57+rnd()*.35;
    const bend=(1+rnd()*2.8)*s;
    const points=[[x,2],[x,t],[x+bend,t+Math.abs(bend)],[x+bend,9.4+rnd()*3]];
    paths.push({side,points,lit:(i+side*2)%7===0||i===2});
  }
  function routeMap(signals){
    return texture(2048,2048,(c,w,h)=>{
      if(!signals){
        c.fillStyle='#101923';c.fillRect(0,0,w,h);
        noise(c,w,h,170000);
        c.strokeStyle='#223141';c.lineWidth=1;
        for(let k=0;k<=w;k+=64){c.strokeRect(k,0,1,h);c.strokeRect(0,k,w,1)}
        for(let j=0;j<100;j++){
          const x=Math.floor(rnd()*32)*64,y=Math.floor(rnd()*32)*64;
          c.strokeStyle='#344352';c.strokeRect(x,y,128,64);
          c.fillStyle='#8191a5';c.font='10px monospace';c.fillText('R'+(540+j),x+5,y+13);
          for(let i=0;i<8;i++)c.fillRect(x+5+8*i,y+52,3,3);
        }
      }
      c.translate(1024,1024);c.scale(85.333,85.333);
      for(const p of paths){
        if(signals&&!p.lit)continue;
        c.save();c.rotate(p.side*Math.PI/2);c.beginPath();
        p.points.forEach(([x,y])=>c.lineTo(x,y));
        if(!signals){
          c.lineWidth=.09;c.strokeStyle='#080f16';c.stroke();
          c.lineWidth=.027;c.strokeStyle=rnd()>.5?'#405368':'#33475b';c.stroke();
        }else{
          c.shadowBlur=24;c.shadowColor='#ffffff';c.lineWidth=.035;c.strokeStyle='#ffffffcc';c.stroke();
          c.shadowBlur=8;c.lineWidth=.014;c.strokeStyle='white';c.stroke();
        }
        for(const [x,y] of p.points.slice(1,3)){
          c.beginPath();c.arc(x,y,.044,0,Math.PI*2);c.fillStyle=signals?'#fff':'#576775';c.fill();
          c.beginPath();c.arc(x,y,.022,0,Math.PI*2);c.fillStyle='#131a24';c.fill();
        }
        c.restore();
      }
    });
  }
  horizontal(board,new T.MeshBasicMaterial({map:routeMap(false)}),0,0,0,24,24);
  const signals=new T.MeshBasicMaterial({map:routeMap(true),transparent:true,depthWrite:false,blending:T.AdditiveBlending});
  horizontal(board,signals,0,.007,0,24,24);
  // Batch the package leads, passives and surrounding ICs.
  const batches=new Map();
  function part(mat,x,y,z,w,h,d){
    if(!batches.has(mat))batches.set(mat,[]);
    batches.get(mat).push(new T.Matrix4().makeScale(w,h,d).setPosition(x,y,z));
  }
  const newBlack = new T.MeshPhongMaterial({color:0x0d131c,specular:0x1a2635});
  const ceramic=new T.MeshPhongMaterial({color:0x9c8869,shininess:9});
  for(let i=0;i<470;i++){
    const x=Math.round((rnd()-.5)*80)*.25,z=Math.round((rnd()-.5)*80)*.25;
    if(Math.max(Math.abs(x),Math.abs(z))<3.45)continue;
    const a=rnd()>.5, h=.08+rnd()*.1;
    part(rnd()>.65?ceramic:black,x,h/2,z,a?.23:.12,h,a?.12:.23);
    for(const s of [-.14,.14])part(steel,x+(a?s:0),h/2,z+(a?0:s),a?.06:.13,h+.02,a?.13:.06);
  }
  for(const [x,z,w,d] of [[4.9,1.9,1.5,2.3],[-4.8,-2.8,1.7,2.3],[-6,2,2.1,1.6],[1,-6,2.8,1.5],[5,-4,1.6,1.6],[-1.3,5.8,2,1.4],[3.2,6.4,1.3,2.7],[-7,-1,1.4,1.4]]){
    part(black,x,.2,z,w,.4,d);part(steel,x,.411,z,w-.08,.018,d-.08);part(newBlack,x,.43,z,w-.1,.02,d-.1);
    for(let i=-d/2+.14;i<d/2-.08;i+=.14)for(const s of [-1,1])part(alloy,x+s*w/2,.1,z+i,.33,.2,.061);
    for(let i=0;i<5;i++)part(steel,x-.16,.45,z+i*.06-.4,.5,.006,.013);
  }
  for(const [mat,items] of batches){
    const batch=new T.InstancedMesh(cube,mat,items.length);items.forEach((m,i)=>batch.setMatrixAt(i,m));board.add(batch);
  }
  const dots=paths.filter(p=>p.lit).map(p=>{
    const line=new T.CurvePath(),pts=p.points.map(([x,z])=>new V(x,.035,z).applyAxisAngle(new V(0,1,0),-p.side*Math.PI/2));
    for(let i=1;i<pts.length;i++)line.add(new T.LineCurve3(pts[i-1],pts[i]));
    return {line,offset:rnd(),glow:light(scene,0,0,0,.55,0xffffff,.96)};
  });
  for(let i=0;i<4;i++){
    const side=group(board);side.rotation.y=i*Math.PI/2;
    const a=light(side,0,.45,2.82,1,0xffffff,.36);
    a.scale.set(5.2,.89,1);
  }
  const vignette=texture(256,256,c=>{
    const g=c.createRadialGradient(128,128,36,128,128,127);
    g.addColorStop(0,'#070b1100');g.addColorStop(.6,'#070b1166');g.addColorStop(1,'#070b11ea');
    c.fillStyle=g;c.fillRect(0,0,256,256);
  });
  const shade=mesh(camera,plane,new T.MeshBasicMaterial({map:vignette,transparent:true,depthTest:false,depthWrite:false,fog:false}),0,0,-2);
  shade.renderOrder=10;scene.add(camera);
  const boards=chapters.map(()=>group(model));
  function pins(g,width,y){
    const count=Math.floor((width-.34)/.133), pins=new T.InstancedMesh(cube,alloy,count*4);
    for(let k=0;k<4;k++)for(let i=0;i<count;i++){
      const matrix=new T.Matrix4().makeScale(.069,.14,.33).setPosition((i-(count-1)/2)*.133,y,width/2+.035);
      pins.setMatrixAt(k*count+i,matrix.premultiply(new T.Matrix4().makeRotationY(k*Math.PI/2)));
    }
    g.add(pins);
  }
  function chip(g,width){
    slab(g,black,width+.28,width+.28,.11,.15);
    slab(g,steel,width,width,.25,.13);
    pins(g,width,.22);
    slab(g,black,width-.08,width-.08,.4,.14);
    slab(g,neon,width-.12,width-.12,.5,.05);
    slab(g,black,width-.22,width-.22,.62,.14);
    for(const s of [-1,1]){
      light(g,s*width/2,.5,width/2,.92,0xffffff,.62);
      light(g,width/2,.5,s*width/2,.82,0xffffff,.45);
    }
  }
  function plate(g,w,d,y,text,sub,color='#eef6ff'){
    const map=texture(768,Math.round(768*d/w),(c,W,H)=>{
      const grad=c.createLinearGradient(0,0,W,H);
      grad.addColorStop(0,'#435466');grad.addColorStop(.45,'#212c3b');grad.addColorStop(1,'#0b101b');
      c.fillStyle=grad;c.fillRect(0,0,W,H);
      noise(c,W,H,44000);
      c.strokeStyle='#667386';c.lineWidth=2;c.strokeRect(10,10,W-20,H-20);
      c.fillStyle='#a4b4c2';
      for(let i=0;i<4;i++){
        c.save();c.translate(i%2?W:0,i>1?H:0);c.scale(i%2?-1:1,i>1?-1:1);
        c.fillRect(10,10,46,4);c.fillRect(10,10,4,46);c.restore();
      }
      if(sub){
        c.font='24px monospace';c.fillText('GICv3',44,68);c.fillText('REV. 01',W-155,68);
        for(let i=0;i<46;i++)c.fillRect(45+i*4,H-72,rnd()*3,27);
        c.beginPath();c.arc(W-58,H-58,12,0,Math.PI*2);c.fill();
      }
      c.fillStyle=color;c.textAlign='center';c.textBaseline='middle';
      c.font='800 '+Math.min(218,Math.round(1010/(text.length||1)),Math.round(H*.52))+'px Pretendard, sans-serif';
      c.fillText(text,W/2,H*(sub?.475:.51),W*.88);
      if(sub){c.font='bold 34px monospace';c.fillStyle=chapters[0].color;c.fillText(sub,W/2,H*.686)}
    });
    horizontal(g,new T.MeshBasicMaterial({map,fog:false}),0,y,0,w,d);
  }
  chip(boards[0],5.28);
  const lid=group(boards[0]);
  slab(lid,steel,4.8,4.8,.78,.18);
  slab(lid,neon,4.66,4.66,.923,.084);
  slab(lid,steel,4.64,4.64,1.12,.29);
  slab(lid,black,4.51,4.51,1.29,.1);
  plate(lid,4.43,4.43,1.36,'msoc','Q E M U   /   A R M 6 4');
  function upright(g,shape,material,z,depth=.12){
    return mesh(g,new T.ExtrudeGeometry(shape,{depth,bevelThickness:.04,bevelSize:.035,bevelSegments:3}),material,0,0,z);
  }
  function shieldPath(s){
    const p=new T.Shape();p.moveTo(0,1.9*s);p.lineTo(1.75*s,1.27*s);p.bezierCurveTo(1.75*s,-.4*s,1.5*s,-1.23*s,0,-2*s);
    p.bezierCurveTo(-1.5*s,-1.23*s,-1.75*s,-.4*s,-1.75*s,1.27*s);p.closePath();return p;
  }
  chip(boards[1],4.2);
  const badge=group(boards[1]);badge.rotation.y=.26;
  upright(badge,shieldPath(1),neon,-.25,.34);upright(badge,shieldPath(.93),steel,.13);upright(badge,shieldPath(.85),black,.27);
  const check=new T.Shape();check.moveTo(-.98,.04);check.lineTo(-.71,.32);check.lineTo(-.23,-.15);
  check.lineTo(.71,.78);check.lineTo(.98,.5);check.lineTo(-.23,-.7);check.closePath();
  const valid=upright(badge,check,pale,.45);
  const invalid=group(badge);
  [-1,1].forEach(s=>{box(invalid,pale,0,0,.54,2,.25,.22).rotation.z=s*Math.PI/4});
  invalid.visible=false;light(badge,0,0,.8,4,0xffffff,.23);
  const edges=[];
  const layers=['EL3_Monitor','Hafnium','Trusty'].map((s,i)=>{
    const g=group(boards[2]),w=5.2-i*.48;
    slab(g,black,w,3.5,-.23,.6);edges.push(slab(g,neon.clone(),w,3.5,.15,.07));slab(g,steel,w,3.5,.3,.14);
    plate(g,w-.07,3.43,.39,i===2?s:"");
    const tag=texture(512,48,c=>{c.fillStyle='#fff';c.font='bold 34px monospace';c.textAlign='center';c.fillText([ 'EL3_Monitor  /  EL3','Hafnium  /  S-EL2','Trusty  /  S-EL1'][i],256,36)});
    mesh(g,plane,new T.MeshBasicMaterial({map:tag,transparent:true}),0,-.21,1.772).scale.set(4.32,.41,1);
    return g;
  });
  chip(boards[3],4.45);
  const phone=group(boards[3]);phone.rotation.set(-.42,.05,-.1);
  const frame=group(phone);frame.rotation.x=Math.PI/2;
  slab(frame,steel,2.75,5.32,0,.21,.27);slab(frame,neon,2.7,5.26,.13,.04,.26);
  slab(frame,black,2.65,5.2,.19,.06,.23);
  const screen=texture(512,1024,c=>{
    const bg=c.createLinearGradient(0,0,512,1024);
    bg.addColorStop(0,'#32625c');bg.addColorStop(1,'#0c112b');
    c.fillStyle=bg;c.fillRect(0,0,512,1024);
    for(let i=0;i<12;i++){
      c.fillStyle='hsla('+(130+i*6)+',80%,60%,.19)';c.beginPath();c.ellipse(390,860,650,246,i*.21,0,Math.PI*2);c.fill();
    }
    c.fillStyle='#fff';c.textAlign='center';c.font='bold 88px Pretendard, sans-serif';c.fillText('Android',256,315);
    c.font='bold 292px Pretendard, sans-serif';c.fillText('17',256,575);
    c.fillRect(154,982,204,10);c.fillStyle='#0a0e0e';c.beginPath();c.arc(256,32,17,0,Math.PI*2);c.fill();
  });
  mesh(phone,plane,new T.MeshBasicMaterial({map:screen}),0,0,.24).scale.set(2.47,4.94,1);
  const modules=['ffa-core','ffa-module','trusty-core','trusty-ffa','trusty-ipc','trusty-virtio'].map((name,i)=>{
    const g=group(boards[4]);g.position.set(i%2?1.54:-1.54,0,(Math.floor(i/2)-1)*1.74);
    slab(g,steel,2.85,1.46,.13,.23);slab(g,neon,2.8,1.42,.33,.16);
    slab(g,black,2.84,1.46,.59,.35);plate(g,2.76,1.38,.79,name);
    return g;
  });
  for(const s of [-1,1]){
    const g=group(boards[5]);g.position.x=2.6*s;chip(g,3.14);
    slab(g,steel,2.85,2.85,.87,.43);plate(g,2.76,2.76,1.11,s<0?'Android':'Trusty');
  }
  const wire=new T.CatmullRomCurve3([new V(-2.6,1.2,-.83),new V(-1.95,2.58,0),new V(0,3.15,0),new V(1.95,2.58,0),new V(2.6,1.2,-.83)]);
  mesh(boards[5],new T.TubeGeometry(wire,60,.037,10,false),neon,0,0,0);
  const packet=mesh(boards[5],new T.SphereGeometry(.18,20,12),pale,0,0,0);
  light(packet,0,0,0,1.5,0xffffff);
  let active=-1, ratio=1, failed=false;
  function resize(){
    const w=canvas.clientWidth,h=canvas.clientHeight;
    ratio=w/h;renderer.setPixelRatio(Math.min(1.6,devicePixelRatio,1600/w));
    renderer.setSize(w,h,false);
  }
  resize();
  return {resize,draw(index,t,wall,yaw,pitch){
    const colors=chapters[index];
    const reject=index===1&&t>=10;
    if(index!==active||failed!==reject){
      failed=reject;
      invalid.visible=reject;valid.visible=!reject;
      active=index;
      boards.forEach((g,i)=>g.visible=index===i);
      neon.color.set(reject?"#ff604e":colors.color);pale.color.copy(neon.color).lerp(new T.Color(0xffffff),.54);
      wash.color.copy(neon.color);signals.color.copy(neon.color);
      scene.traverse(m=>{if(m.isSprite)m.material.color.copy(neon.color)});
    }
    const beat=Math.sin(wall*1.8), phase=t/15;
    const angle=[.55,.16,.41,.35,.24,.28][index]+yaw+Math.sin(wall*.35)*.032+Math.sin(phase*Math.PI)*.24;
    const tilt=[.65,.47,.57,.48,.8,.69][index]+pitch;
    const focus=[.75,1.98,1.84,2.86,1.14,1.41][index];
    const scale=Math.max(index===2?9.15:8.25,9.7/ratio)*(1-.045*Math.sin(phase*Math.PI));
    camera.top=scale/2;camera.bottom=-camera.top;camera.right=camera.top*ratio;camera.left=-camera.right;
    camera.position.set(Math.sin(angle)*Math.cos(tilt)*15,focus+Math.sin(tilt)*15,Math.cos(angle)*Math.cos(tilt)*15);
    shade.scale.set(scale*ratio*1.2,scale*1.45,1);camera.lookAt(0,focus,0);camera.updateProjectionMatrix();
    lid.position.y=.055+beat*.035+.35*Math.sin(Math.PI*phase);
    badge.position.y=3.06+.09*beat;
    phone.position.y=3.27+.1*beat;
    layers.forEach((g,i)=>{
      const live=i===Math.floor(t/5);
      edges[i].material.color.copy(neon.color).multiplyScalar(live||t===0?1:.18);
      g.position.y=.78+i*(1.36+.08*beat)+.09*Math.sin(t+i)+(live?.13:0);
    });
    modules.forEach((g,i)=>{
      const load=T.MathUtils.smoothstep(t,4.7+i*.78,5.3+i*.78);
      g.position.y=.1+(5-i)*.23+.07*Math.sin(wall*2-i)+(1-load)*.32;
      g.scale.y=1-load*.18;
    });
    const request=T.MathUtils.smoothstep(t,4,9);
    const response=T.MathUtils.smoothstep(t,9.5,13.5);
    packet.position.copy(wire.getPointAt(request-response));
    dots.forEach(d=>d.glow.position.copy(d.line.getPointAt((d.offset+wall*.145)%1)));
    wash.intensity=21+beat*5;
    renderer.render(scene,camera);
  }};
}
