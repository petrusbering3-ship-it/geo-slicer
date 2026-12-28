set -e; cd "$(dirname "$0")"; python3 - <<'P'
r=lambda p:open(p,encoding="utf8").read(); c=r("node_modules/clipper-lib/clipper.js"); f=r("node_modules/fflate/umd/index.js"); a=lambda n:r("app/%s.js"%n)
m="\n;\n".join([c,a("engine"),a("former")]); k="\n;\n".join([c,f,a("engine"),a("skabelon"),a("former"),a("gcode"),a("laeser"),r("geo/arb.js")])
e=lambda s:s.replace("</script","<\\/script"); h=r("geo/side.html"); [(_ for _ in ()).throw(0) for x in () ]
h=h.replace("/*KODE*/",e(k)).replace("/*MOTOR*/",e(m)).replace("/*SIDE*/",e(r("geo/side.js"))); import os; os.makedirs("dist/geo",exist_ok=True); open("dist/geo/index.html","w",encoding="utf8").write(h)
P
