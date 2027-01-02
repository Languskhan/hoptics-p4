// Dashboard page. Everything from the mesh is shown with textContent (never innerHTML), and the
// Content-Security-Policy only allows these same-origin files, so mesh names can't inject script.
#pragma once

static const char WEB_INDEX[] = R"HX(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Hoptics P4 Console</title><link rel="stylesheet" href="/app.css"><script src="/theme.js"></script></head>
<body>
<header><svg width="26" height="26" viewBox="0 0 100 100" aria-hidden="true"><defs><linearGradient id="hxg" x1="0.1" y1="0.1" x2="0.9" y2="0.9"><stop offset="0" stop-color="#3ED6E0"/><stop offset="1" stop-color="#A88BF2"/></linearGradient></defs><circle cx="50" cy="50" r="43" fill="none" stroke="url(#hxg)" stroke-width="7.5"/><polyline points="22,66 40,38 58,60 78,28" fill="none" stroke="url(#hxg)" stroke-width="6.5" stroke-linecap="round" stroke-linejoin="round"/><circle cx="22" cy="66" r="8.5" fill="#3ED6E0"/><circle cx="40" cy="38" r="8.5" fill="#46E08A"/><circle cx="58" cy="60" r="8.5" fill="#5B9DF5"/><circle cx="78" cy="28" r="8.5" fill="#A88BF2"/></svg> <b>HOPTICS</b> <span id="hname"></span> <span id="stale"></span><div id="chips" class="chips" hidden></div><select id="theme" aria-label="Theme" title="Theme (kept in this browser only)" hidden></select><button id="logout" hidden>Sign out</button></header>
<main>
<section id="login" class="card" hidden>
 <h2>Sign in</h2>
 <p>Enter the access code shown on the device under <b>Settings &rarr; Wi-Fi and web dashboard</b> (tap the dots to show it).</p>
 <form id="lf"><input id="code" autocomplete="off" autocapitalize="characters" spellcheck="false" maxlength="16" placeholder="XXXXX-XXXXX"><button>Sign in</button></form>
 <p id="lmsg" class="msg"></p>
</section>
<section id="dash" hidden>
 <nav id="jump" aria-label="Sections"><a href="#s_status">Status</a><a href="#cq">Chasqui</a><a href="#s_pk">Packets</a><a href="#s_rx">Reach</a><a href="#s_ct">Contacts</a><a href="#s_set">Settings</a></nav>
 <div class="grid" id="s_status">
  <div class="card"><h3>Node</h3><div class="kv" id="node"></div></div>
  <div class="card"><h3>Radio</h3><div class="kv" id="radio"></div></div>
  <div class="card"><h3>GPS</h3><div class="kv" id="gps"></div></div>
  <div class="card"><h3>System</h3><div class="kv" id="sys"></div></div>
 </div>
 <div class="card" id="cq"><h3>Chasqui team</h3>
  <p id="cq_off">No team on this console. Create or join one on the touch screen (Chasqui page). The team code never leaves the console: it isn't shown or sent here.</p>
  <div id="cq_on" hidden>
   <div class="row"><b id="cq_team"></b> <span id="cq_sub" class="dim"></span></div>
   <div id="cq_help"></div>
   <div class="row dim" id="cq_al">Alert me on NEED HELP: <label><input type="checkbox" id="al_ntf"> desktop notification</label> <label><input type="checkbox" id="al_snd"> sound</label> <span id="al_m" class="msg"></span></div>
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
 <div class="card" id="s_pk"><h3>Live packets</h3>
  <div class="row filt"><select id="pf_dir" aria-label="Direction"><option value="">RX + TX</option><option>RX</option><option>TX</option></select> <select id="pf_type" aria-label="Packet type"><option value="">All types</option></select> <input id="pf_via" maxlength="32" placeholder="Via repeater..." aria-label="Via repeater"> <span id="pf_n" class="dim"></span></div>
  <table><thead><tr><th>Age</th><th>Dir</th><th>Type</th><th>Hops</th><th>Via</th><th>RSSI</th><th>SNR</th><th title="How far the SNR was above the weakest signal LoRa can decode at this spreading factor">Margin</th><th>Bytes</th></tr></thead><tbody id="pk"></tbody></table></div>
 <div class="card" id="s_rx"><h3>Reach</h3><div id="rx"></div></div>
 <div class="card" id="s_ct"><h3>Contacts</h3>
  <div class="row filt"><input id="cf_q" maxlength="32" placeholder="Search contacts..." aria-label="Search contacts"> <span id="cf_n" class="dim"></span></div>
  <table><thead><tr><th data-k="name" tabindex="0">Name</th><th data-k="type" tabindex="0">Type</th><th data-k="hops" tabindex="0">Hops</th><th data-k="heard" tabindex="0">Heard</th><th data-k="mv" tabindex="0">Battery</th><th>Repeater stats</th></tr></thead><tbody id="ct"></tbody></table></div>
 <div id="s_set">
 <div class="card" id="s_fw"><h3>Firmware update</h3>
  <p>Pick a Hoptics P4 app file (<code>hoptics_p4.bin</code>). After it uploads, someone must tap <b>Install</b> on the device screen. If the new version fails to start, the device goes back to the old one by itself.</p>
  <div id="ob" class="ban" hidden><b id="obt"></b><span id="obs"></span></div>
  <input type="file" id="fw" accept=".bin"> <button id="up">Upload</button> <button id="cancel" hidden>Cancel</button>
  <progress id="prog" max="100" value="0" hidden></progress><p id="omsg" class="msg"></p>
 </div>
 <div class="card" id="s_mq"><h3>MQTT observer</h3>
  <p>Sends every packet this node hears to the servers below, like an observer repeater. Needs Wi-Fi and the clock set (GPS or internet time).</p>
  <div class="row"><label><input type="checkbox" id="m_on"> Upload packets</label> <label>Region <input id="m_iata" maxlength="4" size="5"></label></div>
  <div class="row"><label><input type="checkbox" id="m_lm"> LetsMesh analyzer-us (signs in with this node's key)</label></div>
  <pre id="m_s1"></pre>
  <div class="row"><label><input type="checkbox" id="m_con"> Your own MQTT broker</label></div>
  <div class="row"><input id="m_url" size="42" placeholder="mqtts://host:8883 or wss://host:443/mqtt" maxlength="127">
   <select id="m_auth"><option value="2">Username + password</option><option value="1">Node key (like LetsMesh)</option><option value="0">No sign-in</option></select></div>
  <div class="row"><input id="m_user" placeholder="username" maxlength="63" autocomplete="off"> <input id="m_pass" type="password" placeholder="password" maxlength="95" autocomplete="new-password"> <label><input type="checkbox" id="m_clr"> clear saved password</label></div>
  <button id="m_save">Save</button> <span id="m_msg" class="msg"></span>
 </div>
 <div class="card" id="s_rd"><h3>Radio settings</h3>
  <p>Frequency, bandwidth and SF must match your local mesh. Coding rate, TX power and path hash size are yours. The radio retunes in place.</p>
  <div class="row"><select id="r_pre"></select> <label>MHz <input id="r_f" size="9" inputmode="decimal"></label>
   <label>BW <select id="r_bw"><option>62.5</option><option>125</option><option>250</option><option>500</option></select></label>
   <label>SF <select id="r_sf"><option>7</option><option>8</option><option>9</option><option>10</option><option>11</option><option>12</option></select></label></div>
  <div class="row"><label>Band <select id="r_band"></select></label> <label>CR 4/<select id="r_cr"><option>5</option><option>6</option><option>7</option><option>8</option></select></label>
   <label>TX dBm <input id="r_tx" type="number" size="4"></label> <label>Path hash <select id="r_ph"><option value="1">1 byte</option><option value="2">2 bytes</option><option value="3">3 bytes</option></select></label></div>
  <button id="r_save">Apply</button> <span id="r_msg" class="msg"></span>
 </div>
 <div class="card" id="s_cl"><h3>Command line</h3>
  <p>Reads this console and changes its radio settings. Type <code>help</code> for the commands.</p>
  <pre id="cl_o" role="log" tabindex="0" aria-label="Answers"></pre>
  <form id="cl_f" class="row"><input id="cl_i" maxlength="120" placeholder="Type a command, or help" aria-label="Command" autocomplete="off" autocapitalize="off" spellcheck="false"> <button>Send</button></form>
 </div>
 <div class="card" id="s_ft"><h3>Field tests</h3>
  <p>Coverage tests saved on the device's SD card. They hold GPS positions: they never leave the device unless you download them here.</p>
  <button id="ft_r">Refresh</button> <span id="ft_m" class="msg"></span>
  <table><thead><tr><th>File</th><th>Size</th><th></th></tr></thead><tbody id="ft"></tbody></table>
 </div>
 <div class="card" id="s_sd"><h3>SD card files</h3>
  <p>Files in the <code>files</code> folder of the device's SD card. Names: letters, digits, dot, dash and underscore; up to 32 MB each.</p>
  <input id="sd_f" type="file"> <button id="sd_up">Upload</button> <button id="sd_r">Refresh</button> <progress id="sd_p" max="100" value="0" hidden></progress> <span id="sd_m" class="msg"></span>
  <table><thead><tr><th>File</th><th>Size</th><th></th></tr></thead><tbody id="sd"></tbody></table>
 </div>
 </div>
</section>
</main>
<script src="/reach.js"></script><script src="/app.js"></script>
</body></html>
)HX";

// Sent after the list theme_web.h writes (HXT). Runs in the page's head, so the pick is there from the first paint.
static const char WEB_THEME_JS[] = R"HX((()=>{'use strict';
const R=document.documentElement,V=['bg','card','ln','tx','tx2','tx3','vi','cy','gr','am','rd','onbtn'];
let cur=0;
function set(i){cur=i;const[n,lt,pic,c]=HXT[i],own=n==='Hoptics'||n==='Plain';R.removeAttribute('style');
 R.className=n==='Plain'?'plain':own?'':'th'+(lt?' lt':'')+(pic?' art':'');if(own)return;
 c.split(' ').forEach((x,k)=>R.style.setProperty('--'+V[k],x));
 R.style.setProperty('--veil',`color-mix(in srgb,var(--bg) ${lt?45:40}%,transparent)`);if(pic)R.style.setProperty('--art',`url(/theme.jpg?t=${i})`);}
let saved=null;try{saved=localStorage.getItem('hx.theme');}catch(e){}   // storage blocked: Hoptics
set(Math.max(0,HXT.findIndex(t=>t[0]===saved)));
document.addEventListener('DOMContentLoaded',()=>{const s=document.getElementById('theme');HXT.forEach((t,i)=>s.add(new Option(t[0],String(i))));
 s.value=String(cur);s.hidden=false;s.addEventListener('change',()=>{set(Number(s.value));try{localStorage.setItem('hx.theme',HXT[cur][0]);}catch(e){}});});
})();
)HX";
static const char WEB_CSS[] = R"HX([hidden]{display:none!important}td,pre,#hname,.kv .v{unicode-bidi:isolate}
:root{--bg:#06090e;--ln:rgba(140,175,210,.11);--ln2:rgba(140,175,210,.22);--tx:#e7eef6;--tx2:#a3b3c4;--tx3:#6b7d90;--cy:#3ed6e0;--gr:#46e08a;--bl:#5b9df5;--vi:#a88bf2;--am:#f2a93b;--rd:#f87171;--mono:ui-monospace,SFMono-Regular,Menlo,Consolas,monospace;--fg:#fff;--q0:#3BE38A;--q1:#4FC3FF;--q2:#FFC46B;--q3:#FF4D4D;--q4:#8A94A6;--q5:#9AD1FF;--q6:#C79BFF;--q7:#FFD9A8;color-scheme:dark}
*{box-sizing:border-box}::selection{background:color-mix(in srgb,var(--cy) 30%,transparent)}
body{margin:0;min-height:100vh;color:var(--tx);font:14.5px/1.5 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif;font-variant-numeric:tabular-nums;-webkit-font-smoothing:antialiased;background:radial-gradient(1100px 560px at 8% -12%,color-mix(in srgb,var(--cy) 11%,transparent),transparent 62%),radial-gradient(900px 520px at 102% -6%,color-mix(in srgb,var(--vi) 9%,transparent),transparent 60%),var(--bg);background-attachment:fixed}
header{position:sticky;top:0;z-index:10;display:flex;gap:12px;align-items:center;padding:12px 22px;background:rgba(7,11,16,.74);backdrop-filter:blur(14px) saturate(150%);-webkit-backdrop-filter:blur(14px) saturate(150%);border-bottom:1px solid var(--ln)}
header svg{flex:none;filter:drop-shadow(0 0 8px color-mix(in srgb,var(--cy) 35%,transparent))}
header b{font-size:19px;font-weight:750;letter-spacing:.2em;background:linear-gradient(90deg,var(--cy),var(--vi));-webkit-background-clip:text;background-clip:text;color:transparent}
#hname{min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;font:12.5px var(--mono);color:var(--tx2);padding:4px 11px;border:1px solid var(--ln2);border-radius:999px;background:color-mix(in srgb,var(--fg) 2%,transparent)}#hname:empty{display:none}
#stale{color:var(--am);font-size:13px}header button{margin-left:auto;white-space:nowrap}
main{padding:24px 22px 48px;max-width:1180px;margin:auto}
.card{position:relative;overflow-x:auto;margin-bottom:16px;padding:18px 20px;border:1px solid var(--ln);border-radius:16px;background:linear-gradient(180deg,rgba(22,32,45,.82),rgba(12,18,26,.82));box-shadow:inset 0 1px 0 rgba(255,255,255,.045),0 14px 34px -18px rgba(0,0,0,.75);transition:border-color .2s}
.card:hover{border-color:var(--ln2)}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(240px,1fr));gap:16px;margin-bottom:16px}.grid .card{margin:0}
.grid .card::before{content:"";position:absolute;left:0;right:0;top:0;height:2px;background:linear-gradient(90deg,var(--ac),transparent 75%)}
.card{--ac:var(--cy)}.grid .card:nth-child(2){--ac:var(--gr)}.grid .card:nth-child(3){--ac:var(--bl)}.grid .card:nth-child(4){--ac:var(--vi)}
h2,h3{display:flex;align-items:center;gap:9px;margin:0 0 14px;color:var(--tx3);font-size:11.5px;font-weight:650;letter-spacing:.14em;text-transform:uppercase}
h3::before{content:"";width:6px;height:6px;border-radius:50%;background:var(--ac);box-shadow:0 0 8px var(--ac)}
.card h3:not(:first-child){margin-top:22px}h2{font-size:13px;color:var(--tx2)}
p{color:var(--tx2);margin:0 0 12px}p b,li b{color:var(--tx)}
.kv{display:grid;grid-template-columns:auto 1fr;gap:6px 14px;align-items:baseline}
.kv .k{color:var(--tx3);font-size:12.5px;white-space:nowrap}.kv .v{text-align:right;font:13px var(--mono);color:var(--tx);overflow-wrap:anywhere}
.kv .hero{grid-column:1/-1;display:flex;align-items:center;gap:9px;margin:0 0 8px;padding-bottom:12px;border-bottom:1px solid var(--ln);color:var(--fg);font-size:22px;font-weight:620;letter-spacing:-.01em;line-height:1.2;overflow-wrap:anywhere}
.kv .hero .u{font:13px var(--mono);color:var(--tx3);font-weight:400}
.hero.ok::before,.hero.warn::before,.hero.bad::before{content:"";flex:none;width:9px;height:9px;border-radius:50%;background:currentColor}
.hero.ok{color:var(--gr)}.hero.warn{color:var(--am)}.hero.bad{color:var(--rd)}.hero.warn::before{animation:pl 1.6s ease-in-out infinite}
@keyframes pl{50%{opacity:.25}}@media(prefers-reduced-motion:reduce){.hero.warn::before{animation:none}}
.v.ok{color:var(--gr)!important}.v.warn{color:var(--am)!important}.v.bad{color:var(--rd)!important}.v.mute{color:var(--tx3)!important}
pre{margin:6px 0 12px;padding:10px 12px;font:12.5px/1.6 var(--mono);color:var(--tx2);white-space:pre-wrap;overflow-wrap:anywhere;background:rgba(0,0,0,.28);border:1px solid var(--ln);border-radius:10px}pre:empty{display:none}#cl_o{max-height:280px;overflow:auto}#cl_i{flex:1;min-width:0}
table{width:100%;border-collapse:collapse;font:12.5px var(--mono)}
th{text-align:left;padding:8px 10px;color:var(--tx3);font:600 11px system-ui,sans-serif;letter-spacing:.08em;text-transform:uppercase;border-bottom:1px solid var(--ln2);white-space:nowrap}
td{text-align:left;padding:8px 10px;border-bottom:1px solid var(--ln);overflow-wrap:anywhere;color:var(--tx)}td:first-child{max-width:28ch}
tbody tr:last-child td{border-bottom:0}tbody tr{transition:background .12s}tbody tr:hover{background:color-mix(in srgb,var(--cy) 4.5%,transparent)}tr.help td{background:color-mix(in srgb,var(--rd) 13%,transparent)}
input,select{background:rgba(3,7,11,.65);color:var(--tx);border:1px solid var(--ln2);border-radius:10px;padding:9px 12px;font:inherit;font-size:14px;transition:border-color .15s,box-shadow .15s}
input:focus,select:focus{outline:none;border-color:var(--cy);box-shadow:0 0 0 3px color-mix(in srgb,var(--cy) 18%,transparent)}input::placeholder{color:var(--tx3)}
input[type=checkbox]{width:16px;height:16px;padding:0;accent-color:var(--cy);vertical-align:-3px;box-shadow:none}
input[type=file]{padding:5px;color:var(--tx2);max-width:100%}
input[type=file]::file-selector-button{margin-right:10px;padding:6px 12px;border:0;border-radius:8px;background:color-mix(in srgb,var(--fg) 7%,transparent);color:var(--tx);font:600 13px system-ui,sans-serif;cursor:pointer}
label{color:var(--tx2);font-size:13.5px}
button{border:0;border-radius:10px;padding:9px 16px;font:600 13.5px system-ui,sans-serif;cursor:pointer;color:var(--onbtn,#03171b);background:var(--btn,linear-gradient(180deg,#5ae6ee,#22c3d3));box-shadow:inset 0 1px 0 rgba(255,255,255,.35),0 6px 18px -8px color-mix(in srgb,var(--cy) 70%,transparent);transition:filter .15s,transform .08s,box-shadow .15s,background .15s}
button:hover{filter:brightness(1.08)}button:active{transform:translateY(1px)}button:focus-visible{outline:2px solid var(--cy);outline-offset:2px}
button:disabled{opacity:.45;cursor:not-allowed;filter:none;transform:none}
.b2,.st,header button{color:var(--tx);background:color-mix(in srgb,var(--fg) 4.5%,transparent);box-shadow:inset 0 0 0 1px var(--ln2)}
.b2:hover,.st:hover,header button:hover{background:color-mix(in srgb,var(--fg) 9%,transparent);filter:none}
.st{min-width:68px}.st.on{color:var(--cy);background:color-mix(in srgb,var(--cy) 11%,transparent);box-shadow:inset 0 0 0 1.5px var(--cy),0 0 0 3px color-mix(in srgb,var(--cy) 13%,transparent)}
.red{color:var(--onred,#fff);background:var(--red2,linear-gradient(180deg,#ff7a7a,#e5484d));box-shadow:inset 0 1px 0 rgba(255,255,255,.3),0 6px 20px -8px color-mix(in srgb,var(--rd) 80%,transparent);letter-spacing:.04em}
progress{-webkit-appearance:none;appearance:none;width:100%;height:6px;margin-top:10px;border:0;border-radius:99px;overflow:hidden;background:color-mix(in srgb,var(--fg) 7%,transparent)}
progress::-webkit-progress-bar{background:transparent}progress::-webkit-progress-value{background:linear-gradient(90deg,var(--cy),var(--vi));border-radius:99px}progress::-moz-progress-bar{background:linear-gradient(90deg,var(--cy),var(--vi));border-radius:99px}
.msg{color:var(--am);font-size:13px;min-height:1em}p.msg:empty{margin:0;min-height:0}
code{color:var(--cy);background:color-mix(in srgb,var(--cy) 9%,transparent);padding:1px 6px;border-radius:6px;font:12.5px var(--mono)}a{color:var(--cy)}
.ban{display:flex;flex-direction:column;gap:2px;border:1px solid;border-radius:12px;padding:12px 16px;margin-bottom:12px}.ban b{font-size:16px}.ban span{color:var(--tx2);font-size:13.5px}
.ban.ok{background:color-mix(in srgb,var(--gr) 8%,transparent);border-color:color-mix(in srgb,var(--gr) 40%,transparent)}.ban.ok b{color:var(--gr)}.ban.warn{background:color-mix(in srgb,var(--am) 8%,transparent);border-color:color-mix(in srgb,var(--am) 40%,transparent)}.ban.warn b{color:var(--am)}
.ban.bad{background:color-mix(in srgb,var(--rd) 9%,transparent);border-color:color-mix(in srgb,var(--rd) 45%,transparent)}.ban.bad b{color:var(--rd)}.ban.info{background:color-mix(in srgb,var(--cy) 7%,transparent);border-color:color-mix(in srgb,var(--cy) 38%,transparent)}.ban.info b{color:var(--cy)}
.row{margin:8px 0;display:flex;gap:10px;flex-wrap:wrap;align-items:center}
.dim{color:var(--tx3);font-size:13px}
.cqgrid{display:grid;grid-template-columns:minmax(0,1fr) minmax(0,1.4fr);gap:16px;margin:12px 0}@media(max-width:800px){.cqgrid{grid-template-columns:minmax(0,1fr)}}
#cq_map{display:block;width:100%;border:1px solid var(--ln);border-radius:12px;background:radial-gradient(circle at 50% 50%,color-mix(in srgb,var(--cy) 7%,transparent),transparent 70%),linear-gradient(color-mix(in srgb,var(--gl,#8cafd2) 5%,transparent) 1px,transparent 1px) 0 0/25px 25px,linear-gradient(90deg,color-mix(in srgb,var(--gl,#8cafd2) 5%,transparent) 1px,transparent 1px) 0 0/25px 25px,#04080c}
#cq_map text{font:11px system-ui;fill:var(--tx)}
details{margin-top:18px;padding-top:14px;border-top:1px solid var(--ln)}summary{cursor:pointer;color:var(--cy);font-weight:600}summary:hover{filter:brightness(1.15)}
#cq_lbl label{display:flex;gap:6px;align-items:center;font:12px var(--mono);color:var(--tx3)}#cq_qk .row input:first-child{width:9ch}
#login{max-width:440px;margin:10vh auto 0}#lf{display:flex;gap:10px}#code{flex:1;min-width:0;font-family:var(--mono);letter-spacing:.14em;text-transform:uppercase}
::-webkit-scrollbar{width:10px;height:10px}::-webkit-scrollbar-thumb{background:color-mix(in srgb,var(--fg) 9%,transparent);border-radius:99px;border:2px solid transparent;background-clip:padding-box}::-webkit-scrollbar-track{background:transparent}
html{scroll-behavior:smooth}@media(prefers-reduced-motion:reduce){html{scroll-behavior:auto}}
.chips{display:flex;gap:6px;margin-left:auto;flex-wrap:wrap}#chips[hidden]~#theme{margin-left:auto}#theme:not([hidden])~#logout{margin-left:0}header select{padding:6px 8px;font-size:13px;max-width:132px}
.chip{display:inline-flex;align-items:center;gap:6px;padding:4px 10px;border-radius:999px;font:600 12px system-ui,sans-serif;color:var(--tx2);text-decoration:none;background:color-mix(in srgb,var(--fg) 3.5%,transparent);border:1px solid var(--ln);transition:background .15s,color .15s}
.chip::before{content:"";width:7px;height:7px;border-radius:50%;background:var(--tx3)}.chip:hover{background:color-mix(in srgb,var(--fg) 8%,transparent);color:var(--tx)}
.chip.ok::before{background:var(--gr);box-shadow:0 0 6px var(--gr)}.chip.warn::before{background:var(--am);box-shadow:0 0 6px var(--am)}.chip.bad::before{background:var(--rd);box-shadow:0 0 6px var(--rd)}
.chip.pulse{color:var(--fg);background:color-mix(in srgb,var(--rd) 22%,transparent);border-color:color-mix(in srgb,var(--rd) 60%,transparent);animation:pl 1.2s ease-in-out infinite}
#jump{position:sticky;top:58px;z-index:9;display:flex;gap:4px;width:max-content;max-width:100%;margin:-6px 0 18px;padding:5px;overflow-x:auto;border:1px solid var(--ln);border-radius:12px;background:rgba(9,13,19,.95);box-shadow:0 8px 24px -10px rgba(0,0,0,.8);backdrop-filter:blur(12px);-webkit-backdrop-filter:blur(12px)}
#jump a{padding:6px 14px;border-radius:8px;color:var(--tx2);text-decoration:none;font:600 13px system-ui,sans-serif;white-space:nowrap;transition:background .15s,color .15s}
#jump a:hover{color:var(--tx);background:color-mix(in srgb,var(--fg) 5%,transparent)}#jump a.on{color:var(--cy);background:color-mix(in srgb,var(--cy) 10%,transparent)}
#s_status,#s_set,#dash .card{scroll-margin-top:118px}
.trend{grid-column:1/-1;margin-top:8px;padding-top:10px;border-top:1px solid var(--ln)}.trend .tt{display:flex;justify-content:space-between;gap:10px;margin-bottom:4px}
.spk{display:block;width:100%;height:34px;overflow:visible}
.bar{display:inline-block;width:44px;height:5px;margin-right:7px;vertical-align:middle;border-radius:99px;background:color-mix(in srgb,var(--fg) 8%,transparent);overflow:hidden}.bar i{display:block;height:100%;border-radius:99px;background:var(--tx3)}
.bar i.ok{background:var(--gr)}.bar i.warn{background:var(--am)}.bar i.bad{background:var(--rd)}.bat i{background:linear-gradient(90deg,var(--cy),var(--vi))}
td.mg.ok,td.fresh{color:var(--gr)}td.mg.warn{color:var(--am)}td.mg.bad{color:var(--rd)}td.old,tr.tx td{color:var(--tx3)}
td.dir{font:700 11px system-ui,sans-serif;letter-spacing:.06em}td.dir.rx{color:var(--cy)}td.dir.tx{color:var(--vi)}td.nil{color:var(--tx3);text-align:center;padding:18px}
th[data-k]{cursor:pointer;user-select:none}th[data-k]:hover{color:var(--tx)}th[aria-sort=ascending],th[aria-sort=descending]{color:var(--cy)}th[aria-sort=ascending]::after{content:" \25B4"}th[aria-sort=descending]::after{content:" \25BE"}
.filt input{flex:1;min-width:150px;max-width:280px}
h3.fh{cursor:pointer;user-select:none}h3.fh:hover{color:var(--tx2)}h3.fh:focus-visible{outline:2px solid var(--cy);outline-offset:4px;border-radius:4px}
h3.fh::after{content:"";margin-left:auto;width:7px;height:7px;border-right:1.5px solid var(--tx3);border-bottom:1.5px solid var(--tx3);transform:rotate(45deg);transition:transform .2s}
.card.fold h3.fh::after{transform:rotate(-45deg)}.card.fold{padding-bottom:4px}.card.fold>:not(h3:first-child){display:none!important}
@media(max-width:760px){#hname{display:none}header{flex-wrap:wrap;row-gap:8px}.chips{order:3;width:100%;margin-left:0;flex-wrap:nowrap;overflow-x:auto;scrollbar-width:none}header #theme{margin-left:auto}#jump{top:104px}#s_status,#s_set,#dash .card{scroll-margin-top:160px}}
@media(max-width:600px){main{padding:16px 12px 40px}header{padding:10px 14px}.card{padding:16px}.kv .hero{font-size:19px}}
#rx{--cyan:var(--cy);--green:var(--gr);--amber:var(--am);--red:var(--rd);--muted:var(--tx2);--line:var(--ln2);--card2:color-mix(in srgb,var(--fg) 5%,transparent);min-height:60px}#rx .lk th,#rx .lk td{font:inherit;font-size:13px;letter-spacing:0;text-transform:none;overflow-wrap:break-word;word-break:normal}.rxc{border:1px solid var(--ln);border-radius:14px;padding:14px 16px;background:color-mix(in srgb,var(--fg) 2%,transparent)}
/* the themes (theme.js sets the colours): .th any but Hoptics and Plain, .lt dark words on light, .art has a picture */
.plain body,.th body{background:var(--bg)}.lt{color-scheme:light}
.th{--gl:var(--tx2);--ln2:var(--ln);--bl:var(--vi);--fg:var(--tx);--btn:var(--cy);--red2:var(--rd);--onred:var(--card);--q0:var(--gr);--q1:var(--cy);--q2:var(--am);--q3:var(--rd);--q4:var(--tx3);--q5:var(--vi);--q6:var(--vi);--q7:var(--tx)}
.art body::before{content:"";position:fixed;inset:0;z-index:-1;background:linear-gradient(var(--veil),var(--veil)),var(--art) center/cover;pointer-events:none}
.th header,.th #jump{background:color-mix(in srgb,var(--bg) 94%,transparent)}.th .card{background:color-mix(in srgb,var(--card) 92%,transparent);box-shadow:none}
.th input,.th select,.th pre,.th #cq_map{background-color:var(--bg)}.th button{box-shadow:none}.th .b2,.th .st,.th header button{box-shadow:inset 0 0 0 1px var(--ln)}.th .st.on{box-shadow:inset 0 0 0 1.5px var(--cy)}
.th #jump a.on,.th .st.on,.th code{color:var(--tx)}.th header svg{filter:none}.th header stop{stop-color:var(--cy)}.th header circle[fill^="#"]{fill:var(--cy)}
.th #rx{--st:color-mix(in srgb,var(--bg) 88%,transparent);--ink:var(--tx);--stmu:var(--tx2);--ring:var(--ln);--opb:var(--bg)}
)HX";

static const char WEB_JS[] = R"HX('use strict';
const $=id=>document.getElementById(id);
const H={'X-Hoptics':'1'};
let timer=null,busy=false,inst=null,last=null;   // inst: an update waiting for its restart; last: previous status
function show(logged){$('login').hidden=logged;$('dash').hidden=!logged;$('logout').hidden=!logged;
 if(logged&&!timer){tick();mload();rload();ftload();sdload();timer=setInterval(tick,2000);} if(!logged&&timer){clearInterval(timer);timer=null;}}
function row(tb,cells){const tr=document.createElement('tr');for(const c of cells){const td=document.createElement('td');td.textContent=c??'-';tr.appendChild(td);}tb.appendChild(tr);}
function dur(s){return s<3600?Math.floor(s/60)+'m':s<172800?Math.floor(s/3600)+'h':Math.floor(s/86400)+'d';}
function rs(x){if(!x)return'';const p=[];p.push('up '+dur(x.up));if(x.noise)p.push('noise '+x.noise);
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
 sec(()=>{hpush(s);});
 sec(()=>{kv('node',[s.name||'(unnamed)'],[['ID',s.id],['Version',s.ver],['Uptime',upt(s.up)]]);});
 sec(()=>{const R=s.radio;kv('radio',R.ok?[R.freq,' MHz']:['Radio not found','','bad'],[['Preset',R.ok?R.tag:'-'],['LoRa',`SF${R.sf} \u00b7 ${R.bw}k \u00b7 CR${R.cr}`],['TX power',R.pwr+' dBm'],['Rx / Tx',`${R.rx} / ${R.tx}`],
  ['Errors',R.err?R.err+([R.err_weak?R.err_weak+' weak':'',R.err_strong?R.err_strong+' strong':''].filter(Boolean).join(', ').replace(/^(.+)$/,' ($1)')):'0',R.err?'warn':''],['Noise floor',R.noise?R.noise+' dBm':'not measured yet',R.noise?'':'mute'],['Airtime',R.air.toFixed(2)+'%']]);curSF=R.sf;
  const m=HI.rx.slice(-30).reduce((a,b)=>a+b,0);trend('radio','Heard \u00b7 last 5 min',`${m}/min`,spark(HI.rx,true,'var(--gr)'));
  trend('radio','Noise \u00b7 last 5 min',R.noise?R.noise+' dBm':'-',spark(HI.nf,false,'var(--bl)'));});
 sec(()=>{const G=s.gps;kv('gps',G.fix?['Fix',` ${G.sats} sats`,'ok']:G.data?['Searching','','warn']:['No GPS data','','bad'],
  G.fix?[['Satellites',`${G.sats} used of ${G.view}`],['HDOP',G.hdop.toFixed(1)],['Position',`${G.lat.toFixed(5)}, ${G.lon.toFixed(5)}`],['In adverts',G.share?'Shared (public)':'Off (share GPS is off)']]
  :G.data?[['In view',`${G.view} satellites`]]:[['Check','GPS wiring and power','warn']]);});
 sec(()=>{const W=s.wifi,D=s.diag,k=x=>Math.round(x/1024)+' KB',r=[['IP address',W.ip]];
  if(W.rssi)r.push(['Wi-Fi signal',W.rssi+' dBm',W.rssi>=-67?'ok':W.rssi>=-75?'warn':'bad']);
  r.push(['App slot \u2192 next',`${s.app.run} \u2192 ${s.app.next}`],['Free RAM',k(s.heap.int)],['Lowest / biggest',`${k(s.heap.int_min)} / ${k(s.heap.int_big)}`],['Free PSRAM',k(s.heap.ps)]);
  if(D){r.push(['Last restart',`${D.resets[0]||'?'} (#${D.boots})`]);if(D.resets.length>1)r.push(['Before that',D.resets.slice(1).join(', ')]);r.push(['Wi-Fi drops',`${D.wifi_drops} \u00b7 rejoins ${D.rejoins}`,D.wifi_drops?'warn':''])}
  kv('sys',['Wi-Fi',' '+W.ssid],r);if(W.rssi)trend('sys','Signal \u00b7 last 5 min',W.rssi+' dBm',spark(HI.ws,false,'var(--vi)'));});
 sec(()=>{PK=Array.isArray(s.packets)?s.packets:[];pkTypes();pkrender();});
 sec(()=>{CT=Array.isArray(s.contacts)?s.contacts:[];ctrender();});
 sec(()=>{chips(s);});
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
// The command line runs in this page, on the same requests as the cards: the console checks every change as it does theirs.
// The name, channels, team and keys stay on the touch screen.
const CLH=[];let CLA=0,CLB=false;
const CLT=`get radio            frequency,bandwidth,SF,CR
set radio 910.525,62.5,7,5
get tx / set tx 20   power, dBm
get path.hash.mode / set path.hash.mode 1    0, 1 or 2: 1, 2 or 3 bytes
presets / set preset <number>
advert               tell the mesh this node is here (one a minute)
neighbors            repeaters heard directly
contacts [text]      name, type, hops, last heard
packets              the last ones heard and sent
ver  name  stats  gps  wifi  mqtt  memory
clear                empty this window`;
function clsay(t){const o=$('cl_o');o.append(t+'\n');while(o.childNodes.length>300)o.firstChild.remove();o.scrollTop=o.scrollHeight;}
async function clget(u){const r=await fetch(u,{cache:'no-store'});if(r.status===401){show(false);throw Error('signed out');}const j=r.ok?await r.json().catch(()=>null):null;if(!j||typeof j!=='object')throw Error('the console is busy, try again');return j;}
async function clradio(x,ask){const C=(await clget('/api/radio')).cur,b=Object.assign({preset:-1,freq:C.freq,bw:C.bw,sf:C.sf,cr:C.cr,band:C.band,tx:C.tx,ph:C.ph},x);
 if(x.preset===undefined&&x.freq===undefined)b.preset=C.preset;   // only the power or the hash size: still that preset
 if(ask&&!confirm('Change the radio settings? Nodes on other settings will not hear this console.'))return'Not changed';
 const r=await fetch('/api/radio',{method:'POST',headers:{'X-Hoptics':'1','Content-Type':'application/json'},body:JSON.stringify(b)}),j=await r.json().catch(()=>({}));
 if(r.ok)setTimeout(rload,1500);return(r.ok?'OK - ':'Error: ')+(j.msg||r.status);}
async function clrun(t){const[a,b,...m]=t.split(/\s+/),k=[a,b].filter(Boolean).join(' ').toLowerCase(),c=a.toLowerCase(),v=m.join(' '),N=x=>/^-?\d+(\.\d+)?$/.test(x)?Number(x):NaN;
 if(c==='help'||c==='?')return CLT;
 if(k==='get radio'){const C=(await clget('/api/radio')).cur;return`> ${Number(C.freq).toFixed(3)},${C.bw},${C.sf},${C.cr}`;}
 if(k==='get tx')return'> '+(await clget('/api/radio')).cur.tx;
 if(k==='get path.hash.mode')return'> '+((await clget('/api/radio')).cur.ph-1);
 if(c==='presets'||k==='get preset'){const R=await clget('/api/radio');return R.presets.map((p,i)=>`${i===R.cur.preset?'*':' '} ${i}  ${p.name}  ${Number(p.freq).toFixed(3)},${p.bw},${p.sf},${p.cr}`).join('\n')+(R.cur.preset<0?'\n* Custom':'');}
 if(k==='set radio'){const p=v.split(/[\s,]+/).map(N);if(p.length!==4||p.some(Number.isNaN))return'Error: set radio <MHz>,<kHz>,<SF>,<CR>, e.g. set radio 910.525,62.5,7,5';return clradio({freq:p[0],bw:p[1],sf:p[2],cr:p[3]},true);}
 if(k==='set tx'){const n=N(v),R=await clget('/api/radio');if(!Number.isInteger(n)||n<R.tx_min||n>R.tx_max)return`Error: a whole number, ${R.tx_min} to ${R.tx_max}`;return clradio({tx:n});}
 if(k==='set path.hash.mode'){const n=N(v);return[0,1,2].includes(n)?clradio({ph:n+1}):'Error: 0, 1 or 2';}
 if(k==='set preset'){const n=N(v),R=await clget('/api/radio');return Number.isInteger(n)&&R.presets[n]?clradio({preset:n},true):'Error: a number from: presets';}
 if(c==='advert'){const r=await fetch('/api/advert',{method:'POST',headers:H}),j=await r.json().catch(()=>({}));return r.ok?'OK - Advert sent':'Error: '+(j.error||r.status);}
 if(['ver','name','stats','gps','wifi','mqtt','memory','neighbors','contacts','packets'].includes(c)){const s=await clget('/api/status'),R=s.radio,G=s.gps,W=s.wifi,K=x=>Math.round(x/1024)+' KB';
  if(c==='ver')return'Hoptics P4 '+s.ver;if(c==='name')return(s.name||'(unnamed)')+'\n'+s.id;
  if(c==='stats')return`Up ${upt(s.up)}\nHeard ${R.rx}, sent ${R.tx}, errors ${R.err}\nNoise floor ${R.noise?R.noise+' dBm':'not measured yet'}\nAirtime ${R.air.toFixed(2)}%`;
  if(c==='gps')return G.fix?`Fix, ${G.sats} of ${G.view} satellites\n${G.lat.toFixed(5)}, ${G.lon.toFixed(5)}\nIn adverts: ${G.share?'yes':'no'}`:G.data?`Searching, ${G.view} satellites in view`:'No GPS data';
  if(c==='wifi')return`${W.ssid}\n${W.ip}\n${W.rssi} dBm`;if(c==='memory')return`Free RAM ${K(s.heap.int)} (lowest ${K(s.heap.int_min)})\nFree PSRAM ${K(s.heap.ps)}`;
  if(c==='mqtt')return s.mqtt.slots.map((x,i)=>`${i?'Custom':'LetsMesh'}: ${x.on?x.up?'connected, '+x.sent+' sent':x.note||'connecting':'off'}`).join('\n');
  if(c==='packets')return s.packets.map(p=>`${ago(p.age)} ${p.tx?'sent':'heard'} ${p.type} ${p.hops} hops${p.via?' via '+p.via:''}${p.tx?'':` ${p.rssi} dBm, SNR ${p.snr}`}`).join('\n')||'None yet';
  const q=c==='contacts'?[b,...m].filter(Boolean).join(' ').toLowerCase():'',L=s.contacts.filter(x=>c==='contacts'?x.name.toLowerCase().includes(q):x.hops===0&&/^rep/i.test(x.type));
  return L.map(x=>`${x.name}  ${x.type}  ${x.hops===255?'-':x.hops+' hops'}  ${ago(x.heard)}`).join('\n')||'None';}
 return'Error: unknown command. Type help.';}
$('cl_f').addEventListener('submit',async e=>{e.preventDefault();const i=$('cl_i'),t=i.value.trim();if(!t||CLB)return;i.value='';if(CLH[CLH.length-1]!==t)CLH.push(t);if(CLH.length>50)CLH.shift();CLA=CLH.length;
 if(t==='clear'){$('cl_o').replaceChildren();return;}clsay('> '+t);CLB=true;try{clsay(await clrun(t));}catch(x){clsay('Error: '+(x instanceof TypeError?'no answer from the console':x.message));}CLB=false;});
$('cl_i').addEventListener('keydown',e=>{if(e.key!=='ArrowUp'&&e.key!=='ArrowDown')return;e.preventDefault();CLA=Math.max(0,Math.min(CLH.length,CLA+(e.key==='ArrowUp'?-1:1)));$('cl_i').value=CLH[CLA]||'';});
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
const CQ_COL=[0,1,2,3,4,5,5,5].map(i=>`var(--q${i})`),CQ_MK=['Rally point','Hazard','Water','Medical','Checkpoint','Note'];
const CQ_ROLE=['','Lead','Medic','Sweep','Driver'],CQ_TOK=['OK','MOVE','RALLY','OUT','S1','S2','S3'],CQ_ST=['OK','MOVE','RALLY','HELP','OUT','S1','S2','S3'];
let CQ=null,cqMsg=-1,cqSetup=false;
async function cq(op,x){const r=await fetch('/api/chq',{method:'POST',headers:{'X-Hoptics':'1','Content-Type':'application/json'},body:JSON.stringify(Object.assign({op},x||{}))}).catch(()=>null);
 if(!r){$('cq_msg').textContent='No answer from the console';return;}const j=await r.json().catch(()=>({}));if(!r.ok)$('cq_msg').textContent=j.msg||('Error '+r.status);else{$('cq_msg').textContent='Sending...';setTimeout(cload,700);}}
async function cload(){if($('dash').hidden)return;const r=await fetch('/api/chq',{cache:'no-store'}).catch(()=>null);if(!r||!r.ok)return;const c=await r.json().catch(()=>null);if(!c||typeof c!=='object')return;
 try{crender(c);}catch(e){$('cq_msg').textContent='Some team data could not be shown';}}
// status card: a big headline [text, unit, state] then label/value rows [label, value, state]; textContent only
function kv(id,h,rows){const d=$(id),t=el('div',String(h[0]??'-'),'hero'+(h[2]?' '+h[2]:''));if(h[1])t.append(el('span',h[1],'u'));d.replaceChildren(t);
 for(const[k,v,c]of rows)d.append(el('span',k,'k'),el('span',String(v??'-'),'v'+(c?' '+c:'')));}
function el(t,txt,cls){const e=document.createElement(t);if(txt!==undefined)e.textContent=txt;if(cls)e.className=cls;return e;}
function stName(c,i){return(Array.isArray(c.st)&&typeof c.st[i]==='string'&&c.st[i])||CQ_ST[i]||'?';}
function km(a,b){const R=6371,r=Math.PI/180,dl=(b[0]-a[0])*r,dn=(b[1]-a[1])*r,x=Math.sin(dl/2)**2+Math.cos(a[0]*r)*Math.cos(b[0]*r)*Math.sin(dn/2)**2;return 2*R*Math.atan2(Math.sqrt(x),Math.sqrt(1-x));}
function dir(a,b){const r=Math.PI/180,y=Math.sin((b[1]-a[1])*r)*Math.cos(b[0]*r),x=Math.cos(a[0]*r)*Math.sin(b[0]*r)-Math.sin(a[0]*r)*Math.cos(b[0]*r)*Math.cos((b[1]-a[1])*r);
 return['N','NE','E','SE','S','SW','W','NW'][Math.round(((Math.atan2(y,x)/r)+360)%360/45)%8];}
function where(c,p){if(!Array.isArray(p))return'no position';const ll=p[0].toFixed(5)+', '+p[1].toFixed(5);if(!Array.isArray(c.pos))return ll;
 const d=km(c.pos,p);return(d<1?Math.round(d*1000)+' m ':d.toFixed(1)+' km ')+dir(c.pos,p)+' \u00b7 '+ll;}
function crender(c){CQ=c;
 $('cq_off').hidden=!!c.on;$('cq_on').hidden=!c.on;if(!c.on){alerts(c,[]);return;}
 const now=c.now||0,age=t=>t&&now?ago(now-t):'-';
 $('cq_team').textContent=c.team;$('cq_sub').textContent=(c.chan?'':'channel being set up \u00b7 ')+'you: '+stName(c,c.my)+(c.beacon?` \u00b7 beacon every ${c.beacon} min`:'');
 if(c.msg_n!==cqMsg){cqMsg=c.msg_n;if(c.msg)$('cq_msg').textContent=c.msg;}
 const R=Array.isArray(c.runners)?c.runners:[];
 try{alerts(c,R);}catch(e){}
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
  const x=el('td',e.x);if(e.k===2)x.style.color='var(--rd)';else if(e.k===6)x.style.color='var(--am)';tr.append(el('td',t),el('td',e.w),x);lb.append(tr);}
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
  else{s.setAttribute('cx',X(p));s.setAttribute('cy',Y(p));s.setAttribute('r',r);}s.style.fill=col;sv.append(s);
  if(label){const t=document.createElementNS(NS,'text');t.setAttribute('x',X(p)+r+3);t.setAttribute('y',Y(p)+4);t.textContent=label;sv.append(t);}};
 for(const m of M)if(Array.isArray(m.pos))dot(m.pos,4,'var(--q6)',(CQ_MK[m.k]||'')[0]+(m.l?' '+m.l:''),true);
 if(Array.isArray(c.pos))dot(c.pos,6,'var(--q7)','Console',true);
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
// ---------------- dashboard extras (browser only): header chips, trends, packet/contact tables, folding cards, help alerts ----------------
const LS={get(k,d){try{const v=localStorage.getItem('hx_'+k);return v===null?d:JSON.parse(v);}catch(e){return d;}},set(k,v){try{localStorage.setItem('hx_'+k,JSON.stringify(v));}catch(e){}}};
const SVGNS='http://www.w3.org/2000/svg',HN=150,HI={rx:[],nf:[],ws:[]};   // 150 polls x 2 s = the last 5 minutes
let prevRx=null,curSF=9,PK=[],CT=[],helpN=0,flashT=null,AC=null;const helpSeen=new Set(),T0=document.title;
function upt(s){const d=Math.floor(s/86400),h=Math.floor(s/3600)%24,m=Math.floor(s/60)%60;return d?`${d}d ${h}h ${m}m`:h?`${h}h ${m}m`:`${m}m`;}
function fresh(a,f,o){return a<0?'old':a<f?'fresh':a>o?'old':'';}
function hpush(s){const R=s.radio||{},W=s.wifi||{},P=(a,v)=>{a.push(v);if(a.length>HN)a.shift();};
 P(HI.rx,prevRx===null||!(R.rx>=prevRx)?0:R.rx-prevRx);prevRx=R.rx;P(HI.nf,R.noise||null);P(HI.ws,W.rssi||null);}
function spark(v,bar,col){const w=240,h=34,s=document.createElementNS(SVGNS,'svg');s.setAttribute('viewBox',`0 0 ${w} ${h}`);s.setAttribute('preserveAspectRatio','none');s.setAttribute('class','spk');s.setAttribute('aria-hidden','true');
 const n=v.filter(x=>x!==null);if(n.length<2)return s;let lo=bar?0:Math.min(...n),hi=Math.max(...n);if(hi-lo<2){hi+=1;if(!bar)lo-=1;}
 const X=i=>(i+HN-v.length)*w/(HN-1),Y=x=>h-1-(x-lo)/(hi-lo)*(h-3),add=(t,a)=>{const e=document.createElementNS(SVGNS,t);for(const k in a)e.setAttribute(k,a[k]);s.append(e);};
 if(bar){v.forEach((x,i)=>{if(x>0)add('rect',{x:X(i)-.6,y:Y(x),width:1.3,height:h-1-Y(x),fill:col});});return s;}
 let d='',a='',open=false,x0=0;v.forEach((x,i)=>{if(x===null){if(open)a+=`L${X(i-1)},${h}L${x0},${h}Z`;open=false;return;}
  const p=`${X(i).toFixed(1)},${Y(x).toFixed(1)}`;if(!open){x0=X(i).toFixed(1);d+='M'+p;a+=`M${x0},${h}L${p}`;open=true;}else{d+='L'+p;a+='L'+p;}});
 if(open)a+=`L${X(v.length-1)},${h}L${x0},${h}Z`;
 add('path',{d:a,fill:col,'fill-opacity':'.12'});add('path',{d,fill:'none',stroke:col,'stroke-width':'1.6','vector-effect':'non-scaling-stroke','stroke-linejoin':'round'});return s;}
function trend(id,label,val,svg){const d=el('div',undefined,'trend'),t=el('div',undefined,'tt');t.append(el('span',label,'k'),el('span',val,'v'));d.append(t,svg);$(id).append(d);}
function chips(s){const c=$('chips');c.hidden=false;c.replaceChildren();const add=(t,st,href,tip)=>{const a=el('a',t,'chip '+st);a.href=href;a.title=tip;c.append(a);};
 const R=s.radio||{},G=s.gps||{},W=s.wifi||{};
 if(helpN)add(`NEED HELP (${helpN})`,'bad pulse','#cq','A team member is calling for help');
 add('Radio',R.ok?'ok':'bad','#s_status',R.ok?`${R.freq} MHz \u00b7 SF${R.sf}`:'Radio not found');
 add('GPS',G.fix?'ok':G.data?'warn':'bad','#s_status',G.fix?`Fix \u00b7 ${G.sats} satellites`:G.data?'Searching for a fix':'No GPS data');
 if(s.mqtt&&Array.isArray(s.mqtt.slots)){const S=s.mqtt.slots.filter(x=>x.on),u=S.filter(x=>x.up).length;add('MQTT',!S.length?'off':u===S.length?'ok':u?'warn':'bad','#s_mq',S.length?`${u} of ${S.length} servers connected`:'Observer uploads are off');}
 add('Wi-Fi',!W.rssi?'off':W.rssi>=-67?'ok':W.rssi>=-75?'warn':'bad','#s_status',W.rssi?`${W.ssid} \u00b7 ${W.rssi} dBm`:'No signal reading');}
// Lowest SNR the SX126x can demodulate per spreading factor (Semtech datasheet)
const SNRF={5:-2.5,6:-5,7:-7.5,8:-10,9:-12.5,10:-15,11:-17.5,12:-20};
function pkTypes(){const sel=$('pf_type'),cur=sel.value,T=[...new Set(PK.map(p=>String(p.type)))].sort();if(cur&&!T.includes(cur))T.push(cur);
 if(T.join('\n')!==[...sel.options].slice(1).map(o=>o.value).join('\n')){sel.replaceChildren(new Option('All types',''));for(const t of T)sel.add(new Option(t,t));sel.value=cur;}}
function nilrow(tb,n,t){const tr=el('tr'),td=el('td',t,'nil');td.colSpan=n;tr.append(td);tb.append(tr);}
function pkrender(){const tb=$('pk');tb.replaceChildren();const fd=$('pf_dir').value,ft=$('pf_type').value,fv=$('pf_via').value.trim().toLowerCase();let n=0;
 for(const p of PK){if(fd&&(fd==='TX')!==!!p.tx)continue;if(ft&&String(p.type)!==ft)continue;if(fv&&!String(p.via||'').toLowerCase().includes(fv))continue;n++;
  const tr=el('tr');if(p.tx)tr.className='tx';const m=p.tx?null:p.snr-(SNRF[curSF]??-12.5),mc=m===null?'':m>=10?'ok':m>=5?'warn':'bad',sig=el('td');
  if(!p.tx){const b=el('span',undefined,'bar'),f=el('i',undefined,mc);f.style.width=Math.max(5,Math.min(100,(p.rssi+130)/70*100))+'%';b.append(f);sig.append(b,p.rssi.toFixed(0));}
  tr.append(el('td',ago(p.age),fresh(p.age,30,600)),el('td',p.tx?'TX':'RX',p.tx?'dir tx':'dir rx'),el('td',String(p.type)),el('td',String(p.hops)),el('td',p.via||'-'),sig,
   el('td',p.tx?'':p.snr.toFixed(1)),el('td',m===null?'':(m>=0?'+':'')+m.toFixed(1)+' dB','mg '+mc),el('td',String(p.len)));tb.append(tr);}
 if(!n)nilrow(tb,9,PK.length?'No packets match the filter.':'No packets heard yet.');$('pf_n').textContent=PK.length?`${n} of ${PK.length}`:'';}
['pf_dir','pf_type'].forEach(i=>$(i).addEventListener('change',pkrender));$('pf_via').addEventListener('input',pkrender);
let cSort=LS.get('csort',['heard',1]);if(!Array.isArray(cSort))cSort=['heard',1];
function ctrender(){const tb=$('ct');tb.replaceChildren();const q=$('cf_q').value.trim().toLowerCase(),[k,dn]=cSort;
 const val=c=>k==='name'?String(c.name||'').toLowerCase():k==='type'?String(c.type):k==='hops'?c.hops:k==='heard'?(c.heard<0?1e12:c.heard):k==='mv'?(c.rs&&c.rs.mv?c.rs.mv:-1):0;
 const L=CT.filter(c=>!q||String(c.name||'').toLowerCase().includes(q)).sort((a,b)=>{const x=val(a),y=val(b);return(x<y?-1:x>y?1:0)*dn;});
 for(const c of L){const tr=el('tr'),bt=el('td');
  if(c.rs&&c.rs.mv){const v=c.rs.mv/1000,b=el('span',undefined,'bar bat'),f=el('i');f.style.width=Math.max(5,Math.min(100,(v-3)/1.2*100))+'%';b.append(f);bt.append(b,v.toFixed(2)+' V');}else bt.textContent='-';
  tr.append(el('td',c.name||'?'),el('td',String(c.type)),el('td',c.hops===255?'flood':String(c.hops)),el('td',ago(c.heard),fresh(c.heard,300,86400)),bt,el('td',rs(c.rs)||'-'));tb.append(tr);}
 if(!L.length)nilrow(tb,6,CT.length?'No contacts match the search.':'No contacts yet.');$('cf_n').textContent=CT.length?`${L.length} of ${CT.length}`:'';
 document.querySelectorAll('#s_ct th[data-k]').forEach(th=>th.setAttribute('aria-sort',th.dataset.k===k?(dn>0?'ascending':'descending'):'none'));}
$('cf_q').addEventListener('input',ctrender);
document.querySelectorAll('#s_ct th[data-k]').forEach(th=>{const go=()=>{cSort=cSort[0]===th.dataset.k?[cSort[0],-cSort[1]]:[th.dataset.k,1];LS.set('csort',cSort);ctrender();};
 th.addEventListener('click',go);th.addEventListener('keydown',e=>{if(e.key==='Enter'||e.key===' '){e.preventDefault();go();}});});
// fold cards by tapping their title; the browser remembers which
const FOLD=new Set(LS.get('fold',[]));
document.querySelectorAll('#dash .card[id]').forEach(c=>{const h=c.querySelector(':scope>h3');if(!h)return;h.classList.add('fh');h.tabIndex=0;h.setAttribute('role','button');
 const set=f=>{c.classList.toggle('fold',f);h.setAttribute('aria-expanded',String(!f));};set(FOLD.has(c.id));
 const tg=()=>{const f=!c.classList.contains('fold');set(f);if(f)FOLD.add(c.id);else FOLD.delete(c.id);LS.set('fold',[...FOLD]);};
 h.addEventListener('click',tg);h.addEventListener('keydown',e=>{if(e.key==='Enter'||e.key===' '){e.preventDefault();tg();}});});
// jump links open a folded card and mark the section in view
document.addEventListener('click',e=>{const a=e.target.closest&&e.target.closest('a[href^="#"]');if(!a)return;const t=document.getElementById(a.hash.slice(1));
 if(t&&t.classList.contains('fold'))t.querySelector(':scope>h3').click();});
if('IntersectionObserver' in window){const io=new IntersectionObserver(E=>{for(const e of E)if(e.isIntersecting)document.querySelectorAll('#jump a').forEach(a=>a.classList.toggle('on',a.hash==='#'+e.target.id));},{rootMargin:'-40% 0px -55% 0px'});
 ['s_status','cq','s_pk','s_ct','s_set'].forEach(i=>io.observe($(i)));}
// NEED HELP alerts: the tab title flashes; a desktop notification and a sound if switched on (kept in this browser)
function beep(){try{AC=AC||new AudioContext();AC.resume();const t=AC.currentTime;for(let i=0;i<3;i++){const o=AC.createOscillator(),g=AC.createGain(),s0=t+i*.26;
 o.type='square';o.frequency.value=i%2?660:880;g.gain.setValueAtTime(.0001,s0);g.gain.exponentialRampToValueAtTime(.12,s0+.02);g.gain.exponentialRampToValueAtTime(.0001,s0+.22);o.connect(g).connect(AC.destination);o.start(s0);o.stop(s0+.24);}}catch(e){}}
function alerts(c,R){const L=R.filter(u=>u.help&&!u.me&&!u.acked);helpN=L.length;
 for(const u of L){const key=u.n+'|'+u.ts;if(helpSeen.has(key))continue;helpSeen.add(key);if($('al_snd').checked)beep();
  if($('al_ntf').checked&&'Notification' in window&&Notification.permission==='granted'){try{new Notification('NEED HELP: '+(u.n||'?'),{body:(u.note?u.note+' \u00b7 ':'')+where(c,u.pos),tag:'hx-help-'+u.n,requireInteraction:true});}catch(e){}}}
 if(helpN&&!flashT){let o=0;flashT=setInterval(()=>{document.title=(o^=1)?`\u26a0 NEED HELP (${helpN})`:T0;},1000);}
 if(!helpN&&flashT){clearInterval(flashT);flashT=null;document.title=T0;}}
$('al_snd').checked=!!LS.get('al_snd',false);$('al_ntf').checked=!!LS.get('al_ntf',false)&&'Notification' in window&&Notification.permission==='granted';
$('al_snd').addEventListener('change',e=>{LS.set('al_snd',e.target.checked);if(e.target.checked)beep();});
document.addEventListener('pointerdown',()=>{if($('al_snd').checked){try{AC=AC||new AudioContext();AC.resume();}catch(e){}}},{once:true});   // browsers only allow sound after a tap
$('al_ntf').addEventListener('change',async e=>{const x=e.target;$('al_m').textContent='';if(!x.checked){LS.set('al_ntf',false);return;}
 if(!('Notification' in window)||!window.isSecureContext){x.checked=false;$('al_m').textContent='This browser does not allow notifications from this page.';return;}
 const p=await Notification.requestPermission().catch(()=>'denied');x.checked=p==='granted';LS.set('al_ntf',x.checked);
 if(!x.checked)$('al_m').textContent='Notifications are blocked for this page in the browser settings.';});
// Reach (web/reach.js): where this console's packets go. Its data is read, and its server asked, only once the card has been scrolled to
let RX=null,RXD=null,RXT=0;
async function rxload(){if($('dash').hidden)return;const r=await fetch('/api/reach/data',{cache:'no-store'}).catch(()=>null);if(r&&r.ok)RXD=await r.json().catch(()=>RXD)||RXD;if(RXD)RXD.now=Date.now()/1000;}
const rxwhy=async r=>(await r.json().catch(()=>({}))).error||'No answer ('+r.status+')',rxpost=(u,o)=>fetch(u,{method:'POST',headers:{'X-Hoptics':'1','Content-Type':'application/json'},body:o?JSON.stringify(o):undefined});
function rxpk(){const o=[];if(!RXD)return o;const fl=t=>t===0||t===1,had=new Set();
 for(const p of RXD.packets||[]){const at=Math.round(RXD.now-p.age);had.add(p.h+(p.p[0]||''));o.push({seq:'r'+p.h+at+p.p.join(''),at,tx:false,type:p.ty,flood:fl(p.rt)&&p.ty!==9,snr:p.snr,hash8:p.h.slice(0,8),hash:p.h,path:p.p,cut:p.p.length<p.n});}
 for(const s of RXD.sent||[]){const at=Math.round(RXD.now-s.age),x={type:s.ty,flood:fl(s.rt)&&s.ty!==9,hash8:s.h.slice(0,8),hash:s.h};o.push(Object.assign({seq:'s'+s.id,at,tx:true,snr:null,path:[]},x));
  for(const b of s.by||[])if(!had.has(s.h+b[0]))o.push(Object.assign({seq:'b'+s.id+b[0],at:at+2,tx:false,snr:b[1],path:[b[0]]},x));}
 return o.sort((a,b)=>a.at-b.at);}
function rxstart(){if(RX||typeof HxReach==='undefined')return;
 const zz=ms=>new Promise(r=>setTimeout(r,ms));
 RX=HxReach.mount($('rx'),{card:'rxc',
  me:()=>RXD?{name:RXD.name,key:RXD.key,lat:RXD.lat??null,lon:RXD.lon??null,sf:RXD.sf}:{},
  nodes:()=>((RXD&&RXD.nodes)||[]).map(n=>({key:n.k,name:n.n,lat:n.lat??null,lon:n.lon??null,repeater:n.t===2||n.t===3,heard:n.heard})),
  packets:rxpk,read:p=>({type:p.type,flood:p.flood,path:p.flood?p.path.map(x=>x.toUpperCase()):[],hash:p.hash,cut:p.cut}),
  server:()=>(RXD&&RXD.server)||'',
  ask:async(k,a,d)=>{let r;for(let i=0;;i++){r=await rxpost('/api/reach',{k,a,d:d||0});if(r.status!==429||i>9)break;await zz(1500);}
   if(!r.ok)throw new Error(await rxwhy(r)+'.');const id=(await r.json()).id;
   for(const t0=Date.now();Date.now()-t0<100000;){await zz(k==='links'?1200:400);const g=await fetch('/api/reach?id='+id,{cache:'no-store'});if(g.status===202)continue;
    if(g.ok)try{return await g.json();}catch(e){throw new Error("Its reply wasn't understood.");}
    const w=await rxwhy(g);if(w==='not found')return null;throw new Error(w.replace(/\.?$/,'.'));}
   throw new Error('It took too long.');},
  advert:async()=>{const r=await rxpost('/api/advert');if(!r.ok)throw new Error(await rxwhy(r)+'.');setTimeout(rxload,1500);},
  trace:async c=>{const r=await rxpost('/api/trace',{p:c.join('')});if(!r.ok)throw new Error(await rxwhy(r)+'.');
   for(const t0=Date.now();Date.now()-t0<60000;){await zz(1500);const g=await fetch('/api/trace',{cache:'no-store'});if(!g.ok)continue;const t=await g.json();if(t.done)return{snr:t.snr,back:t.back};if(!t.busy)break;}return null;}});
 rxload().then(()=>RX.show());RXT=setInterval(rxload,3000);}
if('IntersectionObserver' in window)new IntersectionObserver((E,io)=>{if(E.some(e=>e.isIntersecting)){io.disconnect();rxstart();}}).observe($('rx'));else rxstart();
setInterval(cload,3000);
fetch('/api/status',{cache:'no-store'}).then(r=>{show(r.ok);if(r.ok)cload();}).catch(()=>show(false));
)HX";
