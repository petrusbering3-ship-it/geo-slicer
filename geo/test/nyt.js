const E=require("../app/engine.js"),G=require("../app/gcode.js"),S=require("../app/samling.js"),R=require("../app/laeser.js"),fs=require("fs"),Z=require("fflate"),A=require("assert");
const f=k=>E.form(k),stang=E.parse3MF(Z.unzipSync(fs.readFileSync("/tmp/m/stang.3mf"))),B="#17171A",W="#F5F5F2",M="#E0117F",K={};
function run(n,objs,o,skalFejle){const t0=Date.now();try{const q=S.skaer(objs,o),w=G.write(q.model,{...o,...(q.colors?{colors:q.colors}:{})}),g=G.guard(w.gcode),p=g.ok?G.pack(q.model,w,n):null;K[n]=w.gcode;if(p){fs.writeFileSync("ud/n-"+n+".gcode.3mf",p.bytes);A(G.check(p.bytes).ok);const r=R.laes(w.gcode,w.stats,G.MAT[w.stats.mat].rho);A(Math.abs(r.tab.reduce((a,b)=>a+b.g,0)-w.stats.grams)<.1);A(Math.abs(w.stats.colors.reduce((a,b)=>a+b.g,0)-w.stats.grams)<.1);fs.writeFileSync("ud/n-"+n+".png",G.thumb(q.model,600,[224,17,127],[60,62,70]));}
console.log(g.ok?"OK  ":"NEJ ",n,w.stats.layers+" lag",w.stats.grams+"g","skyl",w.stats.waste,"skift",w.stats.swaps,"bølge",(q.model.wave||0).toFixed(2),(Date.now()-t0)+"ms",g.bad.slice(0,2).join(" | "),q.model.warn.join(" | "));return q}catch(e){console.log(skalFejle?"OK   (afvist)":"FEJL",n,e.message);if(!skalFejle)console.log(e.stack.split("\n")[1])}}
run("tofarvet",[{tri:f("kasse"),color:B,scale:50},{tri:f("kugle"),color:M,scale:60}],{support:"trae"});
run("trefarvet",[{tri:f("kasse"),color:B,scale:40},{tri:f("kugle"),color:M,scale:40,own:{walls:4,density:.4}},{tri:f("kegle"),color:W,scale:40},{tri:f("ring")}],{colors:[{z:0,c:W},{z:5,c:B}]});
run("egne",[{tri:f("kasse"),own:{walls:5,density:0}},{tri:f("cylinder")}],{});
run("seq",[{tri:f("kasse"),scale:60},{tri:f("kugle"),scale:120,color:B}],{seq:true});
run("seq-høj",[{tri:f("kasse")},{tri:f("kugle"),scale:120}],{seq:true},1);
run("seq-tæt",[{tri:f("kasse"),scale:60,pos:[[100,100]]},{tri:f("kugle"),scale:120,pos:[[150,100]]}],{seq:true},1);
for(const b of ["skraa","kuppel","boelge"]){run("bøj-"+b,[{tri:f("cylinder"),scale:150}],{bend:b,bendMm:1.7});}
run("bøj-stang",[{tri:stang}],{bend:"boelge",bendMm:1.5,support:"trae",walls:3});
run("bøj-farver",[{tri:f("kasse"),color:B,scale:80},{tri:f("cylinder"),color:W,scale:80}],{bend:"skraa",bendMm:1.5});
for(const p of ["kube","ringe","trekant","lyn"])run("mønster-"+p,[{tri:f("cylinder")}],{pattern:p,topPattern:"ringe",turn:20,hole:.1,xy:-.05,flow:1.05});
run("spejl",[{tri:f("kegle"),mirror:true}],{gapZ:2,support:"gitter"});
const mut=(n,k,fn)=>{const l=K[k].split("\n");fn(l);const g=G.guard(l.join("\n"));A(!g.ok,"IKKE FANGET "+n);console.log("fanget:",n,"->",g.bad[0])},mark=l=>l.indexOf("; GEO_OBJEKT");
mut("næste ting uden løft","seq",l=>{const i=mark(l);let j=i;while(!l[j].startsWith("G1 Z"))j--;l[j]="G1 Z18.5 F1200"});
mut("falsk ny ting midt i","egne",l=>{const i=l.findIndex((q,i)=>i>60000&&/^G1 X\S+ Y\S+ E/.test(q));l.splice(i,0,"; GEO_OBJEKT")});
mut("næste ting for tæt på","seq",l=>{const i=mark(l);const j=l.findIndex((q,k)=>k>i+40&&/^G1 X\S+ Y\S+ E/.test(q));const a=l.findIndex((q,k)=>/^G1 X\S+ Y\S+ E/.test(q)&&k>1000);l[j]=l[a]});
mut("bølge uden at sige det","bøj-skraa",l=>{const i=l.findIndex(q=>q.startsWith("; GeoWave"));l[i]="; GeoWave: 0.00"});
mut("rejse gennem bølge","bøj-skraa",l=>{for(let i=l.length>>1;i<l.length;i++)if(/^G1 Z\S+ F1200$/.test(l[i])&&/^G1 X\S+ Y\S+ F/.test(l[i+1])){l.splice(i,1);break}});
