// Dashboard page. Everything from the mesh is shown with textContent (never innerHTML), and the
// Content-Security-Policy only allows these same-origin files, so mesh names can't inject script.
#pragma once

static const char WEB_INDEX[] = R"HX(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Hoptics P4 Console</title><link rel="stylesheet" href="/app.css"></head>
<body>
<header><svg width="26" height="26" viewBox="0 0 100 100" aria-hidden="true"><defs><linearGradient id="hxg" x1="0.1" y1="0.1" x2="0.9" y2="0.9"><stop offset="0" stop-color="#3ED6E0"/><stop offset="1" stop-color="#A88BF2"/></linearGradient></defs><circle cx="50" cy="50" r="43" fill="none" stroke="url(#hxg)" stroke-width="7.5"/><polyline points="22,66 40,38 58,60 78,28" fill="none" stroke="url(#hxg)" stroke-width="6.5" stroke-linecap="round" stroke-linejoin="round"/><circle cx="22" cy="66" r="8.5" fill="#3ED6E0"/><circle cx="40" cy="38" r="8.5" fill="#46E08A"/><circle cx="58" cy="60" r="8.5" fill="#5B9DF5"/><circle cx="78" cy="28" r="8.5" fill="#A88BF2"/></svg> <b>HOPTICS</b> <span id="hname"></span> <span id="stale"></span><button id="logout" hidden>Sign out</button></header>
<main>
<section id="login" class="card" hidden>
 <h2>Sign in</h2>
 <p>Enter the access code shown on the device under <b>Settings &rarr; Wi-Fi and web dashboard</b> (tap the dots to show it).</p>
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
 <div class="card"><h3>MQTT observer</h3>
  <p>Sends every packet this node hears to the servers below, like an observer repeater. Needs Wi-Fi and the clock set (GPS or internet time).</p>
  <div class="row"><label><input type="checkbox" id="m_on"> Upload packets</label> <label>Region <input id="m_iata" maxlength="4" size="5"></label></div>
  <div class="row"><label><input type="checkbox" id="m_lm"> LetsMesh analyzer-us (signs in with this node's key)</label></div>
  <pre id="m_s1"></pre>
  <div class="row"><label><input type="checkbox" id="m_con"> Custom server (e.g. SacMesh)</label></div>
  <div class="row"><input id="m_url" size="42" placeholder="mqtts://host:8883 or wss://host:443/mqtt" maxlength="127">
   <select id="m_auth"><option value="2">Username + password</option><option value="1">Node key (like LetsMesh)</option><option value="0">No sign-in</option></select></div>
  <div class="row"><input id="m_user" placeholder="username" maxlength="63" autocomplete="off"> <input id="m_pass" type="password" placeholder="password" maxlength="95" autocomplete="new-password"> <label><input type="checkbox" id="m_clr"> clear saved password</label></div>
  <button id="m_save">Save</button> <span id="m_msg" class="msg"></span>
 </div>
 <div class="card"><h3>Field tests</h3>
  <p>Coverage tests saved on the device's SD card. They hold GPS positions: they never leave the device unless you download them here.</p>
  <button id="ft_r">Refresh</button> <span id="ft_m" class="msg"></span>
  <table><thead><tr><th>File</th><th>Size</th><th></th></tr></thead><tbody id="ft"></tbody></table>
 </div>
 <div class="card"><h3>Live packets</h3><table><thead><tr><th>Age</th><th>Dir</th><th>Type</th><th>Hops</th><th>Via</th><th>RSSI</th><th>SNR</th><th>Bytes</th></tr></thead><tbody id="pk"></tbody></table></div>
 <div class="card"><h3>Contacts</h3><table><thead><tr><th>Name</th><th>Type</th><th>Hops</th><th>Heard</th></tr></thead><tbody id="ct"></tbody></table></div>
</section>
</main>
<script src="/app.js"></script>
</body></html>
)HX";

static const char WEB_CSS[] = R"HX(body{margin:0;background:#0b0f14;color:#d8e1ea;font:15px system-ui,sans-serif}
header{background:#0e151d;padding:12px 16px;display:flex;gap:12px;align-items:center}header b{color:#22d3ee;font-size:20px;letter-spacing:2px}header svg{flex:none;margin-right:-4px}
header button{margin-left:auto}#stale{color:#f2a93b;font-size:14px}main{padding:16px;max-width:1100px;margin:auto}
.card{background:#121a24;border:1px solid #1f2c3a;border-radius:12px;padding:14px;margin-bottom:14px}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(240px,1fr));gap:14px}.grid .card{margin:0}
h2,h3{margin:0 0 8px;color:#7a8a9a;font-size:14px;letter-spacing:.05em;text-transform:uppercase}
pre{margin:0;font:14px ui-monospace,monospace;white-space:pre-wrap}
table{width:100%;border-collapse:collapse;font:13px ui-monospace,monospace}th,td{text-align:left;padding:3px 6px;border-bottom:1px solid #1f2c3a}
th{color:#7a8a9a}input{background:#0b0f14;color:#d8e1ea;border:1px solid #1f2c3a;border-radius:8px;padding:8px}
button{background:#22d3ee;color:#0b0f14;border:0;border-radius:8px;padding:8px 14px;font-weight:600;cursor:pointer}
button:disabled{opacity:.5}progress{width:100%;margin-top:8px}.msg{color:#f59e0b;min-height:1em}code{color:#22d3ee}a{color:#22d3ee}.row{margin:6px 0;display:flex;gap:10px;flex-wrap:wrap;align-items:center}select{background:#0b0f14;color:#d8e1ea;border:1px solid #1f2c3a;border-radius:8px;padding:8px}
)HX";

static const char WEB_JS[] = R"HX('use strict';
const $=id=>document.getElementById(id);
const H={'X-Hoptics':'1'};
let timer=null,busy=false,inst=null,last=null;   // inst: an update waiting for its restart; last: previous status
function show(logged){$('login').hidden=logged;$('dash').hidden=!logged;$('logout').hidden=!logged;
 if(logged&&!timer){tick();mload();ftload();timer=setInterval(tick,2000);} if(!logged&&timer){clearInterval(timer);timer=null;}}
function row(tb,cells){const tr=document.createElement('tr');for(const c of cells){const td=document.createElement('td');td.textContent=c;tr.appendChild(td);}tb.appendChild(tr);}
function ago(s){if(s<0)return'-';if(s<90)return s+'s';if(s<5400)return Math.floor(s/60)+'m';if(s<172800)return Math.floor(s/3600)+'h';return Math.floor(s/86400)+'d';}
async function tick(){
 if(busy)return;
 let r;try{r=await fetch('/api/status',{cache:'no-store'});}catch(e){$('stale').textContent='Connection to the device lost, retrying...';
  if(inst&&!inst.done)$('omsg').textContent=`Installing ${inst.ver}: waiting for the device to restart...`;return;}
 $('stale').textContent='';
 if(r.status===401){if(inst&&!inst.done)$('lmsg').textContent='The device restarted to install the update. Sign in again to see the result.';show(false);return;}
 const s=await r.json();
 // a restart shows as uptime going back, a new restart count or a new version: settle a pending install
 if(last&&inst&&(s.up<last.up||(s.diag&&s.diag.boots!==last.boots)||s.ver!==last.ver))inst.done=s.ver===inst.ver?'ok':'old';
 last={up:s.up,boots:s.diag?s.diag.boots:-1,ver:s.ver};
 $('hname').textContent=s.name||'';
 $('node').textContent=`${s.name||'(unnamed)'}\nID ${s.id}\nVersion ${s.ver}\nUp ${Math.floor(s.up/3600)}h ${Math.floor(s.up/60)%60}m`;
 const R=s.radio;$('radio').textContent=`${R.ok?'SMF':'RADIO NOT FOUND'} ${R.freq} MHz / ${R.bw} kHz / SF${R.sf} / CR${R.cr}, ${R.pwr} dBm\nReceived ${R.rx}  Sent ${R.tx}  Errors ${R.err}`+(R.err?` (${R.err_weak} weak signal, ${R.err_strong} strong signal)`:``)+`\nNoise floor ${R.noise?R.noise+' dBm':'not measured yet'}\nMy airtime ${R.air.toFixed(2)}% since restart`;
 const G=s.gps;$('gps').textContent=G.fix?`Fix, ${G.sats} used of ${G.view} in view, HDOP ${G.hdop.toFixed(1)}\n${G.lat.toFixed(5)}, ${G.lon.toFixed(5)}\n${G.share?'Shared in your adverts (public)':'Not in your adverts (share GPS is off)'}`:(G.data?`Searching for a fix \u00b7 ${G.view} satellites in view`:`No GPS data (check the GPS wiring and power)`);
 $('sys').textContent=`Wi-Fi ${s.wifi.ssid} ${s.wifi.ip}\nRunning ${s.app.run}, next update to ${s.app.next}\nFree RAM ${Math.round(s.heap.int/1024)} KB (lowest ${Math.round(s.heap.int_min/1024)} KB, biggest block ${Math.round(s.heap.int_big/1024)} KB), PSRAM ${Math.round(s.heap.ps/1024)} KB`+(s.diag?`\nLast restart: ${s.diag.resets[0]||'?'} (restart #${s.diag.boots})`+(s.diag.resets.length>1?`\nBefore that: ${s.diag.resets.slice(1).join(', ')}`:'')+`\nWi-Fi drops ${s.diag.wifi_drops}, rejoins ${s.diag.rejoins}`:'');
 const pk=$('pk');pk.replaceChildren();for(const p of s.packets)row(pk,[ago(p.age),p.tx?'TX':'RX',p.type,p.hops,p.via||'-',p.tx?'':p.rssi.toFixed(0),p.tx?'':p.snr.toFixed(1),p.len]);
 const ct=$('ct');ct.replaceChildren();for(const c of s.contacts)row(ct,[c.name,c.type,c.hops===255?'flood':c.hops,ago(c.heard)]);
 ota(s);
 if(s.mqtt){const S=s.mqtt.slots,f=x=>x.on?(x.up?`Connected, ${x.sent} packets sent`:(x.note||'Connecting...')+(x.down>60?` (down ${Math.round(x.down/60)} min)`:''))+(x.drops?`, dropped ${x.drops}x since restart`:''):'Off';
  $('m_s1').textContent='LetsMesh: '+f(S[0])+'\nCustom: '+f(S[1])+(s.mqtt.dropped?`\n${s.mqtt.dropped} packets skipped while busy`:'');}
}
async function mload(){const r=await fetch('/api/mqtt',{cache:'no-store'});if(!r.ok)return;const c=await r.json();
 $('m_on').checked=c.on;$('m_lm').checked=c.lm_on;$('m_con').checked=c.c_on;$('m_iata').value=c.iata;$('m_url').value=c.c_url;
 $('m_auth').value=String(c.c_auth);$('m_user').value=c.c_user;$('m_pass').value='';$('m_clr').checked=false;
 $('m_pass').placeholder=c.c_pass_set?'password saved (type to change)':'password';}
$('m_save').addEventListener('click',async()=>{
 const b={on:$('m_on').checked,lm_on:$('m_lm').checked,c_on:$('m_con').checked,iata:$('m_iata').value.trim().toUpperCase(),
  c_url:$('m_url').value.trim(),c_auth:Number($('m_auth').value),c_user:$('m_user').value.trim(),c_pass:$('m_pass').value,c_pass_clear:$('m_clr').checked};
 const r=await fetch('/api/mqtt',{method:'POST',headers:{'X-Hoptics':'1','Content-Type':'application/json'},body:JSON.stringify(b)});
 const j=await r.json().catch(()=>({}));$('m_msg').textContent=j.msg||('Error '+r.status);if(r.ok)mload();});
function ota(s){const o=s.ota,m=$('omsg'),c=$('cancel');c.hidden=true;
 if(!o)return;
 const pend=s.app&&s.app.pend?' (new version: kept once it has run normally for 20 s)':'';
 if((o.state===2||o.state===3)&&!(inst&&inst.ver===o.ver&&!inst.done))inst={ver:o.ver,done:null};
 if(o.state===1){m.textContent=`Receiving... ${o.pct}%`;}
 else if(o.state===2){m.textContent=`Version ${o.ver} uploaded and checked. Tap Install on the device screen to finish.`;c.hidden=false;}
 else if(o.state===3){m.textContent=`Installing ${o.ver}: the device is restarting...`;}
 else if(o.state===4){inst=null;m.textContent='Update failed: '+o.note;}
 else if(inst&&inst.done==='ok'){m.textContent=`Updated: running ${s.ver}${pend}`;}
 else if(inst&&inst.done){m.textContent=`The device restarted and is running ${s.ver}: the update to ${inst.ver} did not stay, so the previous version is back.`;}
 else{inst=null;m.textContent=`Running ${s.ver}${pend}`;}   // idle (also: an upload that was cancelled or timed out)
 $('up').disabled=(o.state===1||o.state===2||o.state===3);}
$('lf').addEventListener('submit',async e=>{e.preventDefault();$('lmsg').textContent='';
 const r=await fetch('/api/login',{method:'POST',headers:H,body:$('code').value.trim()});
 const j=await r.json().catch(()=>({}));
 if(r.ok){$('code').value='';show(true);}else $('lmsg').textContent=j.wait?`Too many wrong codes. Try again in ${j.wait} s, or tap New code on the device to unlock now.`:'Wrong code.';});
$('logout').addEventListener('click',async()=>{await fetch('/api/logout',{method:'POST',headers:H});show(false);});
$('cancel').addEventListener('click',()=>fetch('/api/ota/cancel',{method:'POST',headers:H}).then(tick));
$('up').addEventListener('click',()=>{const f=$('fw').files[0];if(!f){$('omsg').textContent='Choose the .bin file first.';return;}
 inst=null;
 const x=new XMLHttpRequest();x.open('POST','/api/ota');x.setRequestHeader('X-Hoptics','1');x.setRequestHeader('Content-Type','application/octet-stream');
 const pr=$('prog');pr.hidden=false;pr.value=0;$('up').disabled=true;busy=true;
 x.upload.onprogress=e=>{if(e.lengthComputable)pr.value=Math.round(100*e.loaded/e.total);};
 x.onload=()=>{busy=false;pr.hidden=true;let j={};try{j=JSON.parse(x.responseText);}catch(e){}$('omsg').textContent=j.msg||('Upload failed ('+x.status+')');tick();};
 x.onerror=()=>{busy=false;pr.hidden=true;$('up').disabled=false;$('omsg').textContent='Upload interrupted.';};
 x.send(f);});
async function ftload(){const r=await fetch('/api/ft',{cache:'no-store'}).catch(()=>null);const tb=$('ft');tb.replaceChildren();
 if(!r||!r.ok){$('ft_m').textContent='Could not read the list.';return;}const j=await r.json();
 $('ft_m').textContent=!j.sd?'No SD card in the device.':(j.files.length?'':'No field tests saved yet.');
 for(const f of j.files){const tr=document.createElement('tr');const a=document.createElement('td'),b=document.createElement('td'),c=document.createElement('td');
  a.textContent=f.name;b.textContent=f.size<1024?f.size+' B':Math.round(f.size/1024)+' KB';
  const l=document.createElement('a');l.href='/api/ft/file?name='+encodeURIComponent(f.name);l.download=f.name;l.textContent='Download CSV';c.appendChild(l);
  tr.append(a,b,c);tb.appendChild(tr);}}
$('ft_r').addEventListener('click',ftload);
fetch('/api/status',{cache:'no-store'}).then(r=>show(r.ok)).catch(()=>show(false));
)HX";
