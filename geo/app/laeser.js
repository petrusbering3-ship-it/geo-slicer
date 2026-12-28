/* Læser den færdige G-code tilbage til streger, så skærmen viser præcis det, printeren får. */
(function (root) {
  const NAVN = ["Brim", "Bottom surface", "Internal solid infill", "Inner wall", "Sparse infill", "Outer wall", "Top surface", "Bridge", "Support", "Support interface", "Gap infill", "Overhang wall", "Ironing", "Rejse", "Prime tower"], AREA = Math.PI * 1.75 * 1.75 / 4, STRIDE = 10;
  // seg: a(3), b(3), bredde, type + 16 * farve, fart, flow. lag: første streg i hvert lag. linje: linjenummer i filen.
  function laes(gcode, stats, rho) {
    const L = gcode.split("\n"); let i0 = L.indexOf("; MACHINE_START_GCODE_END") + 1; const i1 = L.findIndex((l, i) => i > i0 && l.startsWith("; MACHINE_END_GCODE_START")); let cap = 1 << 16, seg = new Float32Array(cap * STRIDE), linje = new Uint32Array(cap), tid = new Float32Array(cap), n = 0; const lag = []; let x = 145, y = 0, z = 0.2, f = 1200, t = 5, h = 0.2, tool = 0, retr = 0, uretr = 0;
    const tab = NAVN.map(() => ({ s: 0, mm: 0, e: 0, n: 0 }));
    for (let i = i0; i < i1; i++) { const r = L[i], c = r.charCodeAt(0); if (c === 59) { if (r === "; CHANGE_LAYER") lag.push(n); else if (r.startsWith("; FEATURE: ")) { const k = NAVN.indexOf(r.slice(11)); if (k >= 0) t = k; } else if (r.startsWith("; LAYER_HEIGHT: ")) h = +r.slice(16); continue; }
      if (r.startsWith("M620 S")) { const k = +r[6]; if (k < 4) tool = k; continue; } if (!r.startsWith("G1 ")) continue;
      let nx = x, ny = y, nz = z, e = 0; for (const w of r.split(" ")) { const v = +w.slice(1); switch (w[0]) { case "X": nx = v; break; case "Y": ny = v; break; case "Z": nz = v; break; case "E": e = v; break; case "F": f = v; } }
      const d = Math.hypot(nx - x, ny - y); if (d < 1e-6 && Math.abs(nz - z) < 1e-6) { if (e < 0) retr++; else if (e > 0) uretr++; continue; }
      const D = Math.hypot(d, nz - z), ty = e > 0 ? t : 13, sec = e > 0 && d > 0 ? e * AREA / d : 0, q = D / (f / 60); if (n === cap) { cap *= 2; const a = new Float32Array(cap * STRIDE); a.set(seg); seg = a; const b = new Uint32Array(cap); b.set(linje); linje = b; const u = new Float32Array(cap); u.set(tid); tid = u; }
      const o = n * STRIDE; seg[o] = x - 165; seg[o + 1] = y - 160; seg[o + 2] = z; seg[o + 3] = nx - 165; seg[o + 4] = ny - 160; seg[o + 5] = nz; seg[o + 6] = ty === 13 ? 0.12 : Math.min(1, Math.max(0.14, sec / h / 0.98 + 0.2146 * h)); if (ty === 12) seg[o + 6] = 0.16; seg[o + 7] = ty + 16 * tool; seg[o + 8] = f / 60; seg[o + 9] = sec * f / 60; linje[n] = i; tid[n] = q; n++; const T = tab[ty]; T.s += q; T.mm += D; T.e += Math.max(0, e); T.n++; x = nx; y = ny; z = nz; }
    lag.push(n); const sum = tab.reduce((s, q) => s + q.s, 0), k = sum ? stats.seconds / sum : 1, lagtid = []; for (let i = 0; i + 1 < lag.length; i++) { let s = 0; for (let j = lag[i]; j < lag[i + 1]; j++) s += tid[j]; lagtid.push(s * k); }
    return { seg: seg.slice(0, n * STRIDE), linje: linje.slice(0, n), lag, lagtid, retr, uretr, linjer: L, tab: tab.map((q, i) => ({ navn: NAVN[i], s: q.s * k, m: q.mm / 1000, fil: q.e / 1000, g: q.e * AREA / 1000 * rho, n: q.n })) };
  }
  const api = { laes, NAVN, STRIDE }; if (typeof module !== "undefined") module.exports = api; else root.Laeser = api;
})(typeof self !== "undefined" ? self : this);
