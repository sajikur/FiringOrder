// Fa girare il simulatore e prepara i blocchi audio; il cronometro lavora sul tempo simulato.
let e,port,specs,cur=0,next=-1,ped={gas:0,brake:0,clutch:0},opt={auto:1,trac:1,pilot:0,mute:0},tr,prev=0,rec=null,ready=false,wait=0,first=true;
const nuovo=()=>({armed:false,run:false,clean:false,t:0,d:0,tV:0,t4:0});
onmessage=async m=>{const d=m.data;
 if(d.c==='init'){port=d.port;const imp={};for(const i of WebAssembly.Module.imports(d.mod))(imp[i.module]??={})[i.name]=()=>0;
  e=(await WebAssembly.instantiate(d.mod,imp)).exports;if(e._initialize)e._initialize();let p=e.fo_init(),q=p;const u=new Uint8Array(e.memory.buffer);while(u[q])q++;specs=JSON.parse(String.fromCharCode(...u.slice(p,q)));
  tr=nuovo();port.onmessage=x=>{if(ready)render(x.data);else wait+=x.data};postMessage({specs});return}
 if(d.c==='sel'){next=d.i;if(first){first=false;scegli();ready=true;render(wait);wait=0}}
 else if(d.c==='ped')ped=d.v;else if(d.c==='opt'){if(d.v.pilot!==opt.pilot&&ready)e.fo_neutral();opt=d.v}
 else if(d.c==='shift'){if(e.fo_shift(d.d)===2)postMessage({veloce:1})}
 else if(d.c==='ign')e.fo_ignition();else if(d.c==='set')e.fo_set(d.mic,d.vol);
 else if(d.c==='rec'){if(d.on)rec=[];else{fuori();rec=null;postMessage({recFine:1})}}};
function scegli(){e.fo_select(cur=next);next=-1;tr=nuovo();prev=0}
function fuori(){if(!rec||!rec.length)return;const n=rec.reduce((a,b)=>a+b.length,0),o=new Int16Array(n);let k=0;for(const b of rec){o.set(b,k);k+=b.length}rec=[];postMessage({pcm:o.buffer},[o.buffer])}
function render(n){let T;
 for(let b=0;b<n;b++){e.fo_render(ped.gas,ped.brake,ped.clutch,opt.auto,opt.trac,opt.pilot,opt.mute);
  const o=new Float32Array(e.memory.buffer,e.fo_out(),1024).slice();T=new Float64Array(e.memory.buffer,e.fo_tel(),17).slice();
  if(next>=0){for(let i=0;i<1024;i++)o[i]*=1-(i>>1)/512;}
  if(rec){const p=new Int16Array(1024);for(let i=0;i<1024;i++)p[i]=Math.max(-1,Math.min(1,o[i]))*32767;rec.push(p);if(rec.length>47)fuori()}
  port.postMessage(o,[o.buffer]);crono(T);if(next>=0)scegli()}
 if(T)postMessage({T,tr,cur})}
function crono(T){const s=specs[cur],v=T[5],dt=512/48000;if(s.prop)return;const goal=s.vmax>=120?100:s.vmax>=90?60:30;
 if(v<.5){if(!tr.armed){tr.armed=true;tr.run=false}}else if(tr.armed){tr=nuovo();tr.run=true;tr.clean=!opt.pilot}
 if(tr.run){if(opt.pilot)tr.clean=false;tr.t+=dt;tr.d+=v/3.6*dt;if(!tr.tV&&v>=goal)tr.tV=tr.t-dt*(v>prev?(v-goal)/(v-prev):0);
  if(!tr.t4&&tr.d>=400){tr.t4=tr.t-(tr.d-400)/(v/3.6);tr.run=false}if(tr.t>90)tr.run=false}prev=v}
