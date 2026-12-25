// How fast each core is and where a busy thread runs.
// usage: osascript -l JavaScript bench-cores.js SECONDS QOS   (QOS 33 user-interactive, 21 default)
// cpu5 is the Cortex-X4, cpu1-4 are A720, cpu0 is the A520.
ObjC.import('Foundation'); ObjC.bindFunction('pthread_cpu_number_np',['int',['void *']]);
ObjC.bindFunction('pthread_set_qos_class_self_np',['int',['unsigned int','int']]);
const M=$.NSMutableData.dataWithLength(8);
const B64='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
function cpu(){$.pthread_cpu_number_np(M.mutableBytes);const s=ObjC.unwrap(M.base64EncodedStringWithOptions(0));return B64.indexOf(s[0])*4+(B64.indexOf(s[1])>>4);}
function w(){let x=0;for(let i=0;i<400000;i++)x=(x*31+i)|0;return x;}
function run(a){const q=$.pthread_set_qos_class_self_np(+a[1],0);for(let k=0;k<30;k++)w();const T={};const end=Date.now()+(+a[0])*1000;let sw=0,last=-1;
 while(Date.now()<end){const c=cpu(),s=Date.now();w();w();const d=Date.now()-s;const c2=cpu();if(c!==last){sw++;last=c;}if(c===c2){(T[c]=T[c]||[]).push(d);}}
 return Object.keys(T).map(function(c){const v=T[c].sort(function(x,y){return x-y;});return 'cpu'+c+': n='+v.length+' min '+v[0]+' med '+v[v.length>>1]+' ms';}).join(' | ')+'  switches '+sw;}
