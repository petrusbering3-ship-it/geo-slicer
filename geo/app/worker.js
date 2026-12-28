/* Regner i baggrunden, så siden ikke fryser. */
importScripts("clipper.js", "fflate.js", "engine.js", "skabelon.js", "former.js", "samling.js", "gcode.js", "laeser.js");
const raw = new Map(); let model = null, opt = null, last = null, linjer = [];
const finish = (id, warn = []) => { last = GCode.write(model, opt); const v = GCode.guard(last.gcode), r = Laeser.laes(last.gcode, last.stats, GCode.MAT[last.stats.mat].rho); linjer = r.linjer; postMessage({ id, stats: last.stats, warn: [...model.warn, ...warn], guard: v, z: model.layers.map(l => l.z), h: model.layers.map(l => l.h), geo: { seg: r.seg, linje: r.linje, lag: r.lag }, lagtid: r.lagtid, tab: r.tab, retr: r.retr, uretr: r.uretr, antal: linjer.length }, [r.seg.buffer, r.linje.buffer]); };
onmessage = e => { const d = e.data; try {
  const tick = p => postMessage({ id: d.id, p });
  if (d.do === "load") { const u = d.buf && new Uint8Array(d.buf), t = d.form ? Engine.form(d.form) : d.figur ? Engine.figur(u, d.w, d.h, d.mm, d.hoej) : d.relief ? Engine.relief(u, d.w, d.h, d.mm, d.lav, d.hoej) : d.raa ? new Float32Array(d.buf) : /3mf$/i.test(d.name) ? Engine.parse3MF(fflate.unzipSync(u, { filter: f => /\.model$/i.test(f.name) })) : Engine.parseSTL(u); raw.set(d.key, t); return postMessage({ id: d.id, size: Engine.box(t).size, tri: t.length / 9 }); }
  if (d.do === "hent") return postMessage({ id: d.id, L: d.keys.map(k => raw.get(k)) });
  if (d.do === "vase") { const v = Former.lav(Engine, d.p, tick); model = v.model; opt = { bottom: v.p.bund, brim: v.p.kant, ...d.opt }; return finish(d.id); }
  const O = () => d.objs.map(o => ({ ...o, tri: raw.get(o.key) }));
  if (d.do === "stil") { const farvet = new Set(d.objs.map(o => o.color).filter(Boolean)).size > 0, s = Samling.stil(O(), d.opt.brim, { seq: d.opt.seq, tower: farvet && !d.opt.seq }); return postMessage({ id: d.id, dele: s.dele, tower: s.tower }, s.dele.map(q => q.mesh.buffer)); }
  if (d.do === "model") { const q = Samling.skaer(O(), d.opt, tick); model = q.model; opt = { ...d.opt, ...(q.colors ? { colors: q.colors } : {}) }; return finish(d.id); }
  if (d.do === "skriv") { opt = { ...opt, ...d.opt }; return finish(d.id); }
  if (d.do === "linjer") return postMessage({ id: d.id, fra: d.fra, L: linjer.slice(Math.max(0, d.fra), d.til) });
  if (d.do === "save") { const p = GCode.pack(model, last, d.name); return postMessage({ id: d.id, bytes: p.bytes }, [p.bytes.buffer]); }
} catch (err) { postMessage({ id: d.id, err: err.message }); } };
