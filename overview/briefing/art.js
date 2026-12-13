/*
 * Original procedural artwork. Layers are textured planes in an orthographic
 * projection. The display is an illustration, unrelated to the experiment model.
 */
const Silicon = (() => {
  let seed = 19370117;
  const rnd = () => (seed = (Math.imul(seed,1664525) + 1013904223) >>> 0)/4294967296;
  const pick = arr => arr[Math.floor(rnd()*arr.length)];
  const TAU = Math.PI*2;
  const cache = new Map();
  function layer(name,n,draw){
    if(!cache.has(name)){
      const c=document.createElement('canvas'); c.width=c.height=n;
      const ctx=c.getContext('2d');
      draw(ctx,n);
      cache.set(name,c);
    }
    return cache.get(name);
  }
  function grad(g,x,y,u,v,...colors){
    const o=g.createLinearGradient(x,y,u,v);
    colors.forEach((c,i)=>o.addColorStop(i/(colors.length-1),c));return o;
  }
  function line(g,pts,style,w=1){
    g.strokeStyle=style;g.lineWidth=w;g.beginPath();
    for (const [x,y] of pts)g.lineTo(x,y);
    g.stroke();
  }
  function fill(g,x,y,w,h,color){
    g.fillStyle=color;g.fillRect(x,y,w,h);
  }
  function glow(g,x,y,w,h,color,opacity){
    g.save();g.globalCompositeOperation='lighter';g.globalAlpha=opacity;
    g.translate(x,y);g.scale(w,h);
    const radial=g.createRadialGradient(0,0,0,0,0,1);
    radial.addColorStop(0,color);radial.addColorStop(.28,color+'80');radial.addColorStop(1,color+'00');
    fill(g,-1,-1,2,2,radial);g.restore();
  }
  // A die floorplan in normalized units. Same functional regions on the zoom view.
  const units=[
    ['CPU',0,0,40,43,0],['GPU',40,0,35,43,1],['NPU',75,0,25,30,1],
    ['DSP',75,30,25,13,2],['NoC',0,43,100,9,3],
    ['Cache',0,52,22,24,3],['PMU',22,52,15,24,2],['CMU',37,52,15,24,0],
    ['ISP',52,52,25,36,2],['CSI',77,52,23,17,2],['DMA',77,69,23,19,0],
    ['DRAM 제어',0,76,34,24,0],['UFS',34,76,18,24,3],['Display',52,88,48,12,1]
  ];
  const palettes=[
    ['#1a3353','#366991','#7deada','#559590','#416ca8','#d4f5f0'],
    ['#353071','#544390','#9c8fff','#868ebc','#6965e8','#efecff'],
    ['#143f4c','#2a707b','#75f9db','#277d95','#63abb6','#d2ffff'],
    ['#544c76','#5d517d','#f2c78d','#b38787','#b19ee4','#fffada']
  ];
  function macro(g,x,y,w,h,idx){
    const [dark,shade,bright,mid,diff,lit]=palettes[idx];
    const a=w*h, vertical=rnd()>.45;
    g.save();g.translate(x,y);
    if(vertical){g.translate(w,0);g.rotate(Math.PI/2);[w,h]=[h,w]}
    fill(g,0,0,w,h,grad(g,0,0,w,h,dark,shade,dark));
    g.strokeStyle=bright+'8c';g.lineWidth=1.5;g.strokeRect(1,1,w-2,h-2);
    g.beginPath();g.rect(0,0,w,h);g.clip();
    const band=pick([7,10,13,18]);
    if(rnd()<.45){
      // Dense memory banks, bit lines and periphery
      const nx=Math.max(1,Math.floor(w/80)),ny=Math.max(1,Math.floor(h/48));
      for(let i=0;i<nx;i++)for(let j=0;j<ny;j++){
        const x=i*w/nx+4,y=j*h/ny+3,dx=w/nx-8,dy=h/ny-6;
        fill(g,x,y,dx,dy,pick([shade,mid,diff]));
        for(let t=0;t<dx;t+=4)fill(g,x+t,y,1.8,dy,dark);
        for(let t=2;t<dy;t+=band)fill(g,x,y+t,dx,1.4,lit+'9a');
        fill(g,x,y,dx,1,bright);fill(g,x,y+dy,dx,3,'#0d1438');
      }
    } else {
      for(let i=4;i<h;i+=5){
        fill(g,2,i,w-4,1.1,pick([mid,bright,shade]));
        let off=4;
        while(off<w-4){
          const len=4+rnd()*23;
          fill(g,off,i-1,len,2+rnd(),pick([bright,shade,'#081429',mid,lit,diff]));
          off+=len+rnd()*6;
        }
      }
      for(let i=0;i<w;i+=band)fill(g,i,1,2,h-2,dark+'aa');
    }
    for(let i=0;i<a/1700;i++){
      const x=rnd()*w, y=rnd()*h, reach=rnd()*w*.44;
      line(g,[[x,y],[x+reach,y],[x+reach+9,y+9],[x+reach+9,y+50]],pick([lit+'88',mid,bright+'88']),1.5);
      fill(g,x-1,y-1,4,4,lit);
    }
    g.restore();
  }
  function die(g,n){
    fill(g,0,0,n,n,'#0b172b');
    for(const [key,l,t,w,h,idx] of units){
      const x=l*n/100+6,y=t*n/100+6,dx=w*n/100-12,dy=h*n/100-12;
      g.strokeStyle=palettes[idx][2];g.lineWidth=2;g.strokeRect(x-2,y-2,dx+4,dy+4);
      function subdivide(u,v,a,b,level){
        if(level>5||Math.min(a,b)<59||(a*b<36700&&rnd()>.35))return macro(g,u,v,a,b,idx);
        const cut=pick([.31,.44,.52,.68]);
        if((a>b*1.1 || a>b*.72&&rnd()>.55)){
          const c=a*cut;
          subdivide(u,v,c-3,b,level+1);subdivide(u+c+3,v,a-c-3,b,level+1);
        }else{
          const c=b*cut;
          subdivide(u,v,a,c-3,level+1);subdivide(u,v+c+3,a,b-c-3,level+1);
        }
      }
      if(key==='CPU'||key==='GPU'){
        const nx=key==='CPU'?2:4,ny=key==='CPU'?2:3;
        for(let i=0;i<nx;i++)for(let j=0;j<ny;j++){
          const u=x+i*dx/nx,v=y+j*dy/ny;
          subdivide(u+5,v+5,dx/nx-10,dy/ny-10,0);
          g.strokeStyle=palettes[idx][2];g.lineWidth=3;g.strokeRect(u+2,v+2,dx/nx-4,dy/ny-4);
        }
      }else subdivide(x,y,dx,dy,0);
    }
    for(let i=0;i<4;i++){
      for(let p=0;p<8;p++)fill(g,0,5*p,n,pick([1.4,2.2,3.1]),'#add9ff85');
      for(let x=0;x<n;x+=20)fill(g,x,0,13,14,'#fce8bd');
      g.translate(n,0);g.rotate(Math.PI/2);
    }
    fill(g,0,0,n,n,grad(g,0,0,n,n*.5,'#011345ce','#404dd53d','#1c214ca2','#1d25552d','#103034a1'));
    g.globalCompositeOperation='lighter';
    fill(g,0,0,n,n,grad(g,0,0,n*.9,n*.2,'#00eaff1a','#8024fd42','#556eff12','#4ddbbb19'));
    g.globalCompositeOperation='source-over';
  }
  function substrate(g,n){
    fill(g,0,0,n,n,grad(g,0,0,n,n,'#182435','#0a1e2d','#1a3445','#0c1931'));
    for(let i=0;i<4;i++){
      for(let j=0;j<200;j++){
        const x=j*n/200;
        const y=10+rnd()*40,t=40+rnd()*180;
        const d=x<n/2?1:-1;
        line(g,[[x,y],[x,t],[x+d*64,t+64],[x+d*64,435]],pick(['#879add42','#406777','#a1d6ce99','#2f575d']),2);
        fill(g,x-2,y,4,4,'#73c7bc');
      }
      for(let j=0;j<66;j++){
        const x=40+j*(n-80)/66,y=12;
        fill(g,x,y,16,24,grad(g,x,y,x+18,y+29,'#f6deb7','#845c47','#f2cb9f'));
        if(j%8<6){
          const p=grad(g,x,0,x+16,0,'#536576','#c9dae4','#606882');
          for(let h=55;h<130;h+=46){
            fill(g,x-1,h,19,39,'#040817');
            fill(g,x,h,17,34,p);fill(g,x,h+9,17,17,pick(['#71677a','#0d2546','#303953']));
          }
        }
      }
      for(let j=0;j<6;j++)line(g,[[0,3+j*6],[n,3+j*6]],'#acd6fb74',1);
      g.translate(n,0);g.rotate(Math.PI/2);
    }
  }
  function contacts(g,n){
    fill(g,0,0,n,n,'#131e35');
    for(let j=0;j<62;j++)for(let i=0;i<62;i++){
      const dx=n/62,x=dx*(i+.5),y=dx*(j+.5);
      if(i>7&&j>7&&i<54&&j<54&&rnd()>.28)continue;
      const r=dx*.29;
      g.beginPath();g.arc(x,y,r,0,TAU);
      g.fillStyle=grad(g,x-r,y-r,x+r,y+r,'#304a5a','#fdcb87','#fff0c5','#633549');
      g.fill();
    }
  }
  const get=name=>layer(name,name==='die'?1600:1400,{die,substrate,contacts}[name]);
  function map(canvas,labels){
    const g=canvas.getContext('2d');
    g.drawImage(get('die'),0,0,canvas.width,canvas.height);
    labels.innerHTML=units.map(([name,l,t,w,h])=>'<span data-block="'+name+'" style="left:'+l+'%;top:'+t+'%;width:'+w+'%;height:'+h+'%">'+name+'</span>').join('');
  }
  function polygon(g,pts,color,stroke,weight=1){
    g.beginPath();for(const pt of pts)g.lineTo(...pt);
    g.closePath();g.fillStyle=color;g.fill();
    if(stroke){g.lineWidth=weight;g.strokeStyle=stroke;g.stroke()}
  }
  function scene(canvas,t,rx,ry,reveal=1){
    const id=canvas.id, close=id==='closeArt',sep=id==='layers';
    const g=canvas.getContext('2d');
    const w=sep?630:close?1013:1040,h=sep?560:close?958:900;
    g.setTransform(canvas.width/w,0,0,canvas.height/h,0,0);g.clearRect(0,0,w,h);
    const ang=(sep?.44:close?.77:.57)+.065*Math.sin(t*.37)+rx*.17;
    const c=Math.cos(ang),s=Math.sin(ang), elev=(sep?.408:close?.74:.59)+.022*Math.sin(t*.27)+ry*.08;
    const cx=sep?316:close?474:512,cy=(sep?413:close?513:586)+Math.sin(t*.82)*6;
    const scale=sep?.565:close?1.035:1;
    const project=(x,y,z)=>[cx+scale*(x*c-y*s),cy+scale*((x*s+y*c)*elev-z*Math.sqrt(1-elev*elev))];
    const plane=(z,width)=>[[-width,-width],[width,-width],[width,width],[-width,width]].map(([x,y])=>project(x,y,z));
    const tint=sep?'#ffad78':'#45ffe0';
    function tile(z,a,th,texture,edge,shade=1){
      const p=plane(z,a),q=plane(z-th,a);
      for(let i=1;i<=2;i++){
        const left=i===2;
        const u=p[i],v=p[i+1];
        polygon(g,[u,v,q[i+1],q[i]],grad(g,...u,...v,...(left?['#36495c','#101e30','#536977','#0c1422']:['#192639','#7486a7','#253649','#354b73','#0a1423'])),edge+'97',1);
        const side=(k,b)=>project(...(left?[-k,a,z-b]:[a,k,z-b]));
        for(let k=2;k<th;k+=3.3)line(g,[side(-a,k),side(a,k)],k%2>1?'#000a1fcc':'#c2ecff5c',1.6);
        if(th>12){
          for(let k=-a;k<a;k+=5)line(g,[side(k,2),side(k,th-2)],'#bcf2ff46',1);
        }
      }
      g.save();g.translate(...p[0]);
      g.transform((p[1][0]-p[0][0]),(p[1][1]-p[0][1]),(p[3][0]-p[0][0]),(p[3][1]-p[0][1]),0,0);
      g.drawImage(get(texture),0,0,1,1);
      if(shade<1){g.globalAlpha=1-shade;fill(g,0,0,1,1,'#040f19');g.globalAlpha=1}
      g.globalCompositeOperation='lighter';
      const off=(Math.sin(t*.44)+1)*.73-.35;
      fill(g,0,0,1,1,grad(g,off-.37,.1,off+.34,.44,'#708de500','#6983ed09','#bbd5ff48','#7acbff22','#887aff00'));
      g.restore();
      polygon(g,p,'#00000000',edge,sep?1.2:1.8);
      line(g,[p[3],p[2],p[1]],'#f2feffcc',.8);
    }
    function pins(low,high,size,num,color){
      for(let i=0;i<4;i++){
        const pt=(k,z)=>project(...[[-size,k,z],[size,k,z],[k,-size,z],[k,size,z]][i]);
        const step=2*size/(num+1);
        for(let n=1;n<=num;n++){
          const d=-size+n*step;
          if(n%11===0)continue;
          const hot=n%13===1;
          const [x,y]=pt(d,low),[u,v]=pt(d,high);
          line(g,[[x,y],[u,v]],grad(g,x,y,u,v,color+'04',color+(hot?'ba':'39'),color+'1c'),hot?1.5:.8);
          if(hot){
            const progress=(t*.53+i*.27+n*.45)%1;
            const py=y+(v-y)*progress;
            fill(g,x-.8,py,1.65,5,'#eaffff');glow(g,x,py,9,13,color,.65);
          }
        }
      }
    }
    // Backlit connections around the package and soft shadows between layers.
    if(!sep){
      glow(g,cx,cy-178,480,353,'#184897',.38);
      for(let side=0;side<4;side++)for(let k=0;k<60;k++){
        const a=-310+k*10.3,b=375+((k*79)%189),d=(a>0?1:-1)*(70+k%8*7);
        const f=(r,v)=>project(...[[v,r,-40],[-r,v,-40],[v,-r,-40],[r,v,-40]][side]);
        const arr=[f(260,a),f(b,a),f(b+Math.abs(d),a+d),f(1200,a+d)];
        const color=side%2===1?'#6e9fff':'#48ffe2';
        const hot=k%9===0;
        line(g,arr,color+(hot?'55':'1a'),hot?1.36:.72);
        if(hot){
          const u=(t*.26+side*.41+k*.08)%1;
          const [x,y]=f(320+u*500,a+(u*500+320>b+Math.abs(d)?d:u*500+320<b?0:Math.sign(d)*(u*500+320-b)));
          glow(g,x,y,8,6,color,.85);fill(g,x-1,y-1,2,2,'#ccfeff');
        }
      }
      for(let i=0;i<140;i++){
        const x=cx+Math.cos(i*79)*((i*193)%624), y=(h*2+i*137-t*5)%h;
        const r=.66+.38*Math.cos(i*2.1+t*1.2);
        fill(g,x,y,r*2,r*2,i%2?'#b9f5ff73':'#7ba0ff80');
      }
    }
    // Separate the package at the opening, then bring it together at the close.
    const amount=close?1-reveal:reveal;
    const lift=sep?45+135*amount:4+amount*(84+9*Math.sin(t*.91));
    const core=lift+(sep?65+221*amount:54+amount*(120+11*Math.cos(t*.71)));
    if(!sep){
      g.save();g.shadowColor='#040510';g.shadowBlur=42;
      polygon(g,plane(-34,316),'#030810');g.restore();
      tile(-20,312,14,'contacts','#97aceb',.5);
    }
    tile(0,316,18,'substrate',tint,.96);
    if(!close){
      glow(g,cx,cy-44,360,144,sep?'#ff7555':'#00ffcf',.25);
      pins(2,lift-12,267,39,sep?'#ffa370':'#4bffdd');
    }
    tile(lift,sep?304:280,13,'contacts','#ac98ff',.77);
    if(!close){
      glow(g,cx,cy-lift*.87,345,170,'#6640ff',.42);
      pins(lift,core-19,238,51,'#8d83ff');
      const under=plane(core-15,246);
      for(let i=1;i<3;i++)line(g,[under[i],under[i+1]],'#83acff',6);
    }
    tile(core,sep?303:251,17,'die','#88ffe3');
    // A travelling specular flare on the active rim.
    const edge=plane(core,sep?303:251);
    const step=t*.22+.7,u=step%1,i=(Math.floor(step)%2)+1;
    const X=edge[i][0]*(1-u)+edge[i+1][0]*u,Y=edge[i][1]*(1-u)+edge[i+1][1]*u;
    for(const [r,b,op] of [[88,3,.8],[22,22,.96],[85,55,.23]])glow(g,X,Y,r,b,'#55e9ff',op);
    if(!sep){
      const lid=plane(core+(close?9:25),close?266:259);
      polygon(g,lid,grad(g,...lid[0],...lid[2],'#cadcff44','#718aff0c','#41edff0a','#96eeff3e'),'#b7eaff7e',1.4);
      for(const [x,y] of lid)glow(g,x,y,12,10,'#79fff4',.9);
    }
  }
  return {map,scene,die:()=>get('die'),units};
})();
