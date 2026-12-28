let last = null, model = null;
onmessage = e => { const d = e.data; try { const tick = p => postMessage({ id: d.id, p });
  if (d.do === "gem") { const p = GCode.pack(model, last, d.navn); return postMessage({ id: d.id, bytes: p.bytes }, [p.bytes.buffer]); }
  let opt = d.opt; if (d.do === "vase") { const v = Former.lav(Engine, d.p, tick); model = v.model; opt = { ...opt, bottom: v.p.bund, brim: v.p.kant }; }
  else { const b = opt.bend !== "ingen" ? Engine.boej(d.tri, opt.bend, opt.bendMm, 0) : null, brug = b && b.amp >= 0.15; const h = Engine.box(d.tri); if (h.size[0] > 310 || h.size[1] > 300 || h.size[2] > 314) throw new Error("Modellen er for stor til pladen"); model = Engine.slice(brug ? b.tri : d.tri, opt, tick); if (brug) b.tilbage(model); else if (b) model.warn.push("Modellen er for lav eller for smal til bølgede lag, så de blev flade."); }
  last = GCode.write(model, opt); const v = GCode.guard(last.gcode), r = Laeser.laes(last.gcode, last.stats, GCode.MAT[last.stats.mat].rho); if (!v.ok) model = null;
  postMessage({ id: d.id, stats: last.stats, warn: model ? model.warn : [], bad: v.ok ? null : v.bad, seg: r.seg, lag: r.lag }, [r.seg.buffer]);
} catch (err) { postMessage({ id: d.id, err: err.message }); } };
