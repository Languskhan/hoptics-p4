// Hoptics Reach: where your packets go. One page for every Hoptics dashboard: the companion page and the M7, RC32, G2 and
// V4 dashboards bundle this file, and each hands it an adapter (what this radio has heard, and how to ask, send and trace).
//
// Everything from the air or from a server is hostile: replies are checked field by field in the parse functions, every
// list is capped, and outside text only ever reaches the page as text (textContent), never as markup. Nothing is sent
// on the mesh, and no server is asked, until the owner opens Reach or presses a button. No server is ever set for them.
//
// The sums (follow, testVerdict...) are Hoptics Scope's frontend/src/reachlib.js. MIT licence.
const HxReach = (() => {
  'use strict';
  const RAD = Math.PI / 180;
  const placed = (p) => !!p && p.lat != null && p.lon != null && isFinite(p.lat) && isFinite(p.lon) && Math.abs(p.lat) <= 85 && Math.abs(p.lon) <= 180 && !(Math.abs(p.lat) < 0.01 && Math.abs(p.lon) < 0.01);
  function kmBetween(a, b) {
    if (!placed(a) || !placed(b)) return null;
    const s = Math.sin(((b.lat - a.lat) * RAD) / 2) ** 2 + Math.cos(a.lat * RAD) * Math.cos(b.lat * RAD) * Math.sin(((b.lon - a.lon) * RAD) / 2) ** 2;
    return 12742 * Math.asin(Math.min(1, Math.sqrt(s)));
  }
  function bearing(a, b) {
    const y = Math.sin((b.lon - a.lon) * RAD) * Math.cos(b.lat * RAD);
    return (Math.atan2(y, Math.cos(a.lat * RAD) * Math.sin(b.lat * RAD) - Math.sin(a.lat * RAD) * Math.cos(b.lat * RAD) * Math.cos((b.lon - a.lon) * RAD)) / RAD + 360) % 360;
  }

  // Which repeater a path code means. `list` is [{name, lat, lon}] of the ones it could be; with more than one, the
  // nearest to where the packet just was is taken and marked as a guess.
  function choose(list, sure, near) {
    if (!list?.length) return { name: '', lat: null, lon: null, guess: true };
    const at = list.filter(placed);
    const best = list.length === 1 || !at.length ? list[0] : placed(near) ? at.map((n) => [kmBetween(near, n), n]).sort((a, b) => a[0] - b[0])[0][1] : at[0];
    return { name: best.name || '', lat: placed(best) ? best.lat : null, lon: placed(best) ? best.lon : null, guess: !(sure && list.length === 1) };
  }

  // The repeaters heard directly, most heard first. codes: last hop code -> times; nodes: nearest first. A code that fits
  // more than one is a guess (the nearest); one that fits none keeps its code as its name.
  function lastHops(codes, nodes) {
    const out = [];
    // one repeater can hand packets over under short and long codes: a short one counts for the only longer one it starts
    const all = [...codes.keys()], ends = all.filter((c) => !all.some((x) => x !== c && x.startsWith(c))), sum = new Map();
    for (const [c, n] of codes) { const m = ends.filter((x) => x.startsWith(c)), k = m.length === 1 ? m[0] : c; if (m.length < 2) sum.set(k, (sum.get(k) || 0) + n); }
    for (const [c] of [...sum].sort((a, b) => b[1] - a[1])) {
      const fit = nodes.filter((n) => n.key.toUpperCase().startsWith(c)), n = fit.find((x) => x.heard) || fit[0] || { key: c, name: '', lat: null, lon: null };
      if (!out.some((o) => o.key === n.key)) out.push(fit.length > 1 ? { ...n, guess: true } : n);
    }
    return out;
  }

  // A packet's reports -> the tree of repeaters that carried it and the observers at its ends.
  //   reports  [{o: observer key, n: name, s: snr, p: [hop codes]}]
  //   look     (code) -> { list: [{name, lat, lon}], sure } for a hop code
  //   seen     (observer key) -> { lat, lon, region } or null
  //   me       this repeater's key in hex (any length from 6 digits), at = its { lat, lon }
  //   origin   { name, lat, lon } when the sender is known (adverts)
  function follow({ reports, look, seen, me = '', at = null, origin = null }) {
    const kids = new Map(), size = (reports.find((r) => r.p.length)?.p[0].length || 0) / 2;
    const mine = size && me.length >= size * 2 ? me.slice(0, size * 2).toUpperCase() : null;
    const link = (a, b) => { if (!kids.has(a)) kids.set(a, new Set()); kids.get(a).add(b); };
    for (const r of reports) r.p.forEach((h, i) => link(i ? r.p[i - 1] : '', h));
    // shortest way to each repeater; every step of it is one that a report really showed
    const hops = [], by = new Map(), queue = [['', 0, null]];
    while (queue.length) {
      const [code, d, up] = queue.shift();
      for (const k of kids.get(code) || []) {
        if (by.has(k)) continue;
        const from = up || origin, it = look(k) || {};
        const n = { code: k, d: d + 1, up, me: k === mine, ...choose(it.list, it.sure, placed(from) ? from : at) };
        if (n.me && placed(at)) Object.assign(n, { lat: at.lat, lon: at.lon, guess: false });
        by.set(k, n); hops.push(n); queue.push([k, d + 1, placed(n) || !up ? n : { ...n, lat: up.lat, lon: up.lon }]);
      }
    }
    for (const n of hops) if (n.up) n.up = by.get(n.up.code);
    const obs = new Map();
    for (const r of reports) {
      const i = mine ? r.p.indexOf(mine) : -1;
      let o = obs.get(r.o);
      if (!o) { const s = seen?.(r.o) || {}; o = { key: r.o, name: r.n || r.o, region: s.region || '', lat: s.lat ?? null, lon: s.lon ?? null, path: null, via: null, direct: false, snr: null, n: 0 }; obs.set(r.o, o); }
      o.n += 1;
      if (!o.path || r.p.length < o.path.length) o.path = r.p;
      if (i >= 0 && (!o.via || r.p.length < o.via.length)) o.via = r.p;
      if (!r.p.length) { o.direct = true; if (r.s != null) o.snr = Math.max(o.snr ?? -99, r.s); }
    }
    const observers = [...obs.values()], from = placed(origin) ? origin : null, ref = from || (placed(at) ? at : null);
    for (const o of observers) o.km = kmBetween(ref, o);
    const first = hops.filter((n) => n.d === 1);
    const direct = [...first.map((n) => ({ name: n.name || n.code, km: from ? kmBetween(from, n) : null, guess: n.guess, snr: null })),
      ...observers.filter((o) => o.direct && !first.some((n) => n.name && n.name === o.name)).map((o) => ({ name: o.name, km: from ? o.km : null, guess: false, snr: o.snr }))];
    const sureKm = [...observers.map((o) => o.km), ...hops.filter((n) => !n.guess).map((n) => kmBetween(ref, n))].filter((k) => k != null);
    return { hops, by, observers, direct, first, mine: mine && by.has(mine) ? by.get(mine) : null, size,
      regions: [...new Set(observers.map((o) => o.region).filter((x) => x && x !== '?'))],
      depth: Math.max(0, ...hops.map((n) => n.d)), via: observers.filter((o) => o.via).length, farKm: sureKm.length ? Math.max(...sureKm) : null };
  }

  // The weakest signal LoRa can still read, in dB SNR, by spreading factor (Semtech SX1276/SX1262 datasheets).
  const SNR_LIMIT = { 5: -2.5, 6: -5, 7: -7.5, 8: -10, 9: -12.5, 10: -15, 11: -17.5, 12: -20 };

  // What a new-node test means, in plain words. f = follow(...) or null; local = { snr, hops } if this repeater heard it.
  // beside = how many of those that heard it sit right next to it (your own other boards): they prove nothing about its reach.
  function testVerdict(f, { sf = 9, local = null, server = true, beside = 0 } = {}) {
    const tips = [], n = Math.max(0, (f?.direct.length || 0) - beside), limit = SNR_LIMIT[sf] ?? -12.5;
    const heard = n + (local && local.hops === 0 ? 1 : 0);
    if (!heard && !beside && !f?.observers.length && !f?.hops?.length && !local) {
      return { tone: 'bad', title: 'Nobody heard it', tips: ['Check that its frequency, bandwidth and spreading factor match your mesh exactly. (Coding rate can differ.)', 'Make sure the antenna is on tight, and is made for your band.', 'Send a flood advert, not a zero-hop one, then test again.',
        server ? 'It may still be getting out: only repeaters, and observers on your chosen server, can show up here.' : 'No server is set, so only your own repeater could show up here.'] };
    }
    const best = Math.max(-99, local?.hops === 0 && local.snr != null ? local.snr : -99, ...(f?.direct || []).map((d) => d.snr ?? -99));
    const near = best > -99 && best < limit + 3;
    if (near) tips.push(`The best direct signal was ${best.toFixed(1)} dB. SF${sf} stops working near ${limit} dB, so there is little to spare. Move the antenna higher or outside.`);
    if (beside && !heard) tips.push('Only radios right next to it heard it directly. Test it from where it will live, or raise the antenna.');
    if (heard === 1) tips.push('Only one radio heard it directly. If that one goes down, this node is cut off. A higher or clearer antenna spot usually finds a second.');
    if (f && f.size === 1) tips.push('It uses 1-byte path codes, which many repeaters share, so some names here are guesses. 2-byte codes make its routes clear (on a repeater: set path.hash.mode 1, MeshCore 1.14 or newer), but repeaters older than 1.14 drop them, so check with your local group first.');
    const tone = heard >= 3 && !near ? 'good' : 'warn';
    return { tone, title: heard >= 3 && !near ? 'Working well' : heard >= 2 && !near ? 'Getting out' : heard ? 'Getting out, barely' : beside ? 'Only heard right next to it' : 'Heard, but not directly by anyone we can name', tips };
  }
  // The one-line summary kept for comparing tests.
  const testLine = (f, local, beside = 0) => ({ direct: Math.max(0, (f?.direct.length || 0) - beside) + (local && local.hops === 0 ? 1 : 0), repeats: f?.hops.length || 0, observers: f?.observers.length || 0, km: f?.farKm ?? null });

  // ---------------------------------------------------------------- checking a server's replies
  const HOP = /^([0-9A-F]{2}){1,3}$/, HASH = /^[0-9a-f]{16}$/, KEY = /^[0-9a-f]{64}$/;
  const isObj = (v) => !!v && typeof v === 'object' && !Array.isArray(v);
  const rows = (v, n) => (Array.isArray(v) ? v.slice(0, n).filter(isObj) : []);
  const txt = (v, n) => (typeof v === 'string' ? [...v.replace(/[\u0000-\u001f\u007f-\u009f\u200b-\u200f\u2028-\u202e\u2066-\u2069]+/g, ' ').trim()].slice(0, n).join('') : '');
  const numIn = (v, lo, hi) => (typeof v === 'number' && isFinite(v) && v >= lo && v <= hi ? v : null);
  const count = (v) => (Number.isInteger(v) && v >= 0 && v < 1e9 ? v : 0);
  const spot = (o) => { const p = { lat: numIn(o.lat, -85, 85), lon: numIn(o.lon, -180, 180) }; return placed(p) ? p : { lat: null, lon: null }; };
  const loads = (v) => { if (typeof v !== 'string') return v; if (v.length > 8192) return null; try { return JSON.parse(v); } catch { return null; } };
  const keyOf = (v) => { const k = typeof v === 'string' ? v.toLowerCase() : ''; return KEY.test(k) ? k : ''; };
  const obsKey = (v) => (typeof v === 'string' && /^[0-9a-f]{12,64}$/i.test(v) ? v.slice(0, 12).toUpperCase() : '');
  // a report's route as upper-case codes; null when it isn't one
  function parsePath(v) {
    if (v == null || v === '' || v === 'null') return [];
    const p = loads(v);
    if (!Array.isArray(p) || p.length > 64) return null;
    const out = p.map((x) => String(x).toUpperCase());
    return out.every((x) => HOP.test(x)) ? out : null;
  }
  const parseReports = (j) => rows(isObj(j) && j.traces, 300).map((r) => ({ o: obsKey(r.observer), n: txt(r.observer_name, 32), s: numIn(r.snr, -40, 40), p: parsePath(r.path_json) })).filter((r) => r.o && r.p);
  function parsePlaces(j) {
    const out = new Map(), res = isObj(j) && isObj(j.resolved) ? j.resolved : {};
    for (const [hop, v] of Object.entries(res).slice(0, 60)) {
      const H = hop.toUpperCase();
      if (!HOP.test(H) || !isObj(v)) continue;
      const c = rows(v.candidates, 60);
      out.set(H, { sure: c.length === 1 && v.confidence === 'unique_prefix', n: c.length, list: c.slice(0, 4).map((x) => ({ name: txt(x.name, 32), ...spot(x) })) });
    }
    return out;
  }
  const parseNode = (n) => { const key = keyOf(n.public_key || n.pubkey || n.pubKey); return key ? { key, name: txt(n.name, 32), role: txt(n.role, 12), ...spot(n) } : null; };
  function parsePacket(j, hash) {
    const p = rows(isObj(j) && j.packets, 1)[0];
    if (!p || String(p.hash).toLowerCase() !== hash) return null;
    const type = Number.isInteger(p.payload_type) && p.payload_type >= 0 && p.payload_type < 16 ? p.payload_type : -1, d = loads(p.decoded_json);
    return { hash, type, flood: (p.route_type === 0 || p.route_type === 1) && type !== 9, at: Date.parse(txt(p.first_seen, 30)) / 1000 || null, origin: type === 4 && isObj(d) ? parseNode(d) : null };
  }
  const parseAdverts = (j, key) => rows(isObj(j) && j.packets, 25).filter((p) => { const d = loads(p.decoded_json); return isObj(d) && keyOf(d.pubKey) === key && HASH.test(String(p.hash).toLowerCase()); }).map((p) => String(p.hash).toLowerCase());
  function parseLinks(j) {
    if (!isObj(j) || !Array.isArray(j.links)) return null;
    const l = rows(j.links, 300).map((x) => ({ name: txt(x.name, 32), key: obsKey(x.pubkey), we: count(x.we_hear), they: count(x.they_hear), ...spot(x) })).sort((a, b) => b.we + b.they - a.we - a.they);
    return { links: l.slice(0, 60), more: Math.max(0, l.length - 60), partial: isObj(j.window) && j.window.truncated === true };
  }
  const parseObservers = (j) => { const m = new Map(); for (const o of rows(isObj(j) ? j.observers : j, 5000)) { const k = obsKey(o.id); if (k) m.set(k, { ...spot(o), region: typeof o.iata === 'string' && /^[A-Z0-9]{2,4}$/i.test(o.iata) ? o.iata.toUpperCase() : '' }); } return m; };

  // ---------------------------------------------------------------- a packet's own bytes
  const hex = (b) => Array.from(b, (x) => x.toString(16).padStart(2, '0')).join('');
  // MeshCore's wire format: header, transport codes (routes 0 and 3), path length (count in the low 6 bits, code size in
  // the top 2), path, payload. The packet hash is the first 8 bytes of SHA-256 over the type and the payload.
  function readPacket(b, sha256) {
    if (!(b instanceof Uint8Array) || b.length < 3 || b.length > 256) return null;
    const route = b[0] & 3, type = (b[0] >> 2) & 15;
    let i = route === 0 || route === 3 ? 5 : 1;
    if (i >= b.length) return null;
    const pl = b[i++], size = (pl >> 6) + 1, n = pl & 63;
    if (size > 3 || i + n * size >= b.length) return null;
    const path = [];
    for (let k = 0; k < n; k++, i += size) path.push(hex(b.subarray(i, i + size)).toUpperCase());
    const head = type === 9 ? [type, pl, 0] : [type], m = new Uint8Array(head.length + b.length - i);
    m.set(head); m.set(b.subarray(i), head.length);
    const flood = (route === 0 || route === 1) && type !== 9;
    return { type, flood, path: flood ? path : [], hash: hex(sha256(m).subarray(0, 8)) };
  }

  const TYPES = ['Request', 'Reply', 'Direct message', 'Ack', 'Advert', 'Channel message', 'Channel data', 'Anonymous request', 'Path', 'Trace', 'Multipart', 'Control'];
  // Public CoreScope servers people can pick from. None is ever set for anyone.
  const SERVERS = [['Australia', 'core.eastmesh.au'], ['Belgium', 'analyzer.on8ar.eu'], ['Czechia', 'analyzer.meshcore.cz'], ['Germany (Rhineland)', 'corescope.meshrheinland.de'], ['United Kingdom', 'corescope.nemesh.uk'], ['USA: Chicago', 'corescope.chicagolandmesh.org'], ['USA: Northern California', 'scope.sacmesh.org']];

  const CSS = `.hxr{--c1:var(--cyan,#22d3ee);--ob:var(--green,#34d399);--ht:var(--amber,#fbbf24);--bd:var(--red,#f87171);--mu:var(--muted,var(--dim,#9fb0bf));--ln:var(--line,var(--edge,rgba(255,255,255,.14)));--in:var(--card2,var(--hi,rgba(255,255,255,.08)))}
.hxr *{box-sizing:border-box;min-width:0}.hxr h3{margin:0}.hxr p{margin:4px 0}.hxr .mu{color:var(--mu);font-size:13px}
.hxr button,.hxr select,.hxr input[type=text]{font:inherit;color:inherit;min-height:38px;border-radius:10px;border:1px solid var(--ln);background:var(--in);padding:0 12px}.hxr button{cursor:pointer}.hxr button:hover{border-color:var(--c1)}.hxr button:disabled{opacity:.5;cursor:default}.hxr :focus-visible{outline:2px solid var(--c1);outline-offset:2px}
.hxr select option{color:var(--ink,#0b1420);background:var(--opb,#fff)}.hxr button.go{background:var(--btn,var(--c1));color:var(--onbtn,#02161a);border-color:transparent;font-weight:650}.hxr button[aria-selected=true],.hxr button[aria-pressed=true]{border-color:var(--c1);color:var(--c1);font-weight:650}
.hxr .rw{display:flex;gap:8px;align-items:center;flex-wrap:wrap}.hxr .top{margin-bottom:12px;justify-content:space-between}.hxr .g{display:grid;grid-template-columns:minmax(0,1fr) 320px;gap:12px}.hxr .h{display:grid;grid-template-columns:minmax(0,1fr) minmax(0,1fr);gap:12px}
.hxr .st{position:relative;height:440px;border-radius:14px;overflow:hidden;border:1px solid var(--ln);background:var(--st,rgba(4,14,20,.55));margin:10px 0}.hxr .st canvas{position:absolute;inset:0;width:100%;height:100%;touch-action:pan-y;cursor:grab}
.hxr .nm{position:absolute;left:14px;top:10px;pointer-events:none;display:grid;gap:4px;font-variant-numeric:tabular-nums}.hxr .nm b{display:block;font-size:26px;line-height:1}.hxr .nm span{font-size:12.5px;color:var(--mu)}.hxr .zm{position:absolute;right:10px;top:10px;display:grid;gap:6px}.hxr .zm button{width:42px;padding:0;background:var(--st,rgba(10,24,32,.8));color:var(--ink,#e8eef5)}
.hxr input[type=range]{flex:1;accent-color:var(--c1);height:38px;padding:0;margin:0}.hxr ol{display:flex;flex-wrap:wrap;gap:6px;list-style:none;margin:8px 0 0;padding:0}.hxr ol li{background:var(--in);border:1px solid var(--ln);border-radius:9px;padding:4px 9px;font-size:13px}.hxr ol li.me{border-color:var(--c1)}.hxr ol li.q{border-style:dashed}.hxr ol li.end{border-color:var(--ht)}.hxr ol small{display:block;color:var(--mu)}
.hxr .ls{display:grid;gap:6px;margin-top:8px;max-height:470px;overflow:auto}.hxr .ls button{display:grid;grid-template-columns:1fr auto;gap:0 8px;text-align:left;padding:8px 11px}.hxr .ls b,.hxr .ls span{white-space:nowrap}.hxr .ls small{grid-column:1/-1;color:var(--mu)}
.hxr .ok{color:var(--ob)}.hxr .wn{color:var(--ht)}.hxr .no{color:var(--bd)}.hxr .vd{font-size:26px;line-height:1.15;font-weight:700;margin:4px 0 8px}.hxr .cm{display:grid;grid-template-columns:repeat(4,minmax(0,1fr));gap:8px;margin:10px 0}.hxr .cm div{background:var(--in);border-radius:11px;padding:9px}.hxr .cm b{display:block;font-size:21px;line-height:1.1}.hxr .cm span{display:block;font-size:12.5px;color:var(--mu)}
.hxr .br{height:7px;border-radius:4px;background:var(--in);overflow:hidden}.hxr .br i{display:block;height:100%;background:var(--c1)}.hxr .br i.ok{background:var(--ob)}.hxr .br i.wn{background:var(--ht)}.hxr .br i.no{background:var(--bd)}
.hxr ul{list-style:none;margin:8px 0 0;padding:0}.hxr ul li{display:grid;grid-template-columns:minmax(0,1.4fr) minmax(0,1fr) auto;gap:10px;align-items:center;padding:8px 0;border-top:1px solid var(--ln)}.hxr ul.tp{list-style:disc;padding-left:18px}.hxr ul.tp li{display:list-item;border:0;padding:3px 0}.hxr ul li.wk{font-weight:650}
.hxr .lk{width:100%;border-collapse:collapse}.hxr .lk th,.hxr .lk td{text-align:left;padding:8px 8px 8px 0;border-top:1px solid var(--ln);white-space:normal;position:static;background:none}.hxr .lk th{border:0;color:var(--mu);font-weight:500;font-size:13px}.hxr .lk .n{text-align:right;white-space:nowrap}.hxr .lk tr{cursor:pointer}.hxr .lk tr.on td{color:var(--c1)}.hxr .pr{display:grid;gap:3px;width:80px}.hxr .pr i{display:block;height:6px;border-radius:3px;background:var(--c1)}.hxr .pr i+i{background:var(--ob)}
.hxr svg.cp{width:100%;height:360px;display:block}@media(max-width:900px){.hxr .g,.hxr .h{grid-template-columns:minmax(0,1fr)}.hxr .ls{max-height:300px}}@media(max-width:620px){.hxr .st{height:420px}.hxr .nm{right:12px;grid-template-columns:repeat(4,minmax(0,1fr))}.hxr .nm b{font-size:21px}.hxr .nm span{display:block;line-height:1.2}.hxr .zm{top:auto;bottom:10px}.hxr .cm{grid-template-columns:repeat(2,minmax(0,1fr))}.hxr .lk th:nth-child(2),.hxr .lk td:nth-child(2){display:none}.hxr .lk th,.hxr .lk td{padding-right:6px}}`;

  // ---------------------------------------------------------------- the page
  // el builds elements; text always goes in as text
  function el(tag, props, ...kids) {
    const e = document.createElement(tag);
    for (const [k, v] of Object.entries(props || {})) { if (v == null || v === false) continue; if (k.startsWith('on')) e.addEventListener(k.slice(2), v); else if (k === 'class') e.className = v; else if (k === 'text') e.textContent = v; else if (k in e && k !== 'list') e[k] = v; else e.setAttribute(k, v); }
    e.append(...kids.flat().filter((k) => k != null && k !== false));
    return e;
  }
  let styled = false;
  const wait = (ms) => new Promise((r) => setTimeout(r, ms));
  const plural = (n, w) => `${n} ${n === 1 ? w : w === 'echo' ? 'echoes' : w + 's'}`;
  const store = { get(k, d) { try { return JSON.parse(localStorage.getItem(k)) ?? d; } catch { return d; } }, set(k, v) { try { localStorage.setItem(k, JSON.stringify(v)); } catch { /* full or off */ } } };

  /* mount(root, A) -> { show(), hide(), refresh() }. The adapter A:
       me()            { name, key (hex, 6 digits or more), lat, lon, sf }
       nodes()         [{ key (hex, any length), name, lat, lon, repeater }] this radio has heard or knows of
       packets()       newest last: [{ seq, at (unix s), tx, type, flood, snr, hash8 }]
       raw(seq)        Promise of the packet's bytes (Uint8Array) or null
       sha256(bytes)   Uint8Array(32)
       read(packet)    in place of the two above: { type, flood, path (codes, upper case), hash (16 hex), cut } or null
       server()        the server's host, '' when none is set;   setServer(host)  Promise, or null when it is set elsewhere
       ask(kind, value, days)  Promise of the server's JSON; null for "not found"; throws with a plain reason
       advert()        Promise: send one flood advert (null: this radio can't from here)
       last(packet)    optional and quick: the code (upper case) of the repeater a heard packet came from, or ''
       trace(codes)    Promise of { snr: [dB heard by each repeater on the way], back } or null for no answer; codes: 1-byte hex
       card            class names for a card on this dashboard */
  function mount(root, A) {
    if (!styled) {
      styled = true;
      try { const s = new CSSStyleSheet(); s.replaceSync(CSS); document.adoptedStyleSheets = [...document.adoptedStyleSheets, s]; } // allowed by the strictest CSP too
      catch { document.head.append(el('style', { text: CSS })); }
    }
    const card = A.card || 'card', box = el('div', { class: 'hxr' });
    root.replaceChildren(box);
    let open = false, tab = 'follow', token = 0, map = null, list = 'sent', picked = '', mi = store.get('hx.reach.mi', !/^(?!en-(US|GB)|my)/i.test(navigator.language || 'en-US'));
    const raws = new Map(), places = new Map(), pks = new Map();
    let observers = null, observersFor = '';
    const dist = (k) => (k == null ? 'no location' : `${(mi ? k * 0.621371 : k).toFixed(k < 16 ? 1 : 0)} ${mi ? 'mi' : 'km'}`);
    const ME = () => { const m = A.me() || {}; return { name: txt(m.name, 32) || 'This node', key: String(m.key || '').toUpperCase(), lat: numIn(m.lat, -85, 85), lon: numIn(m.lon, -180, 180), sf: SNR_LIMIT[m.sf] != null ? m.sf : 9 }; };
    const tone = (s, sf) => { const m = s - SNR_LIMIT[sf]; return m >= 10 ? 'ok' : m >= 5 ? 'wn' : 'no'; };

    // one lookup at a time: the radio has one connection for them
    let line = Promise.resolve();
    const askIf = (ok, ...q) => { const run = () => (open && ok() ? A.ask(...q) : Promise.reject(new Error('Closed.'))), p = line.then(run, run); line = p.catch(() => {}); return p; };
    const ask = (...q) => askIf(() => true, ...q);

    // this radio's packets, with full route codes and hash read from the bytes
    async function bytes(p) {
      if (raws.has(p.seq)) return raws.get(p.seq);
      let r = null;
      try { r = A.read ? A.read(p) : readPacket(await A.raw(p.seq), A.sha256); } catch { /* gone from the radio's memory */ }
      raws.set(p.seq, r);
      if (raws.size > 1500) raws.delete(raws.keys().next().value);
      return r;
    }
    async function localReports(hash8) {
      const out = [];
      for (const p of A.packets().filter((q) => !q.tx && q.hash8 === hash8).slice(-6)) { const r = await bytes(p); if (r && !r.cut) out.push({ o: 'ME', n: ME().name, s: p.snr, p: r.path }); }
      return out;
    }
    const look = (code) => {
      const own = A.nodes().filter((n) => n.repeater && n.key.toUpperCase().startsWith(code)).slice(0, 8).map((n) => ({ name: txt(n.name, 32), lat: n.lat ?? null, lon: n.lon ?? null })), p = places.get(code);
      if (p?.sure) return { list: p.list, sure: true };
      if (own.length && (!p?.list.length || p.n > p.list.length)) return { list: own, sure: !p && own.length === 1 && code.length > 2 };
      return { list: p?.list || [], sure: false };
    };
    async function learn(codes, ok) {
      const want = [...new Set(codes)].filter((c) => !places.has(c)).slice(0, 120);
      for (let i = 0; i < want.length; i += 60) {
        const part = want.slice(i, i + 60), got = parsePlaces(await askIf(ok, 'hops', part.join(',')));
        for (const c of part) places.set(c, got.get(c) || { sure: false, n: 0, list: [] });
      }
      while (places.size > 3000) places.delete(places.keys().next().value);
    }
    const knowObservers = () => observers && observersFor === A.server();
    async function learnObservers(ok) {   // without it the observers only lack a place: the next packet tries again
      const s = A.server();
      try { observers = parseObservers(await askIf(ok, 'observers', '')); observersFor = s; } catch (e) { if (!ok()) throw e; }
    }
    // everything the server knows about one packet; null when it hasn't seen it. ok: still wanted; early(pk): it can be
    // drawn, though its observers have no place yet
    async function lookup(hash, ok = () => true, early = null) {
      const was = pks.get(hash);
      if (was && Date.now() - was.when < 60000) return was.pk;
      const info = parsePacket(await askIf(ok, 'packet', hash), hash);
      if (!info) return null;
      const reports = parseReports(await askIf(ok, 'traces', hash));
      if (!info.flood) for (const r of reports) r.p = [];
      await learn(reports.flatMap((r) => r.p), ok);
      const pk = { ...info, reports };
      if (!knowObservers()) { early?.(pk); await learnObservers(ok); }
      pks.set(hash, { pk, when: Date.now() });
      if (pks.size > 30) pks.delete(pks.keys().next().value);
      return pk;
    }
    function build(pk, local, origin) {
      const me = ME(), mine = (o) => o === 'ME' || (me.key.length >= 12 && o === me.key.slice(0, 12));
      const self = origin && origin.key && me.key.length >= 8 && origin.key.toUpperCase().startsWith(me.key.slice(0, 8));
      if (self && !placed(origin)) origin = { ...origin, lat: me.lat, lon: me.lon }; // its adverts carry no location, but this page knows it
      const f = follow({ reports: [...(pk?.reports || []), ...local].map((r) => (mine(r.o) ? { ...r, o: 'ME' } : r)), look, seen: (o) => (o === 'ME' ? me : observers?.get(o) || null), me: me.key, at: me, origin });
      if (pk || self) f.observers = f.observers.filter((o) => o.key !== 'ME');
      if (self) f.direct = f.direct.filter((d) => d.name !== me.name);
      f.via = f.observers.filter((o) => o.via).length;
      f.origin = origin || null;
      return f;
    }

    // -------------------------------------------- the replay map
    function stage(f, ref) {
      map?.stop();
      const cv = el('canvas', { role: 'img', 'aria-label': `Map of the packet: ${f.hops.length} repeaters, ${f.observers.length} observers` }), nums = el('div', { class: 'nm' }), g = cv.getContext('2d');
      const play = el('button', { class: 'go', type: 'button', text: 'Replay', onclick: () => (on ? ((on = false), draw()) : start()) }), range = el('input', { type: 'range', min: 0, max: 1000, value: 1000, 'aria-label': 'Replay position', oninput: () => { on = false; const v = range.value; time = (v / 1000) * last; draw(); range.value = v; } });
      const last = Math.max(1, f.depth, ...f.observers.map((o) => (o.via || o.path).length + 1)), still = matchMedia('(prefers-reduced-motion:reduce)').matches;
      let W = 0, H = 0, z = 1, cx = 0, cy = 0, time = last, on = false, prev = 0, sel = null, dead = false;
      const cs = getComputedStyle(box), col = (v, d) => cs.getPropertyValue(v).trim() || d, C = { c1: col('--cyan', '#22d3ee'), ob: col('--green', '#34d399'), ht: col('--amber', '#fbbf24'), ink: col('--ink', '#e8eef5'), mu: col('--stmu', '#9fb0bf'), ring: col('--ring', 'rgba(120,190,215,.17)') };
      const k0 = Math.cos((ref.lat || 0) * RAD) || 1, X = (l) => l * k0, P = (n) => [(X(n.lon) - cx) * z + W / 2, (cy - n.lat) * z + H / 2];
      const start0 = placed(f.origin) ? f.origin : null, upOf = (n) => { for (let x = n, i = 0; x && i < 64; x = x.up, i++) if (placed(x)) return x; return start0; };
      function fit() {
        const s = [ref, f.origin, ...f.hops, ...f.observers].filter(placed); if (!s.length) return;
        const a = s.map((n) => X(n.lon)), b = s.map((n) => n.lat), wide = W > 620, l = wide ? 120 : 0, tp = wide ? 0 : 66;
        z = Math.min((W - l - (wide ? 150 : 90)) / Math.max(0.03, Math.max(...a) - Math.min(...a)), (H - 100 - tp) / Math.max(0.03, Math.max(...b) - Math.min(...b)));
        cx = (Math.max(...a) + Math.min(...a)) / 2 - l / 2 / z; cy = (Math.max(...b) + Math.min(...b)) / 2 + tp / 2 / z;
      }
      function draw() {
        if (!W || dead) return;
        const used = [], line2 = (A1, B1, c, w, al, dash) => { g.beginPath(); g.moveTo(...A1); g.lineTo(...B1); g.setLineDash(dash || []); g.strokeStyle = c; g.lineWidth = w; g.globalAlpha = al; g.stroke(); g.globalAlpha = 1; g.setLineDash([]); };
        g.clearRect(0, 0, W, H); g.font = '13px system-ui,sans-serif';
        const lab = (t, p, c) => { const w = g.measureText(t).width; for (const [a, b] of [[9, 4], [-w - 9, 4], [-w / 2, -11], [-w / 2, 20]]) { const r = [p[0] + a, p[1] + b - 11, w, 14]; if (r[0] < 3 || r[0] + w > W - 3 || r[1] < 2 || r[1] > H - 14 || (W > 620 ? (r[0] < 130 && r[1] < 190) || (r[0] + w > W - 58 && r[1] < 145) : r[1] < 58 || (r[0] + w > W - 58 && r[1] > H - 150)) || used.some((q) => r[0] < q[0] + q[2] && q[0] < r[0] + w && r[1] < q[1] + 14 && q[1] < r[1] + 14)) continue; used.push(r); g.fillStyle = c; g.fillText(t, p[0] + a, p[1] + b); return; } };
        if (placed(ref)) {
          const m = P(ref), u = mi ? 1.609344 : 1, kpx = z / 111.2, st = [1, 2, 5, 10, 20, 50, 100, 200, 500].find((s) => s * u * kpx > 62) || 1000;
          for (let i = 1; i < 7; i++) { const r = i * st * u * kpx; if (r > W + H) break; used.push([m[0] + 5, m[1] + r - 16, 46, 14]); g.beginPath(); g.arc(m[0], m[1], r, 0, 7); g.strokeStyle = C.ring; g.lineWidth = 1; g.stroke(); g.fillStyle = C.mu; g.fillText(`${i * st} ${mi ? 'mi' : 'km'}`, m[0] + 5, m[1] + r - 5); }
        }
        const hot = sel ? sel.via || sel.path : null;
        for (const n of f.hops) {
          const k = time - n.d + 1, from = n.up ? upOf(n.up) : start0;
          if (k <= 0 || !from || !placed(n)) continue;
          const a = P(from), b = P(n), t = Math.min(1, k), L = Math.hypot(b[0] - a[0], b[1] - a[1]) || 1;
          line2(a, [a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t], C.c1, 1.6, hot ? 0.35 : 0.75, n.guess ? [4, 5] : null);
          if (k < 1) { const ux = (b[0] - a[0]) / L, uy = (b[1] - a[1]) / L; let s = 0; g.beginPath(); for (let i = 0; i <= 50; i++) { const q = i / 50, d = k * L - 44 + q * 44; if (d < 0) continue; const y = Math.sin(q * q * 34) * 5 * Math.sin(Math.PI * q), x1 = a[0] + ux * d - uy * y, y1 = a[1] + uy * d + ux * y; s++ ? g.lineTo(x1, y1) : g.moveTo(x1, y1); } g.strokeStyle = C.c1; g.lineWidth = 2.4; g.stroke(); }
        }
        for (const o of f.observers) { if (!placed(o) || o === sel || time < o.path.length + 0.4) continue; const n = o.path.length ? upOf(f.by.get(o.path[o.path.length - 1])) : start0; if (n) line2(P(n), P(o), C.ob, 1.2, 0.3); }
        if (hot) { const q = [...(start0 && !sel.via ? [P(start0)] : []), ...hot.map((c, i) => [f.by.get(c), i + 1]).filter(([n, d]) => n && placed(n) && time >= d).map(([n]) => P(n))]; if (time >= hot.length + 0.4 && placed(sel)) q.push(P(sel)); g.beginPath(); q.forEach((p, i) => (i ? g.lineTo(...p) : g.moveTo(...p))); g.strokeStyle = C.ht; g.lineWidth = 3; g.stroke(); }
        if (placed(ref)) { const m = P(ref); g.beginPath(); g.arc(...m, 6, 0, 7); g.fillStyle = C.ink; g.fill(); g.beginPath(); g.arc(...m, 12, 0, 7); g.strokeStyle = C.ink; g.lineWidth = 1.6; g.stroke(); lab(ref.name, [m[0] + 5, m[1]], C.ink); }
        if (start0 && (!placed(ref) || kmBetween(ref, start0) > 0.05)) { const m = P(start0); g.beginPath(); g.arc(...m, 6, 0, 7); g.strokeStyle = C.ht; g.lineWidth = 2; g.stroke(); lab(start0.name || 'Sender', m, C.ht); }
        for (const o of f.observers) { if (!placed(o) || time < o.path.length + 0.9) continue; const p = P(o), s = o === sel ? 7 : 5; g.save(); g.translate(...p); g.rotate(Math.PI / 4); g.fillStyle = o === sel ? C.ht : C.ob; g.fillRect(-s, -s, 2 * s, 2 * s); g.restore(); if (o.key !== 'ME' || !placed(ref)) lab(o.name, p, o === sel ? C.ht : C.ink); }
        for (const n of f.hops) { if (n.me || !placed(n) || time < n.d) continue; const p = P(n); g.beginPath(); g.arc(...p, 4, 0, 7); g.fillStyle = hot && hot.includes(n.code) ? C.ht : C.c1; g.fill(); if (!f.observers.some((o) => o.name === n.name && time >= o.path.length + 0.9)) lab(n.name + (n.guess ? ' ?' : ''), p, C.mu); }
        const ob = f.observers.filter((o) => time >= o.path.length + 0.9), hp = f.hops.filter((n) => time >= n.d && !n.me), base = start0 || ref, far = Math.max(0, ...ob.map((o) => o.km || 0), ...hp.filter((n) => !n.guess).map((n) => kmBetween(base, n) || 0));
        nums.replaceChildren(...[[hp.length, `${f.mine ? 'other ' : ''}${hp.length === 1 ? 'repeater' : 'repeaters'}`], [ob.length, ob.length === 1 ? 'observer' : 'observers'], [far ? Math.round(mi ? far * 0.621371 : far) : '–', `${mi ? 'miles' : 'km'}, farthest`], [Math.max(0, ...f.hops.filter((n) => time >= n.d).map((n) => n.d)), 'hops']].map(([b, s]) => el('div', null, el('b', { text: String(b) }), el('span', { text: s }))));
        range.value = (time / last) * 1000; play.textContent = on ? 'Pause' : time >= last ? 'Replay' : 'Play';
      }
      const tick = (t) => { if (!on || dead) return; if (still && t - prev < 700) { requestAnimationFrame(tick); return; } time = Math.min(last, still ? Math.floor(time) + 1 : time + Math.min(0.05, (t - prev) / 1000) * Math.max(1.15, last / 14)); prev = t; if (time >= last) on = false; draw(); if (on) requestAnimationFrame(tick); };
      // with "reduce motion" on, a press still plays: hop by hop, with nothing gliding
      const start = () => { if (time >= last) time = 0; on = true; prev = performance.now(); draw(); requestAnimationFrame(tick); };
      const zoom = (k) => { z *= k; draw(); };
      const wrap = el('div', { class: 'st' }, cv, nums, el('div', { class: 'zm' }, el('button', { type: 'button', text: '+', 'aria-label': 'Zoom in', onclick: () => zoom(1.4) }), el('button', { type: 'button', text: '−', 'aria-label': 'Zoom out', onclick: () => zoom(1 / 1.4) }), el('button', { type: 'button', text: 'Fit', 'aria-label': 'Fit the whole trip', onclick: () => { fit(); draw(); } })));
      let drag = null;
      cv.addEventListener('pointerdown', (e) => { drag = [e.clientX, e.clientY, 0]; cv.setPointerCapture(e.pointerId); });
      cv.addEventListener('pointermove', (e) => { if (!drag) return; const a = e.clientX - drag[0], b = e.clientY - drag[1]; drag = [e.clientX, e.clientY, drag[2] + Math.abs(a) + Math.abs(b)]; cx -= a / z; cy += b / z; draw(); });
      cv.addEventListener('pointercancel', () => { drag = null; });
      cv.addEventListener('pointerup', (e) => { if (drag && drag[2] < 6) { const r = cv.getBoundingClientRect(), q = f.observers.filter(placed).map((o) => { const p = P(o); return [Math.hypot(p[0] - e.clientX + r.left, p[1] - e.clientY + r.top), o]; }).sort((a, b) => a[0] - b[0])[0]; if (q && q[0] < 24) pick(q[1]); } drag = null; });
      cv.addEventListener('wheel', (e) => { if (!e.ctrlKey) return; e.preventDefault(); zoom(e.deltaY < 0 ? 1.2 : 1 / 1.2); }, { passive: false });
      const sorted = [...f.observers].sort((a, b) => (b.km ?? -1) - (a.km ?? -1)), said = el('p'), chain = el('ol'), who = el('select', { 'aria-label': 'Route to', onchange: () => pick(sorted[who.selectedIndex]) }, sorted.map((o) => el('option', { text: `${o.name}, ${dist(o.km)}` })));
      function pick(o) {
        sel = o; who.selectedIndex = sorted.indexOf(o);
        const p = o.via || o.path, i = f.mine ? p.indexOf(f.mine.code) : -1, after = p.length - 1 - i;
        said.textContent = !p.length ? 'Heard straight from the sender.' : i < 0 ? `${plural(p.length, 'repeater')} carried it there.${f.mine ? " This route didn't use yours." : ''}` : after ? `${plural(after, 'repeater')} after yours carried it there.` : 'It heard your node directly.';
        let was = start0;
        chain.replaceChildren(...p.map((c) => { const n = f.by.get(c) || { name: c, guess: true }, d = kmBetween(was, n); was = placed(n) ? n : null; return el('li', { class: `${n.me ? 'me' : ''} ${n.guess ? 'q' : ''}` }, (n.me ? ME().name : n.name || c) + (n.guess ? ' ?' : ''), el('small', { text: d == null ? c : `${c}, ${dist(d)}` })); }), el('li', { class: 'end' }, o.name, el('small', { text: 'observer' })));
        draw();
      }
      const ro = new ResizeObserver(() => { const r = wrap.getBoundingClientRect(), d = Math.min(2, devicePixelRatio || 1); if (!r.width) return; W = r.width; H = r.height; cv.width = W * d; cv.height = H * d; g.setTransform(d, 0, 0, d, 0, 0); fit(); draw(); });
      ro.observe(wrap);
      map = { stop() { dead = true; on = false; ro.disconnect(); } };
      if (sorted.length) pick(sorted.find((o) => o.via) || sorted[0]);
      const any = [ref, f.origin, ...f.hops, ...f.observers].some(placed);
      return el('div', null, any ? wrap : el('p', { class: 'mu', text: 'Nobody on this route has shared a location, so there is no map to draw.' }), any && f.hops.length + f.observers.length ? el('div', { class: 'rw' }, play, range) : null, sorted.length ? el('div', null, el('label', { class: 'rw mu' }, 'Route to', who), said, chain) : null);
    }

    // -------------------------------------------- follow a packet
    const typeName = (t) => TYPES[t] || 'Packet', ago = (t) => { const s = Math.max(0, Date.now() / 1000 - t); return s < 90 ? 'just now' : s < 5400 ? `${Math.round(s / 60)} min ago` : s < 129600 ? `${Math.round(s / 3600)} h ago` : `${Math.round(s / 86400)} d ago`; };
    async function sentLog(live) {   // your own transmissions, and who was heard passing each one on
      const all = A.packets(), mine = ME().key, seen = new Set(), out = [];
      for (const p of all.filter((q) => q.tx && q.flood).reverse()) {
        if (seen.has(p.hash8)) continue;
        seen.add(p.hash8);
        if (seen.size > 24 || !live()) break;
        const r = await bytes(p), next = new Map();
        if (!r) continue;
        for (const e of all.filter((q) => !q.tx && q.hash8 === p.hash8).slice(0, 6)) {
          const x = await bytes(e); if (!x) continue;
          const i = r.path.length ? x.path.findIndex((c, j) => j > 0 && mine.startsWith(c)) : -1, n = r.path.length ? (x.path[0] && mine.startsWith(x.path[0]) ? x.path[1] : i > 0 ? x.path[i + 1] : null) : x.path[0];
          if (n) next.set(n, look(n));
        }
        out.push({ hash: r.hash, hash8: p.hash8, type: r.type, at: p.at, who: [...next].map(([c, l]) => { const n = choose(l.list, l.sure, ME()); return n.name ? n.name + (n.guess ? ' ?' : '') : c; }) });
      }
      return out;
    }
    async function heardLog(live) {
      const seen = new Map();
      for (const p of A.packets().filter((q) => !q.tx && q.flood).reverse()) { const s = seen.get(p.hash8); if (s) s.n++; else if (seen.size < 30) seen.set(p.hash8, { p, n: 1 }); }
      const out = [];
      for (const { p, n } of seen.values()) { if (!live()) break; const r = await bytes(p); if (r) out.push({ hash: r.hash, hash8: p.hash8, type: r.type, at: p.at, n }); }
      return out;
    }
    function followTab(body, live) {
      const view = el('div', { class: card + ' hxc' }), rowsBox = el('div', { class: 'ls' }), q = el('input', { type: 'text', maxLength: 16, placeholder: '16-character packet hash', 'aria-label': 'Packet hash', spellcheck: false });
      let mark = 0;
      const show = async (hash, hash8, type, at) => {
        const my = ++mark, ok = () => live() && my === mark;
        picked = hash;
        for (const b of rowsBox.children) b.setAttribute('aria-pressed', b.dataset.h === hash);
        const head = (t) => el('div', { class: 'rw', style: 'justify-content:space-between' }, el('h3', { text: t }), el('span', { class: 'mu', text: hash.toUpperCase() }));
        const local = await localReports(hash8 || hash.slice(0, 8)), first = A.packets().find((p) => p.tx && p.hash8 === (hash8 || hash.slice(0, 8))), sent = first && (await bytes(first)), m = ME();
        const own = sent && sent.hash === hash && !sent.path.length ? { name: m.name, key: m.key, lat: m.lat, lon: m.lon } : null;
        const put = (pk, note) => { if (ok()) { const o = own || pk?.origin || null, t = pk ? pk.type : type, w = pk?.at || at; const f = build(pk, local, o); view.replaceChildren(head(typeName(t) + (w ? `, ${ago(w)}` : '')), note ? el('p', { class: 'mu', text: note }) : '', f.hops.length || f.observers.length ? stage(f, ME()) : el('p', { text: 'Nobody was seen passing this one on yet. That is normal, and it doesn\'t mean it was lost.' }), el('p', { class: 'mu', text: `It may have gone farther: this counts only what was reported.${f.hops.some((n) => n.guess) ? ' A dashed line or box is a likely guess: that short code fits more than one repeater.' : ''}` })); } };
        if (!A.server()) return put(null, 'No server is set, so this shows only what this radio heard. A server adds the full trip.');
        if (local.length) put(null, `Asking ${A.server()} for the rest of the trip. Until it answers, this is only what this radio heard.`);
        else view.replaceChildren(head('Looking it up…'), el('p', { class: 'mu', text: `Asking ${A.server()}. A busy server can take a while.` }));
        try { const pk = await lookup(hash, ok, (p) => put(p, 'Placing the observers…')); put(pk, pk ? pk.flood ? '' : 'This packet was sent along a set route, so it doesn\'t list who carried it. Only its observers are shown.' : 'The server hasn\'t seen this packet, so this shows only what this radio heard.'); } catch (e) { put(null, `The server didn't help: ${e.message} This shows only what this radio heard.`); }
      };
      const fill = async () => {
        rowsBox.replaceChildren(el('p', { class: 'mu', text: 'Reading packets from the radio…' }));
        const kind = list, l = await (kind === 'sent' ? sentLog : heardLog)(live);
        if (!live() || kind !== list) return;
        rowsBox.replaceChildren(...(l.length ? l.map((e) => el('button', { type: 'button', 'data-h': e.hash, 'aria-pressed': e.hash === picked, onclick: () => show(e.hash, e.hash8, e.type, e.at) }, el('b', { text: typeName(e.type) }), el('span', { class: e.who?.length ? 'ok' : 'mu', text: e.who ? (e.who.length ? plural(e.who.length, 'echo') : 'no echo') : `heard ${e.n}×` }), el('small', { text: ago(e.at) + (e.who?.length ? `, passed on by ${e.who.join(', ')}` : '') }))) : [el('p', { class: 'mu', text: kind === 'sent' ? 'This radio hasn\'t sent a flood packet that is still in its memory. Send an advert or a channel message, or look at the ones it heard.' : 'Nothing heard yet.' })]));
        if (!picked && l.length) { const b = l.find((e) => e.who?.length) || l[0]; show(b.hash, b.hash8, b.type, b.at); }
      };
      const segs = [['sent', 'Sent'], ['heard', 'Heard']].map(([k, t]) => el('button', { type: 'button', text: t, 'aria-pressed': list === k, onclick: () => { list = k; for (const [i, b] of segs.entries()) b.setAttribute('aria-pressed', i === (k === 'sent' ? 0 : 1)); fill(); } }));
      const goHash = () => { const v = q.value.trim().toLowerCase(); if (HASH.test(v)) show(v); else q.focus(); };
      q.addEventListener('keydown', (e) => { if (e.key === 'Enter') goHash(); });
      view.append(el('p', { class: 'mu', text: 'Pick a packet to see where it went.' }));
      body.append(el('div', { class: 'g' }, view, el('div', { class: card + ' hxc' }, el('h3', { text: 'Packets' }), el('div', { class: 'rw', style: 'margin:8px 0' }, segs, el('button', { type: 'button', text: 'Refresh', onclick: fill })), el('div', { class: 'rw' }, q, el('button', { type: 'button', text: 'Follow', onclick: goHash })), rowsBox)));
      // nothing sent since the radio started: open on what it heard
      if (list === 'sent' && !A.packets().some((p) => p.tx && p.flood)) segs[1].click(); else fill();
    }

    // -------------------------------------------- test a node
    const TESTS = 'hx.reach.tests';
    function testTab(body, live) {
      const left = el('div', { class: card + ' hxc' }), right = el('div', { class: card + ' hxc' }, el('h3', { text: 'Your answer appears here' }), el('p', { class: 'mu', text: 'A plain verdict, who heard it directly, and how it compares with your last test.' }));
      const q = el('input', { type: 'text', maxLength: 64, placeholder: 'Its name, or the start of its key', 'aria-label': 'Node name or key' }), say = el('p', { class: 'mu', 'aria-live': 'polite', text: 'Nothing is sent until you press the button.' }), bar = el('i', { style: 'width:0' }), go = el('button', { class: 'go', type: 'button' }), stop = el('button', { type: 'button', text: 'Stop', disabled: true }), form = el('div', { style: 'margin:8px 0' });
      let mode = A.advert ? 'self' : 'other', run = 0;
      const segs = [['self', 'This node'], ['other', 'Another node']].filter(([k]) => k === 'other' || A.advert).map(([k, t]) => el('button', { type: 'button', text: t, 'data-k': k, onclick: () => { if (go.disabled) return; mode = k; paint(); } }));
      const paint = () => { for (const b of segs) b.setAttribute('aria-pressed', b.dataset.k === mode); go.textContent = mode === 'self' ? 'Send one advert and listen' : 'Start listening'; form.replaceChildren(mode === 'self' ? el('p', { class: 'mu', text: `Sends one flood advert from ${ME().name}, then watches who picks it up. Move the antenna and test again to compare.` }) : el('div', null, el('p', { class: 'mu', text: 'Start listening, then send a flood advert from the other node.' }), q)); };
      const answer = (f, target, local) => {
        const me = ME(), beside = f ? f.observers.filter((o) => o.direct && o.km != null && o.km < 0.25).length : 0, asked = !!A.server(), v = testVerdict(f, { sf: me.sf, local, server: asked, beside }), l = testLine(f, local, beside), id = target.key.slice(0, 12), all = store.get(TESTS, {}), was = isObj(all) && isObj(all[id]) ? all[id] : null, cmp = was && was.asked === asked;
        const cell = (k, t) => { const x = l[k], o = cmp && typeof was[k] === 'number' && x != null ? x - was[k] : null, sh = (n) => (k === 'km' ? dist(n) : String(n)); return el('div', null, el('b', { text: x == null ? '–' : sh(x) }), el('span', { text: t }), o == null ? null : el('span', { class: o > 0 ? 'ok' : o < 0 ? 'no' : '', text: o ? `${o > 0 ? '+' : '−'}${sh(Math.abs(o))}` : 'same' })); };
        right.replaceChildren(...[el('p', { class: 'mu', text: target.name }), el('p', { class: `vd ${v.tone === 'good' ? 'ok' : v.tone === 'warn' ? 'wn' : 'no'}`, text: v.title }), el('div', { class: 'cm' }, cell('direct', 'heard directly'), cell('repeats', 'repeaters'), cell('observers', 'observers'), cell('km', 'farthest')), was ? el('p', { class: 'mu', text: cmp ? `Compared with your test ${ago(count(was.t))}.` : "Can't compare with your last test: only one of the two asked a server." }) : null,
          f?.direct.length ? el('ul', null, f.direct.slice(0, 20).map((d) => el('li', null, el('span', { text: d.name + (d.guess ? ' ?' : '') }), el('span', { class: 'mu', text: dist(d.km) + (d.snr != null && d.km != null && d.km < 0.25 ? ', too close to count' : '') }), el('span', { class: d.snr == null ? 'mu' : tone(d.snr, me.sf), text: d.snr == null ? 'repeated it' : `${d.snr.toFixed(1)} dB` })))) : null,
          v.tips.length ? el('ul', { class: 'tp' }, v.tips.map((t) => el('li', { text: t }))) : null, f && (f.hops.length || f.observers.length) ? stage(f, ME()) : null].filter(Boolean));
        if (isObj(all)) { delete all[id]; all[id] = { ...l, asked, t: Math.round(Date.now() / 1000) }; for (const k of Object.keys(all).slice(0, -20)) delete all[k]; store.set(TESTS, all); }
      };
      async function begin() {
        const my = ++run, ok = () => live() && my === run, self = mode === 'self', me = ME();
        go.disabled = true; stop.disabled = false; bar.style.width = '0';
        const done = (t) => { if (my === run) { go.disabled = false; stop.disabled = true; say.textContent = t; } };
        try {
          let target = { name: me.name, key: me.key.toLowerCase(), lat: me.lat, lon: me.lon };
          if (!self) {
            const v = q.value.trim(); if (v.length < 2) { q.focus(); return done('Type its name first.'); }
            if (!A.server()) return done('Testing another node needs a server. Pick one at the top.');
            say.textContent = 'Looking for it…';
            const r = await ask('find', v), all = rows(isObj(r) && r.nodes, 200).map(parseNode).filter(Boolean), same = all.filter((n) => n.name.toLowerCase() === v.toLowerCase() || n.key.startsWith(v.toLowerCase()));
            if (!ok()) return;
            if (same.length !== 1) { const c = (same.length ? same : all).slice(0, 8); form.append(el('div', { class: 'rw', style: 'margin-top:8px' }, c.map((n) => el('button', { type: 'button', text: `${n.name || 'No name'} (${n.key.slice(0, 6).toUpperCase()})`, onclick: () => { q.value = n.key; begin(); } })))); return done(c.length ? 'Which one?' : 'The server doesn\'t know that node yet. Send an advert from it, then try again.'); }
            target = same[0];
          }
          const full = KEY.test(target.key), srv = !!A.server() && full, old = new Set(srv ? parseAdverts(await ask('adverts', target.key), target.key) : []), t0 = Date.now(), from = t0 / 1000 - 3;
          if (!ok()) return;
          if (self) { say.textContent = 'Sending one advert…'; await A.advert(); if (!ok()) return; say.textContent = 'The advert is sent. Listening for who picked it up…'; }
          const LONG = srv ? 120 : 30, AFTER = 45;
          let hash = '', first = 0, pk = null, local = [], near = null;
          while (ok()) {
            const s = (Date.now() - t0) / 1000, end = first ? Math.min(LONG + AFTER, first + AFTER) : LONG;
            bar.style.width = `${Math.min(100, (s / end) * 100)}%`;
            if (s >= end) break;
            for (const p of A.packets().filter((x) => x.type === 4 && x.at >= from && (self ? x.tx : !x.tx))) { const r = await bytes(p); if (!r) continue; if (self) hash = r.hash; else if (hash === r.hash) { if (!r.path.length) near = { snr: p.snr, hops: 0 }; else near = near || { snr: p.snr, hops: r.path.length }; } }
            if (srv) try { if (!hash) hash = parseAdverts(await ask('adverts', target.key), target.key).find((h) => !old.has(h)) || ''; if (hash) { pks.delete(hash); const got = await lookup(hash, ok); if (got?.reports.length) { pk = got; first = first || s; } } } catch (e) { say.textContent = `${e.message} Still trying.`; await wait(4000); continue; }
            if (hash) local = await localReports(hash.slice(0, 8));
            if (!ok()) return;
            say.textContent = `${hash ? 'Its advert is out' : 'Listening'}. ${plural(pk?.reports.length || 0, 'report')} so far${local.length && self ? `, ${plural(local.length, 'echo')} heard here` : ''}. ${Math.max(0, Math.round(end - s))} s left.`;
            await wait(srv ? 5000 : 1500);
          }
          if (!ok()) return;
          bar.style.width = '100%';
          answer(pk || local.length ? build(pk, local, pk?.origin || target) : null, target, near);
          done(hash || pk ? 'Done.' : self ? 'Done. The radio didn\'t show its own advert going out; check that it can transmit.' : 'Done. No advert from it was seen.');
        } catch (e) { done(`That didn't work: ${e.message}`); }
      }
      go.addEventListener('click', begin); stop.addEventListener('click', () => { run++; go.disabled = false; stop.disabled = true; say.textContent = 'Stopped.'; });
      left.append(el('h3', { text: 'Test a node' }), el('div', { class: 'rw', style: 'margin:8px 0' }, segs), form, el('div', { class: 'rw' }, go, stop), el('div', { class: 'br', style: 'margin-top:12px' }, bar), say);
      paint(); body.append(el('div', { class: 'h' }, left, right));
    }

    // -------------------------------------------- who hears you
    function linksTab(body, live) {
      const q = el('input', { type: 'text', maxLength: 64, placeholder: 'Another node\'s name or key', 'aria-label': 'Node name or key' }), out = el('div', { class: 'h' }), msg = el('p', { class: 'mu', 'aria-live': 'polite' });
      let mark = 0;
      const load = async (t) => {
        const my = ++mark, ok = () => live() && my === mark; out.replaceChildren();
        if (!A.server()) { msg.textContent = 'This needs a server. Pick one at the top.'; return; }
        try {
          if (t) { msg.textContent = 'Looking for it…'; const r = await askIf(ok, 'find', t), all = rows(isObj(r) && r.nodes, 200).map(parseNode).filter(Boolean); t = all.find((n) => n.name.toLowerCase() === t.toLowerCase() || n.key.startsWith(t.toLowerCase())) || all[0]; if (!ok()) return; if (!t) { msg.textContent = 'The server doesn\'t know that node.'; return; } } else { const m = ME(); t = { name: m.name, key: m.key.toLowerCase(), lat: m.lat, lon: m.lon }; }
          if (!KEY.test(t.key)) { msg.textContent = 'This radio\'s full key isn\'t known yet. Reload the page and try again.'; return; }
          msg.textContent = `Adding up 3 days for ${t.name}. A busy server can take up to a minute.`;
          let days = 3, r;
          try { r = await askIf(ok, 'links', t.key, 3); } catch { if (!ok()) return; days = 1; r = await askIf(ok, 'links', t.key, 1); }
          if (!ok()) return;
          const L = r && parseLinks(r);
          if (!L) { msg.textContent = r === null ? `The server doesn't know ${t.name} yet.` : 'The server\'s reply wasn\'t understood.'; return; }
          msg.textContent = L.links.length ? '' : `The server has no direct links for ${t.name} in the last ${days === 1 ? 'day' : `${days} days`}. That is usual for one that doesn't repeat packets: Test a node shows who hears it.`; if (L.links.length) paint(L, t, days);
        } catch (e) { if (ok()) msg.textContent = `That didn't work: ${e.message}`; }
      };
      function paint(L, t, days) {
        const mx = Math.max(1, ...L.links.map((l) => Math.max(l.we, l.they))), tb = el('tbody'), said = el('p', { class: 'mu' }), NS = 'http://www.w3.org/2000/svg', svg = document.createElementNS(NS, 'svg'); svg.setAttribute('class', 'cp'); svg.setAttribute('role', 'img'); svg.setAttribute('aria-label', 'Links by direction and distance');
        const near = L.links.filter((l) => placed(l) && placed(t)), far = Math.max(1, ...near.map((l) => kmBetween(t, l))); let sel = 0;
        const S = (n, a, tx) => { const e = document.createElementNS(NS, n); for (const [k, v] of Object.entries(a)) e.setAttribute(k, v); if (tx != null) e.textContent = tx; svg.append(e); return e; };
        const compass = () => {
          svg.replaceChildren(); const w = svg.clientWidth, h = svg.clientHeight, R = Math.min(w, h) / 2 - 24; if (R < 20) return;
          const at = (b, k) => [w / 2 + Math.sin(b * RAD) * k, h / 2 - Math.cos(b * RAD) * k]; svg.setAttribute('viewBox', `0 0 ${w} ${h}`);
          for (const i of [1, 2, 3]) { S('circle', { cx: w / 2, cy: h / 2, r: (R * i) / 3, fill: 'none', stroke: 'currentColor', 'stroke-opacity': 0.18 }); S('text', { x: w / 2 + 4, y: h / 2 + (R * i) / 3 - 5, 'font-size': 12, fill: 'currentColor', opacity: 0.6 }, dist((far * i) / 3)); }
          ['N', 'E', 'S', 'W'].forEach((c, i) => { const p = at(i * 90, R + 14); S('text', { x: p[0], y: p[1] + 5, 'text-anchor': 'middle', 'font-size': 13, fill: 'currentColor' }, c); });
          for (const l of [...near].sort((a) => (a === L.links[sel] ? 1 : -1))) { const on = l === L.links[sel], p = at(bearing(t, l), (kmBetween(t, l) / far) * R), c = on ? 'var(--ht)' : 'var(--c1)'; const ln = S('line', { x1: w / 2, y1: h / 2, x2: p[0], y2: p[1], 'stroke-width': on ? 4 : 1.5 + (2.5 * l.they) / mx, ...(l.they ? {} : { 'stroke-dasharray': '4 5' }) }); ln.style.stroke = c; const d = S('circle', { cx: p[0], cy: p[1], r: on ? 8 : 6 }); d.style.fill = c; d.style.cursor = 'pointer'; d.addEventListener('click', () => { sel = L.links.indexOf(l); mark2(); }); if (on) S('text', { x: Math.max(50, Math.min(w - 50, p[0])), y: Math.max(14, p[1] - 13), 'text-anchor': 'middle', 'font-size': 13, 'font-weight': 650, fill: 'currentColor' }, l.name); }
        };
        const mark2 = () => { [...tb.children].forEach((r, i) => r.classList.toggle('on', i === sel)); const l = L.links[sel], n = l.name || l.key; said.textContent = `${n}: heard ${t.name} ${l.they} times, and was heard ${l.we} times.${!l.they ? ' It hears nothing back, so this link is one-way.' : !l.we ? ' It isn\'t heard here. It may only listen.' : ''}`; compass(); };
        tb.append(...L.links.map((l, i) => el('tr', { onclick: () => { sel = i; mark2(); } }, el('td', { text: l.name || l.key }), el('td', null, el('span', { class: 'pr' }, el('i', { style: `width:${(l.they / mx) * 100}%` }), el('i', { style: `width:${(l.we / mx) * 100}%` }))), el('td', { class: 'n', text: String(l.they) }), el('td', { class: 'n', text: String(l.we) }), el('td', { class: 'n', text: dist(kmBetween(t, l)) }))));
        out.replaceChildren(el('div', { class: card + ' hxc' }, el('h3', { text: `Who hears ${t.name}` }), el('p', { class: 'mu', text: `Last ${days === 1 ? 'day' : `${days} days`}, as this server's observers saw it.${L.more ? ` ${L.more} weaker links not shown.` : ''}${L.partial ? ' The server cut its answer short.' : ''}` }), el('table', { class: 'lk' }, el('thead', null, el('tr', null, ['Node', 'Both ways', 'Heard it', 'Was heard', 'Distance'].map((x, i) => el('th', { class: i > 1 ? 'n' : '', text: x })))), tb)), el('div', { class: card + ' hxc' }, el('h3', { text: 'How far it gets, each way' }), said, near.length ? svg : el('p', { class: 'mu', text: 'Set this node\'s location to see the compass.' })));
        mark2(); new ResizeObserver(compass).observe(svg);
      }
      const go = () => load(q.value.trim().length >= 2 ? q.value.trim() : '');
      q.addEventListener('keydown', (e) => { if (e.key === 'Enter') go(); });
      body.append(el('div', { class: 'rw', style: 'margin-bottom:12px' }, q, el('button', { type: 'button', text: 'Check', onclick: go }), msg), out); load('');
    }

    // -------------------------------------------- trace a route
    function traceTab(body, live) {
      let way = [], busy = false;
      const me = ME(), all = A.nodes().filter((n) => n.repeater && n.key.length >= 2).sort((a, b) => (kmBetween(me, a) ?? 1e9) - (kmBetween(me, b) ?? 1e9)), nm = (n) => (txt(n.name, 32) || n.key.slice(0, 4).toUpperCase()) + (n.guess ? ' ?' : '');
      let reps = all.filter((n) => n.heard).slice(0, 40), near = -1;   // near: how many of them were heard directly; -1: not known yet
      // the last code on a packet's route is the repeater this radio heard it from: those come first, a trace has to start with one
      async function nearby() {
        const codes = new Map();
        for (const p of A.packets().filter((q) => !q.tx && q.flood).slice(A.last ? -300 : -30)) { const r = A.last ? null : await bytes(p), c = A.last ? A.last(p) : r && !r.cut && r.path[r.path.length - 1]; if (!live()) return; if (c && !me.key.startsWith(c)) codes.set(c, (codes.get(c) || 0) + 1); }
        const first = lastHops(codes, all);
        near = first.length;
        reps = [...first, ...reps.filter((n) => !first.some((f) => f.key === n.key))].slice(0, 40);
        way = way.map((n) => reps.find((r) => r.key === n.key)).filter(Boolean);
        paint();
      }
      const chips = el('div', { class: 'rw', style: 'margin:10px 0;max-height:300px;overflow:auto' }), say = el('p', { class: 'mu', 'aria-live': 'polite' }), legs = el('ul'), send = el('button', { class: 'go', type: 'button', text: 'Send one trace' });
      const paint = () => { const chip = (n) => { const i = way.indexOf(n); return el('button', { type: 'button', 'aria-pressed': i >= 0, text: (i >= 0 ? `${i + 1}. ` : '') + nm(n), onclick: () => { if (busy) return; if (i >= 0) way.splice(i, 1); else if (way.length < 6) way.push(n); paint(); } }); }, part = (t, l) => (l.length ? [el('p', { class: 'mu', style: 'flex:1 0 100%;margin:4px 0 0', text: t }), ...l.map(chip)] : []);
        chips.replaceChildren(...(near < 0 ? part('Finding out which ones this radio hears directly…', reps) : [...part('Heard directly: start with one of these', reps.slice(0, near)), ...part('Heard through others: only after one of the above', reps.slice(near))])); send.disabled = busy || !way.length; if (!busy) say.textContent = way.length ? `You, ${way.map(nm).join(', ')}, and back.` : reps.length ? 'Pick a repeater to begin.' : 'No repeater has been heard yet.'; };
      send.addEventListener('click', async () => {
        const w = [...way], stops = [...w, ...w.slice(0, -1).reverse()], sf = ME().sf; busy = true; paint(); legs.replaceChildren(); say.textContent = 'Sent. Waiting for it to come back…';
        try {
          const r = await A.trace(stops.map((n) => n.key.slice(0, 2).toLowerCase())); if (!live()) return;
          busy = false; paint();
          if (!r) { say.textContent = 'No answer came back. One of the steps may be too weak, or a repeater on the way is too old to pass traces on.'; return; }
          const all = ['You', ...stops.map(nm), 'You'], s = [...r.snr.slice(0, stops.length), r.back], low = Math.min(...s);
          legs.replaceChildren(...s.map((v, i) => el('li', { class: v === low ? 'wk' : '' }, el('span', { text: `${all[i]} to ${all[i + 1]}` }), el('span', { class: 'br' }, el('i', { class: tone(v, sf), style: `width:${Math.max(4, Math.min(100, ((v - SNR_LIMIT[sf]) / 25) * 100))}%` })), el('span', { class: tone(v, sf), text: `${v.toFixed(2)} dB` }))));
          say.textContent = `It made the whole trip. Weakest step: ${low.toFixed(2)} dB, ${(low - SNR_LIMIT[sf]).toFixed(1)} dB above what SF${sf} can read.`;
        } catch (e) { busy = false; paint(); say.textContent = `That didn't work: ${e.message}`; }
      });
      body.append(el('div', { class: 'h' }, el('div', { class: card + ' hxc' }, el('h3', { text: 'Trace a route' }), el('p', { class: 'mu', text: 'Pick up to 6 repeaters in order. One small packet goes out along them and back.' }), chips, el('div', { class: 'rw' }, send, el('button', { type: 'button', text: 'Clear', onclick: () => { if (!busy) { way = []; legs.replaceChildren(); paint(); } } }))), el('div', { class: card + ' hxc' }, el('h3', { text: 'Signal at every step' }), say, legs))); paint(); nearby();
    }

    // -------------------------------------------- the shell
    const TABS = [['follow', 'Follow a packet', followTab], ['test', 'Test a node', testTab], ['links', 'Who hears you', linksTab], ...(A.trace ? [['trace', 'Trace a route', traceTab]] : [])];
    const bar = el('div', { class: 'rw', role: 'tablist' }), side = el('div', { class: 'rw' }), body = el('div');
    box.append(el('div', { class: 'rw top' }, bar, side), body);
    function serverBox() {
      const s = A.server(), unit = el('button', { type: 'button', text: mi ? 'Miles' : 'Km', onclick: () => { mi = !mi; store.set('hx.reach.mi', mi); paint(); } });
      if (s || !A.setServer) { side.replaceChildren(el('span', { class: 'mu', text: s ? `Asks ${s}` : 'No server set' }), unit); return; }
      const pick = el('select', { 'aria-label': 'Server for your area' }, el('option', { value: '', text: 'No server set' }), SERVERS.map(([a, h]) => el('option', { value: h, text: `${a}: ${h}` })));
      pick.addEventListener('change', async () => { if (!pick.value) return; pick.disabled = true; try { await A.setServer(pick.value); } catch (e) { side.append(el('span', { class: 'no', text: e.message })); } paint(); });
      side.replaceChildren(pick, unit);
    }
    function paint() {
      const my = ++token; map?.stop(); map = null; serverBox();
      bar.replaceChildren(...TABS.map(([k, t]) => el('button', { type: 'button', role: 'tab', text: t, 'aria-selected': k === tab, onclick: () => { tab = k; paint(); } })));
      body.replaceChildren(); TABS.find(([k]) => k === tab)[2](body, () => open && my === token);
    }
    return { show() { if (open) return; open = true; paint(); }, hide() { open = false; token++; map?.stop(); }, follow(hash) { if (HASH.test(hash)) { picked = hash; tab = 'follow'; if (open) paint(); } } };
  }
  return { mount, follow, lastHops, testVerdict, testLine, kmBetween, bearing, choose, SNR_LIMIT, SERVERS, readPacket, parsePath, parseReports, parsePlaces, parsePacket, parseAdverts, parseLinks, parseObservers, parseNode };
})();
if (typeof module !== 'undefined') module.exports = HxReach;
