// Dashboard page. Everything from the mesh is shown with textContent (never innerHTML), and the
// Content-Security-Policy only allows these same-origin files, so mesh names can't inject script.
#pragma once

static const char WEB_INDEX[] = R"HX(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Hoptics P4 Console</title><link rel="stylesheet" href="/app.css"></head>
<body>
<header><b>HOPTICS</b> <span id="hname"></span><button id="logout" hidden>Sign out</button></header>
<main>
<section id="login" class="card" hidden>
 <h2>Sign in</h2>
 <p>Enter the access code shown on the device under <b>Settings &rarr; Wi-Fi and web</b>.</p>
 <form id="lf"><input id="code" autocomplete="off" autocapitalize="characters" spellcheck="false" maxlength="16" placeholder="XXXXX-XXXXX"><button>Sign in</button></form>
 <p id="lmsg" class="msg"></p>
</section>
<section id="dash" hidden>
 <div class="grid">
  <div class="card"><h3>Node</h3><pre id="node"></pre></div>
  <div class="card"><h3>Radio</h3><pre id="radio"></pre></div>
  <div class="card"><h3>GPS</h3><pre id="gps"></pre></div>
  <div class="card"><h3>System</h3><pre id="sys"></pre></div>
 </div>
 <div class="card"><h3>Firmware update</h3>
  <p>Pick a Hoptics P4 app file (<code>hoptics_p4.bin</code>). After it uploads, someone must tap <b>Install</b> on the device screen. If the new version fails to start, the device goes back to the old one by itself.</p>
  <input type="file" id="fw" accept=".bin"> <button id="up">Upload</button> <button id="cancel" hidden>Cancel</button>
  <progress id="prog" max="100" value="0" hidden></progress><p id="omsg" class="msg"></p>
 </div>
 <div class="card"><h3>Live packets</h3><table><thead><tr><th>Age</th><th>Dir</th><th>Type</th><th>Hops</th><th>Via</th><th>RSSI</th><th>SNR</th><th>Bytes</th></tr></thead><tbody id="pk"></tbody></table></div>
 <div class="card"><h3>Contacts</h3><table><thead><tr><th>Name</th><th>Type</th><th>Hops</th><th>Heard</th></tr></thead><tbody id="ct"></tbody></table></div>
</section>
</main>
<script src="/app.js"></script>
</body></html>
)HX";

static const char WEB_CSS[] = R"HX(body{margin:0;background:#0b0f14;color:#d8e1ea;font:15px system-ui,sans-serif}
header{background:#0e151d;padding:12px 16px;display:flex;gap:12px;align-items:center}header b{color:#22d3ee;font-size:20px}
header button{margin-left:auto}main{padding:16px;max-width:1100px;margin:auto}
.card{background:#121a24;border:1px solid #1f2c3a;border-radius:12px;padding:14px;margin-bottom:14px}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(240px,1fr));gap:14px}.grid .card{margin:0}
h2,h3{margin:0 0 8px;color:#7a8a9a;font-size:14px;letter-spacing:.05em;text-transform:uppercase}
pre{margin:0;font:14px ui-monospace,monospace;white-space:pre-wrap}
table{width:100%;border-collapse:collapse;font:13px ui-monospace,monospace}th,td{text-align:left;padding:3px 6px;border-bottom:1px solid #1f2c3a}
th{color:#7a8a9a}input{background:#0b0f14;color:#d8e1ea;border:1px solid #1f2c3a;border-radius:8px;padding:8px}
button{background:#22d3ee;color:#0b0f14;border:0;border-radius:8px;padding:8px 14px;font-weight:600;cursor:pointer}
button:disabled{opacity:.5}progress{width:100%;margin-top:8px}.msg{color:#f59e0b;min-height:1em}code{color:#22d3ee}
)HX";

static const char WEB_JS[] = R"HX('use strict';
const $=id=>document.getElementById(id);
const H={'X-Hoptics':'1'};
let timer=null,busy=false;
function show(logged){$('login').hidden=logged;$('dash').hidden=!logged;$('logout').hidden=!logged;
 if(logged&&!timer){tick();timer=setInterval(tick,2000);} if(!logged&&timer){clearInterval(timer);timer=null;}}
function row(tb,cells){const tr=document.createElement('tr');for(const c of cells){const td=document.createElement('td');td.textContent=c;tr.appendChild(td);}tb.appendChild(tr);}
function ago(s){if(s<0)return'-';if(s<90)return s+'s';if(s<5400)return Math.floor(s/60)+'m';if(s<172800)return Math.floor(s/3600)+'h';return Math.floor(s/86400)+'d';}
async function tick(){
 if(busy)return;
 let r;try{r=await fetch('/api/status',{cache:'no-store'});}catch(e){return;}
 if(r.status===401){show(false);return;}
 const s=await r.json();
 $('hname').textContent=s.name||'';
 $('node').textContent=`${s.name||'(unnamed)'}\nID ${s.id}\nVersion ${s.ver}\nUp ${Math.floor(s.up/3600)}h ${Math.floor(s.up/60)%60}m`;
 const R=s.radio;$('radio').textContent=`${R.ok?'SMF':'RADIO NOT FOUND'} ${R.freq} MHz / ${R.bw} kHz / SF${R.sf} / CR${R.cr}, ${R.pwr} dBm\nReceived ${R.rx}  Sent ${R.tx}  Errors ${R.err}\nNoise floor ${R.noise} dBm\nAirtime ${R.air.toFixed(2)}%`;
 const G=s.gps;$('gps').textContent=G.fix?`Fix, ${G.sats} satellites, HDOP ${G.hdop.toFixed(1)}\n${G.lat.toFixed(5)}, ${G.lon.toFixed(5)}`:`No fix (${G.sats} satellites)`;
 $('sys').textContent=`Wi-Fi ${s.wifi.ssid} ${s.wifi.ip}\nRunning ${s.app.run}, next update to ${s.app.next}\nFree RAM ${Math.round(s.heap.int/1024)} KB, PSRAM ${Math.round(s.heap.ps/1024)} KB`;
 const pk=$('pk');pk.replaceChildren();for(const p of s.packets)row(pk,[ago(p.age),p.tx?'TX':'RX',p.type,p.hops,p.via||'-',p.tx?'':p.rssi.toFixed(0),p.tx?'':p.snr.toFixed(1),p.len]);
 const ct=$('ct');ct.replaceChildren();for(const c of s.contacts)row(ct,[c.name,c.type,c.hops===255?'flood':c.hops,ago(c.heard)]);
 ota(s.ota);
}
function ota(o){const m=$('omsg'),c=$('cancel');c.hidden=true;
 if(!o)return;
 if(o.state===1){m.textContent=`Receiving... ${o.pct}%`;}
 else if(o.state===2){m.textContent=`Version ${o.ver} uploaded and checked. Tap Install on the device screen to finish.`;c.hidden=false;}
 else if(o.state===3){m.textContent=`Installing ${o.ver}: the device is restarting.`;}
 else if(o.state===4){m.textContent='Update failed: '+o.note;}
 $('up').disabled=(o.state===1||o.state===2||o.state===3);}
$('lf').addEventListener('submit',async e=>{e.preventDefault();$('lmsg').textContent='';
 const r=await fetch('/api/login',{method:'POST',headers:H,body:$('code').value.trim()});
 const j=await r.json().catch(()=>({}));
 if(r.ok){$('code').value='';show(true);}else $('lmsg').textContent=j.wait?`Wrong code. Try again in ${j.wait} s.`:'Wrong code.';});
$('logout').addEventListener('click',async()=>{await fetch('/api/logout',{method:'POST',headers:H});show(false);});
$('cancel').addEventListener('click',()=>fetch('/api/ota/cancel',{method:'POST',headers:H}).then(tick));
$('up').addEventListener('click',()=>{const f=$('fw').files[0];if(!f){$('omsg').textContent='Choose the .bin file first.';return;}
 const x=new XMLHttpRequest();x.open('POST','/api/ota');x.setRequestHeader('X-Hoptics','1');x.setRequestHeader('Content-Type','application/octet-stream');
 const pr=$('prog');pr.hidden=false;pr.value=0;$('up').disabled=true;busy=true;
 x.upload.onprogress=e=>{if(e.lengthComputable)pr.value=Math.round(100*e.loaded/e.total);};
 x.onload=()=>{busy=false;pr.hidden=true;let j={};try{j=JSON.parse(x.responseText);}catch(e){}$('omsg').textContent=j.msg||('Upload failed ('+x.status+')');tick();};
 x.onerror=()=>{busy=false;pr.hidden=true;$('up').disabled=false;$('omsg').textContent='Upload interrupted.';};
 x.send(f);});
fetch('/api/status',{cache:'no-store'}).then(r=>show(r.ok)).catch(()=>show(false));
)HX";
