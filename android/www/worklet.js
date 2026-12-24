registerProcessor('fo',class extends AudioWorkletProcessor{constructor(){super();this.q=[];this.i=0;this.att=0;this.l=0;this.port.onmessage=m=>{this.p=m.data;this.p.onmessage=x=>{this.q.push(x.data);this.att--}}}
process(_,[o]){const L=o[0],R=o[1]||o[0];for(let k=0;k<L.length;k++){const b=this.q[0];if(!b){this.l*=.995;L[k]=R[k]=this.l;continue}L[k]=b[this.i*2];R[k]=b[this.i*2+1];this.l=L[k];if(++this.i===512){this.i=0;this.q.shift()}}
if(this.p){const n=6-this.q.length-this.att;if(n>0){this.att+=n;this.p.postMessage(n)}}return true}});
