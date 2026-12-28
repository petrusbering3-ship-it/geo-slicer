import re,collections,math,zipfile,sys
def rd(g):
    t=None;x=y=0;lay=0;PL=collections.defaultdict(collections.Counter);LL=collections.defaultdict(collections.Counter);on=False
    for l in g.split("\n"):
        if "MACHINE_START_GCODE_END" in l: on=True
        if "MACHINE_END_GCODE_START" in l: break
        if not on: continue
        if l.startswith("; CHANGE_LAYER"): lay+=1
        if l.startswith("; FEATURE:"): t=l[11:].strip()
        if re.match("G[123] ",l):
            m=dict(re.findall(r"([XYZEF])(-?[\d.]+)",l.split(";")[0])); nx=float(m.get("X",x)); ny=float(m.get("Y",y)); d=math.hypot(nx-x,ny-y); e=float(m.get("E",0))
            if e>0 and d>0: PL[lay][t]+=e; LL[lay][t]+=d
            x,y=nx,ny
    return PL,LL
a=rd(open("ref/x/Metadata/plate_1.gcode").read()); b=rd(zipfile.ZipFile("ud/cylinder.gcode.3mf").read("Metadata/plate_1.gcode").decode())
for i in (1,2,4,20,45,46,47,50):
    print(i,"BAMBU",{k:(round(v,1),round(a[1][i][k])) for k,v in a[0][i].items()},"\n   VORES",{k:(round(v,1),round(b[1][i][k])) for k,v in b[0][i].items()})
