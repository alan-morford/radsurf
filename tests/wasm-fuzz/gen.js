// random integer modules, with what V8 makes of them
const fs=require('fs');let seed=+process.argv[2]||1,N=+process.argv[3]||500;
function R(n){seed=(Math.imul(seed,1103515245)+12345)>>>0;let x=seed;x^=x>>>15;x=Math.imul(x,0x2c1b3c6d)>>>0;x^=x>>>12;return (x>>>0)%n}
const pick=a=>a[R(a.length)];
function u(n){let o=[];n=n>>>0;do{let b=n&127;n>>>=7;if(n)b|=128;o.push(b)}while(n);return o}
function sl(v){v=BigInt(v);let o=[];for(;;){let b=Number(v&127n);v>>=7n;if((v===0n&&!(b&64))||(v===-1n&&(b&64))){o.push(b);return o}o.push(b|128)}}
const I=0x7f,L=0x7e;
const vec=a=>[...u(a.length),...a.flat()], sec=(i,b)=>[i,...u(b.length),...b];
const c32=()=>{let k=R(10);return k<4?R(20)-3:k<6?(1<<R(32)):k<7?pick([-1,0x7fffffff,-0x80000000,65535,65536,96,328,320,1024,255,-16]):k<8?R(65536):(R(65536)<<16|R(65536))|0};
const c64=()=>{let k=R(8);return k<3?BigInt(R(70)-3):k<4?BigInt.asIntN(64,1n<<BigInt(R(64))):k<5?pick([-1n,0x7fffffffffffffffn,-0x8000000000000000n,0xffffffffn,0x100000000n]):BigInt.asIntN(64,(BigInt(R(65536)*65536+R(65536))<<32n)|BigInt(R(65536)*65536+R(65536)))};
let types=[];function ty(p,r){let k=JSON.stringify([p,r]),i=types.findIndex(t=>t.k===k);if(i<0){i=types.length;types.push({k,p,r})}return i}
let F,G,cur;
function ex(t,d){ // an expression of type t
 let c=cur; if(--c.budget<0)d=0;
 if(d<=0||R(6)==0){let ls=[];c.loc.forEach((x,i)=>{if(x==t)ls.push(i)});
  if(ls.length&&R(4))return [0x20,...u(pick(ls))];
  if(R(6)==0)return t==I?[0x23,...u(R(2))]:[0x23,...u(2+R(2))];
  return t==I?[0x41,...sl(c32())]:[0x42,...sl(c64())]}
 d--;let k=R(26);
 if(k<10)return t==I?[...ex(I,d),...ex(I,d),pick([0x6a,0x6b,0x6c,0x71,0x72,0x73,0x74,0x75,0x76,0x77,0x78,0x6a,0x71])]
                    :[...ex(L,d),...ex(L,d),pick([0x7c,0x7d,0x7e,0x83,0x84,0x85,0x86,0x87,0x88,0x89,0x8a])];
 if(k==10)return t==I?[...ex(I,d),0x41,...sl(c32()),pick([0x6e,0x70,0x6e,0x70,0x6d,0x6f,0x74,0x75,0x76,0x77,0x78])]
                     :[...ex(L,d),0x42,...sl(R(70)),pick([0x86,0x87,0x88,0x89,0x8a])];
 if(k==11&&R(3)==0)return t==I?[...ex(I,d),...ex(I,d),0x41,1,0x72,pick([0x6d,0x6e,0x6f,0x70])]:[...ex(L,d),...ex(L,d),0x42,1,0x84,pick([0x7f,0x80,0x81,0x82])];
 if(k==11)return t==I?[...ex(I,d),...ex(I,d),0x41,...sl(c32()),0x6e+0,0x6a]:[...ex(L,d),0x42,...sl(32),pick([0x86,0x87,0x88,0x89,0x8a])];
 if(k<14)return t==I?(R(2)?[...ex(I,d),...ex(I,d),0x46+R(10)]:[...ex(L,d),...ex(L,d),0x51+R(10)]):[...ex(I,d),pick([0xac,0xad])];
 if(k==14)return t==I?pick([[...ex(I,d),0x45],[...ex(L,d),0x50],[...ex(L,d),0xa7],[...ex(I,d),pick([0x67,0x68,0x69,0xc0,0xc1])]]):[...ex(L,d),pick([0x79,0x7a,0x7b,0xc2,0xc3,0xc4])];
 if(k<18){let ops=t==I?[[0x28,2],[0x2c,0],[0x2d,0],[0x2e,1],[0x2f,1]]:[[0x29,3],[0x30,0],[0x31,0],[0x32,1],[0x33,1],[0x34,2],[0x35,2]];let o=pick(ops);
  let a=R(5)?[...ex(I,d),0x41,...sl(pick([255,1023,0xfff8])),0x71]:R(12)?[0x41,...sl(R(65000))]:ex(I,d);
  return [...a,o[0],o[1],...u(R(20)?R(400):R(70000))]}
 if(k<20)return [...ex(t,d),...ex(t,d),...ex(I,d),0x1b];
 if(k==20){let ls=[];c.loc.forEach((x,i)=>{if(x==t&&!c.ro.has(i))ls.push(i)});if(ls.length)return [...ex(t,d),0x22,...u(pick(ls))]}
 if(k==21&&c.i>0){let g=R(c.i),f=F[g];if(f.r==t){c.budget-=5;return [...f.p.flatMap(q=>ex(q,d)),0x10,...u(g)]}}
 if(k==22&&c.i>0){let cand=F.slice(0,c.i).filter(f=>f.r==t);if(cand.length){let f=pick(cand);return [...f.p.flatMap(q=>ex(q,d)),...(R(8)?[0x41,...sl(F.indexOf(f))]:R(2)?[0x41,...sl(R(c.i))]:[0x41,30]),0x11,...u(f.t),0]}}
 if(k==23){c.lab.push(t);let a=[...st(1,d),...ex(t,d)];c.lab.pop();return [0x02,t,...a,0x0b]}
 if(k==24){let q=ex(I,d);c.lab.push(t);let a=[...st(1,d),...ex(t,d)],b=[...st(1,d),...ex(t,d)];c.lab.pop();return [...q,0x04,t,...a,0x05,...b,0x0b]}
 if(k==25){let m=[];c.lab.forEach((x,i)=>{if(x===t)m.push(c.lab.length-1-i)});if(m.length)return [...ex(t,d),...ex(I,d),0x0d,...u(pick(m))]}
 return ex(t,d)}
function st(n,d){let o=[];while(n--)o.push(...s1(d));return o}
function s1(d){let c=cur;if(c.budget<0)return[];let k=R(20);
 if(k<6){let ls=[];c.loc.forEach((x,i)=>{if(!c.ro.has(i))ls.push(i)});if(ls.length){let i=pick(ls);return [...ex(c.loc[i],d),0x21,...u(i)]}}
 if(k<9){let o=pick([[0x36,2,I],[0x37,3,L],[0x3a,0,I],[0x3b,1,I],[0x3c,0,L],[0x3d,1,L],[0x3e,2,L]]);return [...ex(I,d),0x41,...sl(pick([255,1023,0xfff8])),0x71,...ex(o[2],d),o[0],o[1],...u(R(30)?R(400):R(70000))]}
 if(k==9){let g=R(4);return [...ex(g<2?I:L,d),0x24,g]}
 if(k==10)return [...ex(pick([I,L]),d),0x1a];
 if(k<13&&d>0){let q=ex(I,d);c.lab.push(0);let a=st(1+R(2),d-1),b=R(2)?[0x05,...st(1,d-1)]:[];c.lab.pop();return [...q,0x04,0x40,...a,...b,0x0b]}
 if(k<15&&d>0&&c.loops<3&&c.ctr.length){let i=c.ctr.pop();c.loops++;c.lab.push(null);c.lab.push(0);let a=st(1+R(3),d-1);c.lab.pop();c.lab.pop();c.loops--;c.ctr.push(i);
  return [0x41,...sl(1+R(9)),0x21,...u(i),0x03,0x40,0x02,0x40,...a,0x0b,0x20,...u(i),0x41,1,0x6b,0x22,...u(i),0x0d,0,0x0b]}
 if(k<17){let m=[];c.lab.forEach((x,i)=>{if(x===0)m.push(c.lab.length-1-i)});if(m.length)return R(4)?[...ex(I,d),0x0d,...u(pick(m))]:R(2)?[0x0c,...u(pick(m))]:[...ex(I,d),0x41,7,0x71,0x0e,...vec(Array.from({length:R(9)},()=>u(pick(m)))),...u(pick(m))]}
 if(k==17&&d>0){c.lab.push(0);let a=st(2,d-1);c.lab.pop();return [0x02,0x40,...a,0x0b]}
 if(k==18&&R(6)==0)return R(5)?[...ex(c.r,d),0x0f]:[0x00];
 if(k==19&&R(3)==0)return [0x3f,0,0x24,0];
 return []}
let out=[],exp=[];
for(let n=0;n<N;n++){types=[];F=[];let nf=2+R(6),bodies=[];
 for(let i=0;i<nf;i++){let p=Array.from({length:R(3)==0?1:R(5)},()=>R(3)?I:L),r=R(3)?I:L;let f={p,r,t:ty(p,r)};
  let nl=R(R(4)?8:14),loc=[...p,...Array.from({length:nl},()=>R(3)?I:L)],ctr=[],ro=new Set;for(let q=0;q<3;q++){ro.add(loc.length);ctr.push(loc.length);loc.push(I)}
  cur={i,loc,ro,ctr,lab:[r],r,budget:R(4)?60:250,loops:0};F.push(f);
  let code;
  if(R(4)==0&&p.length==1&&p[0]==I&&r==I){let b=[0x20,0,0x41,...sl(R(500)),pick([0x71,0x6a,0x72]),0x41,...sl(1+R(400)),pick([0x70,0x6c,0x6e]),0x20,0,0x73,...(R(2)?[0x41,...sl(1023),0x71,0x28,2,...u(R(300))]:[])];bodies.push([...u(b.length+2),0,...b,0x0b]);continue}
  code=[...st(R(7),3),...ex(r,4)];
  let l=vec(loc.slice(p.length).map(x=>[1,x]));let b=[...l,...code,0x0b];bodies.push([...u(b.length),...b])}
 let bytes=Uint8Array.from([0,97,115,109,1,0,0,0,...sec(1,vec(types.map(t=>[0x60,...vec(t.p.map(x=>[x])),1,t.r]))),...sec(3,vec(F.map(f=>u(f.t)))),...sec(4,[1,0x70,0,30]),...sec(5,[1,0,1]),
  ...sec(6,vec([[I,1,0x41,...sl(5),0x0b],[I,1,0x41,...sl(-77),0x0b],[L,1,0x42,...sl(99999999999n),0x0b],[L,1,0x42,...sl(-3n),0x0b]])),
  ...sec(7,vec([[1,109,2,0],...F.map((f,i)=>[1,65+i,0,i]),...[0,1,2,3].map(i=>[1,48+i,3,i])])),...sec(9,[1,0,0x41,0,0x0b,...vec(F.map((f,i)=>u(i)))]),...sec(10,vec(bodies))]);
 let m;try{m=new WebAssembly.Module(bytes)}catch(e){console.error('gen',n,e.message);process.exit(1)}
 let x=new WebAssembly.Instance(m).exports,calls=[],mem=new Uint32Array(x.m.buffer);
 for(let q=0;q<10;q++){let i=q<nf?nf-1-q:R(nf),a=F[i].p.map(t=>t==I?c32():c64()),r;try{r=x[String.fromCharCode(65+i)](...a);r=BigInt.asUintN(F[i].r==I?32:64,BigInt(r)).toString(16)}catch(e){if(!(e instanceof WebAssembly.RuntimeError))throw e;r='T'}
  let h=0;for(let z=0;z<mem.length;z++)h=(Math.imul(h,31)+mem[z])>>>0;
  h=h.toString(16)+','+[0,1,2,3].map(g=>BigInt.asUintN(g<2?32:64,BigInt(x[g].value)).toString(16));
  calls.push([i,a.map((v,z)=>BigInt.asUintN(F[i].p[z]==I?32:64,BigInt(v)).toString(16)),r+' '+h])}
 let hd=Buffer.alloc(4);hd.writeUInt32LE(bytes.length);out.push(hd,Buffer.from(bytes),Buffer.from(calls.length+'\n'+calls.map(c=>String.fromCharCode(65+c[0])+' '+c[1].length+' '+c[1].join(' ')+' = '+c[2]).join('\n')+'\n'))}
let hd=Buffer.alloc(4);hd.writeUInt32LE(N);fs.writeFileSync(process.argv[4]||'t.bin',Buffer.concat([hd,...out]));
