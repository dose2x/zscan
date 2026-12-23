// A stand-in for the board, to try web/wifimap.html on a PC:
//   node web/mock.mjs        then open http://localhost:4246
// It answers the same requests as src/zs_wifimap.cpp with made-up signals.
import http from 'node:http';
import { readFileSync } from 'node:fs';

const PORT = 4246, TW = 304, TH = 164;
const nets = [['Kitchen Router', -48, -55], ['Neighbor <b>5G</b>', -71, 0], ['Caf\u00e9 "Guest"', -80, -84]];
const st = { ssid: '', err: '', job: 0, prog: 0, rev: 1, max: 120, pts: [],
  floors: [0, 1, 2].map(() => ({ w: 1600, h: 900, plan: 0, rev: 1 })) };
const plan = {}, thumb = {};
let id = 1, tok = '';
const fit = (w, h) => { let tw = TW, th = Math.trunc(TW * h / w); if (th > TH) { th = TH; tw = Math.trunc(TH * w / h); } return { tw: Math.max(1, tw), th: Math.max(1, th) }; };
function run(job, ms, done) {
  st.job = job; st.prog = 0; st.rev++;
  const t = setInterval(() => { st.prog += 10; if (st.prog >= 100) { clearInterval(t); st.job = 0; done?.(); st.rev++; } }, ms / 10);
}
http.createServer((q, s) => {
  const chunks = [];
  q.on('data', c => chunks.push(c)).on('end', () => {
    const u = new URL(q.url, 'http://x'), a = k => u.searchParams.get(k), f = +a('f'), body = Buffer.concat(chunks);
    const out = (code, o = {}) => { s.writeHead(code, { 'Content-Type': 'application/json' }); s.end(JSON.stringify(o)); };
    if (q.method === 'POST' && q.headers['x-zscan'] !== '1') return out(403);
    switch (q.method + ' ' + u.pathname) {
      case 'GET /': s.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8' }); return s.end(readFileSync(new URL('wifimap.html', import.meta.url)));
      case 'GET /api/state': return out(200, st);
      case 'GET /api/nets': return out(200, { nets });
      case 'GET /plan': if (!plan[f]) return out(404); s.writeHead(200, { 'Content-Type': 'image/jpeg' }); return s.end(plan[f]);
      case 'POST /api/sweep': if (st.job) return out(409); run(1, 2000); return out(200);
      case 'POST /api/net': st.ssid = a('ssid'); st.pts = []; st.rev++; return out(200);
      case 'POST /api/measure': {
        if (a('t') === tok) return out(200);
        if (st.job === 2 || !st.ssid) return out(409);
        tok = a('t');
        const x = +a('x'), y = +a('y'), d = Math.hypot(x - 2500, y - 3000) / 1e4;
        const r24 = Math.round(-42 - d * 45), r5 = d > 0.75 ? 0 : Math.round(-45 - d * 62), old = +a('id');
        run(2, 1500, () => { const p = st.pts.find(p => p[0] === old); if (p) { p[4] = r24; p[5] = r5; } else st.pts.push([id++, f, x, y, r24, r5]); });
        return out(200);
      }
      case 'POST /api/del': st.pts = st.pts.filter(p => p[0] !== +a('id')); st.rev++; return out(200);
      case 'POST /api/clear': st.pts = st.pts.filter(p => p[1] !== f); st.rev++; return out(200);
      case 'POST /plan': plan[f] = body; Object.assign(st.floors[f], { w: +a('w'), h: +a('h'), plan: 1 }); st.floors[f].rev++; st.rev++; return out(200, fit(+a('w'), +a('h')));
      case 'POST /thumb': { const t = fit(st.floors[f].w, st.floors[f].h); thumb[f] = body; console.log('thumb', body.length, t.tw * t.th); return out(body.length === t.tw * t.th ? 200 : 400); }
      case 'POST /api/plandel': delete plan[f]; Object.assign(st.floors[f], { w: 1600, h: 900, plan: 0 }); st.floors[f].rev++; st.rev++; return out(200);
    }
    out(404);
  });
}).listen(PORT, '127.0.0.1', () => console.log('http://localhost:' + PORT));
