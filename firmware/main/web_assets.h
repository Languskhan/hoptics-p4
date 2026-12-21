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
 <div class="card" id="cq"><h3>Chasqui team</h3>
  <p id="cq_off">No team on this console. Create or join one on the touch screen (Chasqui page). The team code never leaves the console: it isn't shown or sent here.</p>
  <div id="cq_on" hidden>
   <div class="row"><b id="cq_team"></b> <span id="cq_sub" class="dim"></span></div>
   <div id="cq_help"></div>
   <div class="row" id="cq_st"></div>
   <div class="row"><button id="cq_pos" class="b2">Share position</button> <button id="cq_hlp" class="red">NEED HELP</button>
    <button id="cq_roll" class="b2">Roll call</button> <button id="cq_rr" class="b2" hidden>Ask again</button> <span id="cq_rinfo" class="dim"></span></div>
   <p id="cq_msg" class="msg"></p>
   <div class="cqgrid"><div><svg id="cq_map" viewBox="0 0 400 300" role="img" aria-label="Team positions"></svg><p class="dim" id="cq_scale"></p></div>
    <div><table><thead><tr><th>Runner</th><th>Status</th><th>Heard</th><th>Where</th><th>Role</th></tr></thead><tbody id="cq_r"></tbody></table></div></div>
   <h3>Markers and reports</h3><table><thead><tr><th>What</th><th>By</th><th>Where</th><th></th></tr></thead><tbody id="cq_m"></tbody></table>
   <div class="row"><select id="cq_mk"><option value="0">Rally point</option><option value="1">Hazard</option><option value="2">Water</option><option value="3">Medical</option><option value="4">Checkpoint</option><option value="5">Note</option></select>
    <input id="cq_ml" maxlength="24" placeholder="Label (optional)"> <input id="cq_mla" size="10" placeholder="Lat" inputmode="decimal"> <input id="cq_mlo" size="10" placeholder="Lon" inputmode="decimal"> <button id="cq_mb" class="b2">Drop marker</button></div>
   <h3>Ops log</h3><table><tbody id="cq_log"></tbody></table>
   <details id="cq_setup"><summary>Team setup: status names and quick reports</summary>
    <p class="dim">Names for the team's status buttons (up to 10 letters; empty keeps the word). S1-S3 are extra buttons the handhelds show once named.</p>
    <div class="row" id="cq_lbl"></div><button id="cq_lsave">Send names to the team</button>
    <p class="dim">Quick reports: a WORD that goes on the air (A-Z, 0-9, up to 8) and what the button says (up to 18). Empty rows are left out.</p>
    <div id="cq_qk"></div><button id="cq_qsave">Send quick reports to the team</button> <button id="cq_qdef" class="b2">Back to the usual</button>
   </details>
  </div>
 </div>
 <div class="card"><h3>Firmware update</h3>
  <p>Pick a Hoptics P4 app file (<code>hoptics_p4.bin</code>). After it uploads, someone must tap <b>Install</b> on the device screen. If the new version fails to start, the device goes back to the old one by itself.</p>
  <div id="ob" class="ban" hidden><b id="obt"></b><span id="obs"></span></div>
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
 <div class="card"><h3>Radio settings</h3>
  <p>Frequency, bandwidth and SF must match your local mesh. Coding rate, TX power and path hash size are yours. The radio retunes in place.</p>
  <div class="row"><select id="r_pre"></select> <label>MHz <input id="r_f" size="9" inputmode="decimal"></label>
   <label>BW <select id="r_bw"><option>62.5</option><option>125</option><option>250</option><option>500</option></select></label>
   <label>SF <select id="r_sf"><option>7</option><option>8</option><option>9</option><option>10</option><option>11</option><option>12</option></select></label></div>
  <div class="row"><label>Band <select id="r_band"></select></label> <label>CR 4/<select id="r_cr"><option>5</option><option>6</option><option>7</option><option>8</option></select></label>
   <label>TX dBm <input id="r_tx" type="number" size="4"></label> <label>Path hash <select id="r_ph"><option value="1">1 byte</option><option value="2">2 bytes</option><option value="3">3 bytes</option></select></label></div>
  <button id="r_save">Apply</button> <span id="r_msg" class="msg"></span>
 </div>
 <div class="card"><h3>Field tests</h3>
  <p>Coverage tests saved on the device's SD card. They hold GPS positions: they never leave the device unless you download them here.</p>
  <button id="ft_r">Refresh</button> <span id="ft_m" class="msg"></span>
  <table><thead><tr><th>File</th><th>Size</th><th></th></tr></thead><tbody id="ft"></tbody></table>
 </div>
 <div class="card"><h3>SD card files</h3>
  <p>Files in the <code>files</code> folder of the device's SD card. Names: letters, digits, dot, dash and underscore; up to 32 MB each.</p>
  <input id="sd_f" type="file"> <button id="sd_up">Upload</button> <button id="sd_r">Refresh</button> <progress id="sd_p" max="100" value="0" hidden></progress> <span id="sd_m" class="msg"></span>
  <table><thead><tr><th>File</th><th>Size</th><th></th></tr></thead><tbody id="sd"></tbody></table>
 </div>
 <div class="card"><h3>Live packets</h3><table><thead><tr><th>Age</th><th>Dir</th><th>Type</th><th>Hops</th><th>Via</th><th>RSSI</th><th>SNR</th><th>Bytes</th></tr></thead><tbody id="pk"></tbody></table></div>
 <div class="card"><h3>Contacts</h3><table><thead><tr><th>Name</th><th>Type</th><th>Hops</th><th>Heard</th><th>Repeater stats</th></tr></thead><tbody id="ct"></tbody></table></div>
</section>
</main>
<script src="/app.js"></script>
</body></html>
)HX";

static const char WEB_CSS[] = R"HX([hidden]{display:none!important}td,pre,#hname{unicode-bidi:isolate}body{margin:0;background:#0b0f14;color:#d8e1ea;font:15px system-ui,sans-serif}
header{background:#0e151d;padding:12px 16px;display:flex;gap:12px;align-items:center}header b{color:#22d3ee;font-size:20px;letter-spacing:2px}header svg{flex:none;margin-right:-4px}
header button{margin-left:auto}#hname{min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}#stale{color:#f2a93b;font-size:14px}main{padding:16px;max-width:1100px;margin:auto}
.card{background:#121a24;border:1px solid #1f2c3a;border-radius:12px;padding:14px;margin-bottom:14px}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(220px,1fr));gap:14px;margin-bottom:14px}.grid .card{margin:0}
h2,h3{margin:0 0 8px;color:#7a8a9a;font-size:14px;letter-spacing:.05em;text-transform:uppercase}
pre{margin:0;font:14px ui-monospace,monospace;white-space:pre-wrap;overflow-wrap:anywhere}
table{width:100%;border-collapse:collapse;font:13px ui-monospace,monospace}th,td{text-align:left;padding:3px 6px;border-bottom:1px solid #1f2c3a;overflow-wrap:anywhere}.card{overflow-x:auto}td:first-child{max-width:28ch}
th{color:#7a8a9a}input{background:#0b0f14;color:#d8e1ea;border:1px solid #1f2c3a;border-radius:8px;padding:8px}
button{background:#22d3ee;color:#0b0f14;border:0;border-radius:8px;padding:8px 14px;font-weight:600;cursor:pointer}
button:disabled{opacity:.5}progress{width:100%;margin-top:8px}.msg{color:#f59e0b;min-height:1em}p.msg:empty{margin:0;min-height:0}code{color:#22d3ee}.ban{display:flex;flex-direction:column;gap:2px;border:1px solid;border-radius:10px;padding:10px 14px;margin-bottom:10px}.ban b{font-size:17px}.ban span{color:#9fb0c0;font-size:14px}.ban.ok{background:#0f2a1f;border-color:#1f7a4d}.ban.ok b{color:#46e08a}.ban.warn{background:#2a220f;border-color:#8a6a1f}.ban.warn b{color:#f2a93b}.ban.bad{background:#2a1215;border-color:#8a2f3a}.ban.bad b{color:#f87171}.ban.info{background:#0f2230;border-color:#1f5a7a}.ban.info b{color:#22d3ee}a{color:#22d3ee}.row{margin:6px 0;display:flex;gap:10px;flex-wrap:wrap;align-items:center}select{background:#0b0f14;color:#d8e1ea;border:1px solid #1f2c3a;border-radius:8px;padding:8px}
.dim{color:#7a8a9a;font-size:13px}.red{background:#f87171}.b2{background:#1f2c3a;color:#d8e1ea}.st{background:#1f2c3a;color:#d8e1ea}.st.on{outline:2px solid #22d3ee}
.cqgrid{display:grid;grid-template-columns:minmax(0,1fr) minmax(0,1.4fr);gap:14px;margin:8px 0}@media(max-width:800px){.cqgrid{grid-template-columns:minmax(0,1fr)}}
#cq_map{width:100%;background:#0b0f14;border:1px solid #1f2c3a;border-radius:8px}#cq_map text{font:11px system-ui;fill:#d8e1ea}tr.help td{background:#2a1215}
details{margin-top:12px}summary{cursor:pointer;color:#22d3ee}#cq_lbl label{display:flex;gap:6px;align-items:center;font:12px ui-monospace,monospace;color:#7a8a9a}#cq_qk .row input:first-child{width:9ch}
)HX";

static const char WEB_JS[] = R"HX('use strict';
const $=id=>document.getElementById(id);
const H={'X-Hoptics':'1'};
let timer=null,busy=false,inst=null,last=null;   // inst: an update waiting for its restart; last: previous status
function show(logged){$('login').hidden=logged;$('dash').hidden=!logged;$('logout').hidden=!logged;
 if(logged&&!timer){tick();mload();rload();ftload();sdload();timer=setInterval(tick,2000);} if(!logged&&timer){clearInterval(timer);timer=null;}}
function row(tb,cells){const tr=document.createElement('tr');for(const c of cells){const td=document.createElement('td');td.textContent=c??'-';tr.appendChild(td);}tb.appendChild(tr);}
function dur(s){return s<3600?Math.floor(s/60)+'m':s<172800?Math.floor(s/3600)+'h':Math.floor(s/86400)+'d';}
function rs(x){if(!x)return'';const p=[];if(x.mv)p.push((x.mv/1000).toFixed(2)+' V');p.push('up '+dur(x.up));if(x.noise)p.push('noise '+x.noise);
 p.push(`rx ${x.rx} tx ${x.tx}`);return p.join(' \u00b7 ')+` (${ago(x.age)} ago)`;}
function ago(s){if(s<0)return'-';if(s<90)return s+'s';if(s<5400)return Math.floor(s/60)+'m';if(s<172800)return Math.floor(s/3600)+'h';return Math.floor(s/86400)+'d';}
async function tick(){
 if(busy)return;
 let r;try{r=await fetch('/api/status',{cache:'no-store'});}catch(e){$('stale').textContent='Connection to the device lost, retrying...';
  if(inst&&!inst.done)$('omsg').textContent=`Installing ${inst.ver}: waiting for the device to restart...`;return;}
 $('stale').textContent='';
 if(r.status===401){if(inst)$('lmsg').textContent='The device restarted (sessions end on a restart). Sign in again to see how the update went.';show(false);return;}
 if(!r.ok){$('stale').textContent='Device busy, retrying...';return;}
 let s;try{s=await r.json();}catch(e){$('stale').textContent='Unreadable answer from the device, retrying...';return;}
 if(!s||typeof s!=='object'){$('stale').textContent='Unreadable answer from the device, retrying...';return;}
 render(s);
}
function render(s){
 // a restart shows as uptime going back, a new restart count or a new version: settle a pending install
 if(last&&inst&&(s.up<last.up||(s.diag&&s.diag.boots!==last.boots)||s.ver!==last.ver))inst.done=s.ver===inst.ver?'ok':'old';
 last={up:s.up,boots:s.diag?s.diag.boots:-1,ver:s.ver};
 let bad=0;const sec=f=>{try{f();}catch(e){bad++;}};   // one odd or missing field only blanks its own part
 sec(()=>{$('hname').textContent=s.name||'';});
 sec(()=>{$('node').textContent=`${s.name||'(unnamed)'}\nID ${s.id}\nVersion ${s.ver}\nUp ${Math.floor(s.up/3600)}h ${Math.floor(s.up/60)%60}m`;});
 sec(()=>{const R=s.radio;$('radio').textContent=`${R.ok?R.tag:'RADIO NOT FOUND'} ${R.freq} MHz / ${R.bw} kHz / SF${R.sf} / CR${R.cr}, ${R.pwr} dBm\nReceived ${R.rx}  Sent ${R.tx}  Errors ${R.err}`+(R.err?` (${R.err_weak} weak signal, ${R.err_strong} strong signal)`:``)+`\nNoise floor ${R.noise?R.noise+' dBm':'not measured yet'}\nMy airtime ${R.air.toFixed(2)}% since restart`;});
 sec(()=>{const G=s.gps;$('gps').textContent=G.fix?`Fix, ${G.sats} used of ${G.view} in view, HDOP ${G.hdop.toFixed(1)}\n${G.lat.toFixed(5)}, ${G.lon.toFixed(5)}\n${G.share?'Shared in your adverts (public)':'Not in your adverts (share GPS is off)'}`:(G.data?`Searching for a fix \u00b7 ${G.view} satellites in view`:`No GPS data (check the GPS wiring and power)`);});
 sec(()=>{$('sys').textContent=`Wi-Fi ${s.wifi.ssid} ${s.wifi.ip}${s.wifi.rssi?` (${s.wifi.rssi} dBm)`:''}\nRunning ${s.app.run}, next update to ${s.app.next}\nFree RAM ${Math.round(s.heap.int/1024)} KB (lowest ${Math.round(s.heap.int_min/1024)} KB, biggest block ${Math.round(s.heap.int_big/1024)} KB), PSRAM ${Math.round(s.heap.ps/1024)} KB`+(s.diag?`\nLast restart: ${s.diag.resets[0]||'?'} (restart #${s.diag.boots})`+(s.diag.resets.length>1?`\nBefore that: ${s.diag.resets.slice(1).join(', ')}`:'')+`\nWi-Fi drops ${s.diag.wifi_drops}, rejoins ${s.diag.rejoins}`:'');});
 sec(()=>{const pk=$('pk');pk.replaceChildren();for(const p of s.packets)row(pk,[ago(p.age),p.tx?'TX':'RX',p.type,p.hops,p.via||'-',p.tx?'':p.rssi.toFixed(0),p.tx?'':p.snr.toFixed(1),p.len]);});
 sec(()=>{const ct=$('ct');ct.replaceChildren();for(const c of s.contacts)row(ct,[c.name,c.type,c.hops===255?'flood':c.hops,ago(c.heard),rs(c.rs)]);});
 sec(()=>{ota(s);});
 sec(()=>{if(s.mqtt){const S=s.mqtt.slots,f=x=>x.on?(x.up?`Connected, ${x.sent} packets sent`:(x.note||'Connecting...')+(x.down>60?` (down ${Math.round(x.down/60)} min)`:''))+(x.drops?`, dropped ${x.drops}x since restart`:''):'Off';
  $('m_s1').textContent='LetsMesh: '+f(S[0])+'\nCustom: '+f(S[1])+(s.mqtt.dropped?`\n${s.mqtt.dropped} packets skipped while busy`:'');}});
 if(bad)$('stale').textContent='Some of the device data could not be shown';
}
async function mload(){const r=await fetch('/api/mqtt',{cache:'no-store'}).catch(()=>null);if(!r||!r.ok)return;const c=await r.json().catch(()=>null);if(!c)return;
 $('m_on').checked=c.on;$('m_lm').checked=c.lm_on;$('m_con').checked=c.c_on;$('m_iata').value=c.iata||'';$('m_url').value=c.c_url||'';
 $('m_auth').value=String(c.c_auth??2);$('m_user').value=c.c_user||'';$('m_pass').value='';$('m_clr').checked=false;
 $('m_pass').placeholder=c.c_pass_set?'password saved (type to change)':'password';}
$('m_save').addEventListener('click',async()=>{
 const b={on:$('m_on').checked,lm_on:$('m_lm').checked,c_on:$('m_con').checked,iata:$('m_iata').value.trim().toUpperCase(),
  c_url:$('m_url').value.trim(),c_auth:Number($('m_auth').value),c_user:$('m_user').value.trim(),c_pass:$('m_pass').value,c_pass_clear:$('m_clr').checked};
 const r=await fetch('/api/mqtt',{method:'POST',headers:{'X-Hoptics':'1','Content-Type':'application/json'},body:JSON.stringify(b)});
 const j=await r.json().catch(()=>({}));$('m_msg').textContent=j.msg||('Error '+r.status);if(r.ok)mload();});
let RP=[];
async function rload(){const r=await fetch('/api/radio',{cache:'no-store'}).catch(()=>null);if(!r||!r.ok)return;const c=await r.json().catch(()=>null);if(!c)return;
 RP=c.presets||[];const p=$('r_pre');p.replaceChildren();RP.forEach((x,i)=>p.add(new Option(x.name,String(i))));p.add(new Option('Custom','-1'));
 const b=$('r_band');b.replaceChildren();(c.bands||[]).forEach((x,i)=>b.add(new Option(x,String(i))));
 $('r_tx').min=c.tx_min;$('r_tx').max=c.tx_max;rfill(c.cur);p.value=String(c.cur.preset);}
function rfill(x){$('r_f').value=Number(x.freq).toFixed(3);$('r_bw').value=String(x.bw);$('r_sf').value=String(x.sf);$('r_cr').value=String(x.cr);
 $('r_band').value=String(x.band);if(x.tx!==undefined)$('r_tx').value=x.tx;if(x.ph!==undefined)$('r_ph').value=String(x.ph);}
$('r_pre').addEventListener('change',()=>{const i=Number($('r_pre').value);if(i>=0&&RP[i])rfill(RP[i]);});
['r_f','r_bw','r_sf','r_band'].forEach(id=>$(id).addEventListener('change',()=>{$('r_pre').value='-1';}));
$('r_save').addEventListener('click',async()=>{const i=Number($('r_pre').value);
 const b={preset:i,freq:Number($('r_f').value),bw:Number($('r_bw').value),sf:Number($('r_sf').value),cr:Number($('r_cr').value),
  band:Number($('r_band').value),tx:Number($('r_tx').value),ph:Number($('r_ph').value)};
 if(!confirm('Change the radio settings? Nodes on other settings will not hear this console.'))return;
 const r=await fetch('/api/radio',{method:'POST',headers:{'X-Hoptics':'1','Content-Type':'application/json'},body:JSON.stringify(b)});
 const j=await r.json().catch(()=>({}));$('r_msg').textContent=j.msg||('Error '+r.status);if(r.ok)setTimeout(rload,1500);});
function ban(cls,t,sub){const b=$('ob');b.hidden=!cls;if(!cls)return;b.className='ban '+cls;$('obt').textContent=t;$('obs').textContent=sub||'';$('obs').hidden=!sub;}
function ota(s){const o=s.ota,m=$('omsg'),c=$('cancel');c.hidden=true;
 if(!o)return;
 // inst remembers an upload until its restart has been seen; from = the version that was running before it
 if((o.state===2||o.state===3)&&!(inst&&inst.ver===o.ver&&!inst.done))inst={ver:o.ver,from:s.ver,done:null};
 const ago_t=s.up<90?'just now':ago(s.up)+' ago';
 m.textContent='';
 if(o.state===1)ban('info',`Receiving... ${o.pct}%`);
 else if(o.state===2){ban('warn',`Version ${o.ver} uploaded and checked`,'Tap Install on the device screen to finish (within 5 minutes), or Cancel here.');c.hidden=false;}
 else if(o.state===3)ban('info',`Installing ${o.ver}`,'The device is restarting. This page reconnects by itself.');
 else if(o.state===4){inst=null;ban('bad','Update failed',o.note);}
 else if(inst&&inst.done==='ok')ban('ok',`Running ${s.ver} \u00b7 restarted ${ago_t}`,(s.app&&s.app.pend?'Started. It is kept once the radio, screen and Wi-Fi are back (checked from 20 s, up to 2 minutes); if not, the device goes back by itself.':'The update installed and started cleanly.')+(inst.from&&inst.from!==s.ver?` Was ${inst.from}.`:'')+' Contacts and settings were kept.');
 else if(inst&&inst.done)ban('bad',`The update to ${inst.ver} did not stay`,`The device restarted ${ago_t} and is running ${s.ver}: the new version failed to start, so the previous one came back.`);
 else{inst=null;ban(null);m.textContent=`Running ${s.ver}`+(s.app&&s.app.pend?' (new version still being checked: uploads open again once it is kept)':'');}   // idle (also: an upload that was cancelled or timed out)
 $('up').disabled=(o.state===1||o.state===2||o.state===3)||!!(s.app&&s.app.pend);}   // the device refuses uploads until a new version is kept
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
 x.onload=()=>{busy=false;pr.hidden=true;let j={};try{j=JSON.parse(x.responseText);}catch(e){}tick().then(()=>{if(x.status!==200&&x.status!==400)ban('bad','Upload failed',j.msg||('Error '+x.status));});};   // 400: the device's own failure note shows
 x.onerror=()=>{busy=false;pr.hidden=true;$('up').disabled=false;ban('bad','Upload interrupted','Check the Wi-Fi link and try again.');tick();};   // a refusal the device closed early shows its own reason
 x.send(f);});
async function ftload(){const r=await fetch('/api/ft',{cache:'no-store'}).catch(()=>null);const tb=$('ft');tb.replaceChildren();
 const j=r&&r.ok?await r.json().catch(()=>null):null;
 if(!j||!Array.isArray(j.files)){$('ft_m').textContent='Could not read the list.';return;}
 $('ft_m').textContent=!j.sd?'No SD card in the device.':(j.files.length?'':'No field tests saved yet.');
 for(const f of j.files){const tr=document.createElement('tr');const a=document.createElement('td'),b=document.createElement('td'),c=document.createElement('td');
  a.textContent=f.name;b.textContent=f.size<1024?f.size+' B':Math.round(f.size/1024)+' KB';
  const l=document.createElement('a');l.href='/api/ft/file?name='+encodeURIComponent(f.name);l.download=f.name;l.textContent='Download CSV';c.appendChild(l);
  tr.append(a,b,c);tb.appendChild(tr);}}
$('ft_r').addEventListener('click',ftload);
function sz(n){return n<1024?n+' B':n<1048576?Math.round(n/1024)+' KB':(n/1048576).toFixed(1)+' MB';}
async function sdload(){const r=await fetch('/api/sd',{cache:'no-store'}).catch(()=>null);const tb=$('sd');tb.replaceChildren();
 const j=r&&r.ok?await r.json().catch(()=>null):null;
 if(!j||!Array.isArray(j.files)){$('sd_m').textContent='Could not read the list.';return;}
 $('sd_m').textContent=!j.sd?'No SD card in the device.':((j.files.length?'':'No files yet. ')+sz(j.free)+' free');
 for(const f of j.files){const tr=document.createElement('tr');const a=document.createElement('td'),b=document.createElement('td'),c=document.createElement('td');
  a.textContent=f.name;b.textContent=sz(f.size);
  const l=document.createElement('a');l.href='/api/sd/file?name='+encodeURIComponent(f.name);l.download=f.name;l.textContent='Download';
  const d=document.createElement('button');d.textContent='Delete';d.addEventListener('click',async()=>{if(!confirm('Delete '+f.name+' from the SD card?'))return;
   await fetch('/api/sd/del?name='+encodeURIComponent(f.name),{method:'POST',headers:{'X-Hoptics':'1'}}).catch(()=>null);sdload();});
  c.append(l,' ',d);tr.append(a,b,c);tb.appendChild(tr);}}
$('sd_r').addEventListener('click',sdload);
$('sd_up').addEventListener('click',()=>{const f=$('sd_f').files[0];if(!f){$('sd_m').textContent='Choose a file first.';return;}
 if(!/^[A-Za-z0-9_-][A-Za-z0-9._-]{0,47}$/.test(f.name)||f.name.includes('..')){$('sd_m').textContent='Rename the file: letters, digits, dot, dash, underscore (48 max).';return;}
 const x=new XMLHttpRequest();x.open('POST','/api/sd/up?name='+encodeURIComponent(f.name));x.setRequestHeader('X-Hoptics','1');x.setRequestHeader('Content-Type','application/octet-stream');
 const pr=$('sd_p');pr.hidden=false;pr.value=0;$('sd_up').disabled=true;
 x.upload.onprogress=e=>{if(e.lengthComputable)pr.value=Math.round(100*e.loaded/e.total);};
 const done=()=>{pr.hidden=true;$('sd_up').disabled=false;let j={};try{j=JSON.parse(x.responseText);}catch(e){}$('sd_m').textContent=j.msg||(x.status===200?'Saved':'Upload failed ('+x.status+')');sdload();};
 x.onload=done;x.onerror=done;x.send(f);});

// ---------------- Chasqui: the team picture from /api/chq, the command post's actions to it ----------------
const CQ_COL=['#3BE38A','#4FC3FF','#FFC46B','#FF4D4D','#8A94A6','#9AD1FF','#9AD1FF','#9AD1FF'],CQ_MK=['Rally point','Hazard','Water','Medical','Checkpoint','Note'];
const CQ_ROLE=['','Lead','Medic','Sweep','Driver'],CQ_TOK=['OK','MOVE','RALLY','OUT','S1','S2','S3'],CQ_ST=['OK','MOVE','RALLY','HELP','OUT','S1','S2','S3'];
let CQ=null,cqMsg=-1,cqSetup=false;
async function cq(op,x){const r=await fetch('/api/chq',{method:'POST',headers:{'X-Hoptics':'1','Content-Type':'application/json'},body:JSON.stringify(Object.assign({op},x||{}))}).catch(()=>null);
 if(!r){$('cq_msg').textContent='No answer from the console';return;}const j=await r.json().catch(()=>({}));if(!r.ok)$('cq_msg').textContent=j.msg||('Error '+r.status);else{$('cq_msg').textContent='Sending...';setTimeout(cload,700);}}
async function cload(){if($('dash').hidden)return;const r=await fetch('/api/chq',{cache:'no-store'}).catch(()=>null);if(!r||!r.ok)return;const c=await r.json().catch(()=>null);if(!c||typeof c!=='object')return;
 try{crender(c);}catch(e){$('cq_msg').textContent='Some team data could not be shown';}}
function el(t,txt,cls){const e=document.createElement(t);if(txt!==undefined)e.textContent=txt;if(cls)e.className=cls;return e;}
function stName(c,i){return(Array.isArray(c.st)&&typeof c.st[i]==='string'&&c.st[i])||CQ_ST[i]||'?';}
function km(a,b){const R=6371,r=Math.PI/180,dl=(b[0]-a[0])*r,dn=(b[1]-a[1])*r,x=Math.sin(dl/2)**2+Math.cos(a[0]*r)*Math.cos(b[0]*r)*Math.sin(dn/2)**2;return 2*R*Math.atan2(Math.sqrt(x),Math.sqrt(1-x));}
function dir(a,b){const r=Math.PI/180,y=Math.sin((b[1]-a[1])*r)*Math.cos(b[0]*r),x=Math.cos(a[0]*r)*Math.sin(b[0]*r)-Math.sin(a[0]*r)*Math.cos(b[0]*r)*Math.cos((b[1]-a[1])*r);
 return['N','NE','E','SE','S','SW','W','NW'][Math.round(((Math.atan2(y,x)/r)+360)%360/45)%8];}
function where(c,p){if(!Array.isArray(p))return'no position';const ll=p[0].toFixed(5)+', '+p[1].toFixed(5);if(!Array.isArray(c.pos))return ll;
 const d=km(c.pos,p);return(d<1?Math.round(d*1000)+' m ':d.toFixed(1)+' km ')+dir(c.pos,p)+' \u00b7 '+ll;}
function crender(c){CQ=c;
 $('cq_off').hidden=!!c.on;$('cq_on').hidden=!c.on;if(!c.on)return;
 const now=c.now||0,age=t=>t&&now?ago(now-t):'-';
 $('cq_team').textContent=c.team;$('cq_sub').textContent=(c.chan?'':'channel being set up \u00b7 ')+'you: '+stName(c,c.my)+(c.beacon?` \u00b7 beacon every ${c.beacon} min`:'');
 if(c.msg_n!==cqMsg){cqMsg=c.msg_n;if(c.msg)$('cq_msg').textContent=c.msg;}
 const R=Array.isArray(c.runners)?c.runners:[];
 // calls for help
 const hb=$('cq_help');hb.replaceChildren();
 for(const u of R)if(u.help&&!u.me){const d=el('div',undefined,'ban bad');d.append(el('b','NEED HELP: '+u.n+(u.note?' ('+u.note+')':'')));
  let near='',med='';if(Array.isArray(u.pos)){let b1=1e9,b2=1e9;for(const v of R){if(v===u||v.help||v.me||!Array.isArray(v.pos))continue;const d2=km(u.pos,v.pos);
   if(d2<b1){b1=d2;near=v.n+' '+d2.toFixed(1)+' km';}if(v.role===2&&d2<b2){b2=d2;med=v.n+' '+d2.toFixed(1)+' km';}}}
  d.append(el('span',`${age(u.ts)} ago \u00b7 ${where(c,u.pos)}`),el('span',(u.acked?'You answered':'Not answered yet')+(u.by?' \u00b7 on the way: '+u.by:'')+(near?' \u00b7 nearest: '+near:'')+(med?' \u00b7 medic: '+med:'')));
  if(!u.acked){const a=el('button','Answer: we have your call');a.addEventListener('click',()=>cq('ack',{a:u.n}));const w=el('div');w.className='row';w.append(a);d.append(w);}
  hb.append(d);}
 // your status
 const sr=$('cq_st');sr.replaceChildren(el('span','Your status:','dim'));
 for(const i of [0,1,2,4,5,6,7]){if(i>=5&&!(c.labels&&c.labels[i-1]))continue;const b=el('button',stName(c,i),'st'+(c.my===i?' on':''));b.addEventListener('click',()=>cq('status',{n:i}));sr.append(b);}
 // roll call
 const rl=c.roll||{};$('cq_rinfo').textContent=rl.seq?`#${rl.seq}: ${rl.answered}/${rl.total} answered \u00b7 ${age(rl.t)} ago`:'';$('cq_rr').hidden=!(rl.seq&&rl.answered<rl.total);
 // runners
 const tb=$('cq_r');tb.replaceChildren();
 for(const u of R){const tr=el('tr');if(u.help)tr.className='help';const n=el('td');const dot=el('span','\u25cf');dot.style.color=CQ_COL[u.st]||CQ_COL[0];n.append(dot,' '+(u.n||'?')+(u.me?' (this console)':''));
  const st=el('td',stName(c,u.st)+(u.ans?' \u2713':'')+(u.note?' \u00b7 '+u.note:'')+(u.by?' \u00b7 on the way: '+u.by:''));
  const rc=el('td');if(!u.me){const s=el('select');CQ_ROLE.forEach((x,i)=>s.add(new Option(x||'-',String(i))));s.value=String(u.role||0);s.addEventListener('change',()=>cq('role',{a:u.n,n:Number(s.value)}));rc.append(s);}
  tr.append(n,st,el('td',u.me?'-':age(u.ts)+(u.hops?` \u00b7 ${u.hops} hop${u.hops>1?'s':''}`:'')),el('td',u.me?'':where(c,u.pos)),rc);tb.append(tr);}
 if(!R.length){const tr=el('tr');const td=el('td','No runners heard yet. They show here as their first message arrives.');td.colSpan=5;tr.append(td);tb.append(tr);}
 // markers
 const M=Array.isArray(c.marks)?c.marks:[],mb=$('cq_m');mb.replaceChildren();
 for(const m of M){const tr=el('tr');const x=el('td');if(m.mine){const d=el('button','Remove','b2');d.addEventListener('click',()=>{if(confirm('Remove this marker for the whole team?'))cq('unmark',{a:m.id});});x.append(d);}
  tr.append(el('td',(CQ_MK[m.k]||'Note')+(m.l?': '+m.l:'')),el('td',m.mine?'you':m.o),el('td',where(c,m.pos)),x);mb.append(tr);}
 // log
 const lb=$('cq_log');lb.replaceChildren();
 for(const e of (Array.isArray(c.log)?c.log:[]).slice(0,40)){const tr=el('tr');const t=e.t?new Date(e.t*1000).toLocaleTimeString([], {hour:'2-digit',minute:'2-digit'}):'--:--';
  const x=el('td',e.x);if(e.k===2)x.style.color='#f87171';else if(e.k===6)x.style.color='#f2a93b';tr.append(el('td',t),el('td',e.w),x);lb.append(tr);}
 cmap(c,R,M);
 if(!cqSetup){cqSetup=true;csetup(c);}
}
function cmap(c,R,M){const sv=$('cq_map'),NS='http://www.w3.org/2000/svg';sv.replaceChildren();
 const P=[];if(Array.isArray(c.pos))P.push(c.pos);for(const u of R)if(Array.isArray(u.pos))P.push(u.pos);for(const m of M)if(Array.isArray(m.pos))P.push(m.pos);
 if(!P.length){const t=document.createElementNS(NS,'text');t.setAttribute('x','20');t.setAttribute('y','150');t.textContent='No positions yet';sv.append(t);$('cq_scale').textContent='';return;}
 let la0=Math.min(...P.map(p=>p[0])),la1=Math.max(...P.map(p=>p[0])),lo0=Math.min(...P.map(p=>p[1])),lo1=Math.max(...P.map(p=>p[1]));
 const k=Math.cos((la0+la1)/2*Math.PI/180),span=Math.max((la1-la0),(lo1-lo0)*k*300/400,0.002)*1.25,cla=(la0+la1)/2,clo=(lo0+lo1)/2;
 const X=p=>200+((p[1]-clo)*k/span)*300,Y=p=>150-((p[0]-cla)/span)*300;
 const dot=(p,r,col,label,sq)=>{const s=document.createElementNS(NS,sq?'rect':'circle');if(sq){s.setAttribute('x',X(p)-r);s.setAttribute('y',Y(p)-r);s.setAttribute('width',2*r);s.setAttribute('height',2*r);}
  else{s.setAttribute('cx',X(p));s.setAttribute('cy',Y(p));s.setAttribute('r',r);}s.setAttribute('fill',col);sv.append(s);
  if(label){const t=document.createElementNS(NS,'text');t.setAttribute('x',X(p)+r+3);t.setAttribute('y',Y(p)+4);t.textContent=label;sv.append(t);}};
 for(const m of M)if(Array.isArray(m.pos))dot(m.pos,4,'#C79BFF',(CQ_MK[m.k]||'')[0]+(m.l?' '+m.l:''),true);
 if(Array.isArray(c.pos))dot(c.pos,6,'#FFD9A8','Console',true);
 for(const u of R)if(!u.me&&Array.isArray(u.pos)){dot(u.pos,u.help?8:6,CQ_COL[u.st]||CQ_COL[0],u.n);}
 const kmw=span*111*400/300;$('cq_scale').textContent=`About ${kmw<1?Math.round(kmw*1000)+' m':kmw.toFixed(1)+' km'} across, north up. No map tiles here: open the console's Map for the ground.`;}
function csetup(c){const L=$('cq_lbl');L.replaceChildren();
 CQ_TOK.forEach((t,i)=>{const l=el('label',t);const x=el('input');x.maxLength=10;x.size=10;x.id='cq_l'+i;x.value=(c.labels&&c.labels[i])||'';x.placeholder=t;l.append(x);L.append(l);});
 const Q=$('cq_qk');Q.replaceChildren();const q=Array.isArray(c.quick)?c.quick:[];
 for(let i=0;i<8;i++){const r=el('div');r.className='row';const k=el('input');k.maxLength=8;k.id='cq_k'+i;k.placeholder='WORD';k.value=q[i]?q[i][0]:'';
  const t=el('input');t.maxLength=18;t.size=22;t.id='cq_t'+i;t.placeholder='Button text';t.value=q[i]?q[i][1]:'';r.append(k,t);Q.append(r);}}
$('cq_pos').addEventListener('click',()=>cq('pos'));
$('cq_hlp').addEventListener('click',()=>{if(confirm('Send NEED HELP to every runner, with this console\'s position?'))cq('help',{s:''});});
$('cq_roll').addEventListener('click',()=>cq('roll'));
$('cq_rr').addEventListener('click',()=>cq('reroll'));
$('cq_mb').addEventListener('click',()=>{let la=Number($('cq_mla').value),lo=Number($('cq_mlo').value);
 if(!$('cq_mla').value&&CQ&&Array.isArray(CQ.pos)){la=CQ.pos[0];lo=CQ.pos[1];}
 if(!isFinite(la)||!isFinite(lo)||Math.abs(la)>90||Math.abs(lo)>180||(!la&&!lo)){$('cq_msg').textContent='Type a latitude and longitude (or leave them empty for the console\'s position)';return;}
 cq('mark',{n:Number($('cq_mk').value),lat:la,lon:lo,s:$('cq_ml').value});});
$('cq_lsave').addEventListener('click',()=>{const v=CQ_TOK.map((t,i)=>$('cq_l'+i).value.trim());
 if(v.some(x=>x.includes('|')||!/^[\x20-\x7e]*$/.test(x))){$('cq_msg').textContent='Names: letters, numbers and spaces, no |';return;}cq('labels',{s:v.join('|')});});
$('cq_qsave').addEventListener('click',()=>{const v=[];for(let i=0;i<8;i++){const k=$('cq_k'+i).value.trim().toUpperCase(),t=$('cq_t'+i).value.trim();if(!k&&!t)continue;
  if(!/^[A-Z0-9]{1,8}$/.test(k)||!/^[\x20-\x7e]{1,18}$/.test(t)||/[|=]/.test(t)){$('cq_msg').textContent='Row '+(i+1)+': a WORD of A-Z and 0-9 (up to 8) and its text (up to 18, no | or =)';return;}v.push(k+'='+t);}
 if(!v.length){$('cq_msg').textContent='At least one quick report';return;}cq('quicks',{s:v.join('|')});});
$('cq_qdef').addEventListener('click',()=>{const D=[['HERE',"I'm here"],['CP','At checkpoint'],['WATER','Need water'],['MED','Need medic'],['HAZ','Hazard here'],['CLEAR','All clear'],['LATE','Running late'],['RTB','Heading back']];
 D.forEach((d,i)=>{$('cq_k'+i).value=d[0];$('cq_t'+i).value=d[1];});});
setInterval(cload,3000);
fetch('/api/status',{cache:'no-store'}).then(r=>{show(r.ok);if(r.ok)cload();}).catch(()=>show(false));
)HX";
