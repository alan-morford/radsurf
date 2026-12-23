// closures that outlive a suspended async frame which is garbage
globalThis.keep=[];
function mk(i){
  let me={};
  async function f(){ let inner=()=>[i]; let o={x:i,inner}; o.self=o; keep.push(()=>inner()[0]+o.x); await new Promise(()=>{}); return o; }
  me.p=f(); me.p.me=me;
  function* g(){ let big={v:i}; big.s=big; keep.push(()=>big.v); yield 1; return big }
  let it=g(); it.next(); it.self=it; big2=it; 
  async function* ag(){ let z={v:i}; z.z=z; keep.push(()=>z.v); yield z; await new Promise(()=>{}) } let a=ag(); a.next(); a.self=a;
}
var big2;
for(let r=0;r<40;r++){ keep.length=0; for(let i=0;i<500;i++) mk(i); big2=null; std.gc(); for(let i=0;i<500;i++){ if(keep[3*i]()!==2*i) throw Error('bad '+i+' '+keep[3*i]()); if(keep[3*i+1]()!==i) throw Error('gen'); if(keep[3*i+2]()!==i) throw Error('ag') } }
print('OK');
