# Makes the test models, and reads the finished G-code for the check of Geo Slicer.
import math, os, re, struct, sys, zipfile
DIR = os.environ.get("GEOTEST", "C:/geotest")


def stl(name, tris):
    with open("%s/%s.stl" % (DIR, name), "wb") as f:
        f.write(b"\0" * 80 + struct.pack("<I", len(tris)))
        for t in tris:
            f.write(struct.pack("<12fH", 0, 0, 0, *[c for p in t for c in p], 0))


def box(x0, y0, z0, x1, y1, z1):
    p = [(x, y, z) for z in (z0, z1) for x, y in ((x0, y0), (x1, y0), (x1, y1), (x0, y1))]
    return [tuple(p[i] for i in t) for t in ((0, 2, 1), (0, 3, 2), (4, 5, 6), (4, 6, 7), (0, 1, 5), (0, 5, 4), (1, 2, 6), (1, 6, 5), (2, 3, 7), (2, 7, 6), (3, 0, 4), (3, 4, 7))]


def dome(r=30, top=12, drop=3, n=96, m=24):
    """A low, soft dome on a short cylinder."""
    ring = [[(r * k / m * math.cos(2 * math.pi * i / n), r * k / m * math.sin(2 * math.pi * i / n), top - drop * (k / m) ** 2) for i in range(n)] for k in range(m + 1)]
    out = []
    for i in range(n):
        j = (i + 1) % n
        a, b = ring[m][i], ring[m][j]
        a0, b0 = (a[0], a[1], 0), (b[0], b[1], 0)
        out += [(ring[0][0], ring[1][i], ring[1][j]), (a0, b0, b), (a0, b, a), ((0, 0, 0), b0, a0)]
        for k in range(1, m):
            out += [(ring[k][i], ring[k + 1][i], ring[k + 1][j]), (ring[k][i], ring[k + 1][j], ring[k][j])]
    return out


def read(name, path):
    g = zipfile.ZipFile(path).read("Metadata/plate_1.gcode").decode("utf8", "replace").splitlines()
    x = y = z = 0.0
    layers, now, feature, amount = [], None, "", {}
    steep = total = 0.0
    low = 0
    for line in g:
        if line.startswith("; CHANGE_LAYER"):
            now = set()
            layers.append(now)
        elif line.startswith("; FEATURE:"):
            feature = line[10:].strip()
        elif re.match(r"G[123]\b", line):
            q = {k: float(v) for k, v in re.findall(r"([XYZE])(-?\d*\.?\d+)", line.split(";")[0])}
            nx, ny, nz = q.get("X", x), q.get("Y", y), q.get("Z", z)
            d, e = math.hypot(nx - x, ny - y), q.get("E", 0)
            if e > 0 and d > 0:
                total += e
                amount[feature] = amount.get(feature, 0) + e
                if now is not None:
                    now.add(round(nz, 2))
                    low += nz < 0.1
                    if d > 0.3:
                        steep = max(steep, abs(nz - z) / d)
            x, y, z = nx, ny, nz
    spread = [max(k) - min(k) if k else 0 for k in layers]
    print("SVAR %s: lag %d, buede lag %d, mest z-forskel i et lag %.2f, stejleste %.1f grader, for lavt %d" % (name, len(layers), sum(v > 0.05 for v in spread), max(spread or [0]), math.degrees(math.atan(steep)), low))
    bent = [i + 1 for i, v in enumerate(spread) if v > 0.05]
    print("SVAR %s: foerste buede lag %s, sidste %s, G-linjer %d" % (name, bent[:1], bent[-1:], sum(v.startswith(("G1 ", "G2 ", "G3 ")) for v in g)))
    print("SVAR %s: plastik %.1f mm, T-linjer %d, %s" % (name, total, sum(bool(re.match(r"T[0-3]\b", v)) for v in g), {k: round(v) for k, v in amount.items()}))
    for key in ("total filament weight", "axis_mode", "enable_prime_tower", "flush_into_infill", "total filament change", "spiral_mode"):
        print("SVAR %s: %s" % (name, [v[:200] for v in g if key in v][:1]))


def linje(src, dst):
    """Adds the line that Bambu Studio looks for before it reads the settings in a file."""
    import hashlib
    a = zipfile.ZipFile(src)
    g = a.read("Metadata/plate_1.gcode").split(b"\n")
    n = next(i for i, v in enumerate(g) if v.startswith(b"; GeoSlicer"))
    print("SVAR hoved", g[:n + 3])
    g.insert(n + 1, b"; BambuStudio compatible file, made by GeoSlicer")
    g = b"\n".join(g)
    with zipfile.ZipFile(dst, "w", zipfile.ZIP_DEFLATED) as z:
        for i in a.namelist():
            z.writestr(i, g if i == "Metadata/plate_1.gcode" else hashlib.md5(g).hexdigest().upper() if i.endswith("gcode.md5") else a.read(i))


if sys.argv[1] == "linje":
    linje(*sys.argv[2:])
elif sys.argv[1] == "lav":
    stl("dome", dome())
    stl("box", box(0, 0, 0, 40, 40, 20))
    stl("table", box(0, 0, 0, 30, 30, 10) + box(-10, 0, 9.99, 40, 30, 14))
else:
    read(sys.argv[1], sys.argv[2])
