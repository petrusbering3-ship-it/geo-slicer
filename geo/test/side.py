import asyncio,json
from playwright.async_api import async_playwright as P
OK="!document.getElementById('gem').disabled"
async def main():
    async with P() as p:
        b=await p.chromium.launch(args=["--use-gl=swiftshader","--enable-webgl","--ignore-gpu-blocklist","--enable-unsafe-swiftshader"])
        async def ny(w,h):
            c=await b.new_context(viewport=dict(width=w,height=h),reduced_motion="reduce"); g=await c.new_page(); g.set_default_timeout(12000); g.on("console",lambda m:print("KONSOL",m.text) if m.type=="error" and "ERR_" not in m.text else None); g.on("pageerror",lambda e:print("FEJL",e))
            await g.add_init_script("window.gemt=null;window.claude={use:async n=>n=='downloads'?{save:async f=>{window.gemt=[f.filename,f.data]}}:null}")
            await g.goto("http://localhost:8934/index.html"); await g.wait_for_timeout(700); return g
        async def vent(g): await g.wait_for_timeout(450); await g.wait_for_function(OK,timeout=90000); await g.wait_for_timeout(300)
        g=await ny(1440,860); print("tom:",await g.inner_text("#besked"))
        await g.set_input_files("#fil","/tmp/m/stang.3mf"); await vent(g); await g.click("[data-pop=former]"); await g.click("[data-grund=kugle]"); await vent(g); await g.click("[data-pop=tekst]"); await g.fill("#tekst","Geo"); await g.click("#lavtekst"); await vent(g); await g.click("[data-objslot='1']"); await vent(g); await g.screenshot(path="ud/i1.png")
        await g.click("[data-omf=ting]"); await g.click("[data-fane=Styrke]"); await g.fill("#f-m\\.walls","5"); await g.keyboard.press("Enter"); await vent(g); await g.screenshot(path="ud/i2.png"); await g.click("[data-omf=alle]"); print("egne:",await g.evaluate("JSON.parse(localStorage['geo-slicer-3']).objs.map(o=>o.own)"))
        await g.fill("#soeg","støtte"); await g.select_option("#f-m\\.support","trae"); await vent(g); await g.fill("#soeg","")
        await g.click("#se"); bx=await g.locator("#kerne").bounding_box(); await g.mouse.click(bx["x"]+25,bx["y"]+bx["height"]*.55); await g.click("#nytskift"); await vent(g); await g.wait_for_timeout(400); await g.screenshot(path="ud/i3.png"); print(await g.inner_text("#sum"),"|",await g.inner_text("#besked"))
        await g.click("#gem"); await g.wait_for_function("window.gemt"); print(await g.evaluate("[window.gemt[0],window.gemt[1].length]"))
        await g.evaluate("window.gemt=null"); await g.click("#gemprojekt"); await g.wait_for_function("window.gemt"); n,t=await g.evaluate("window.gemt"); open("/tmp/projekt.json","w").write(t); print(n,len(t))
        g2=await ny(1440,860); await g2.set_input_files("#fil","/tmp/projekt.json"); await vent(g2); print("projekt åbnet:",await g2.evaluate("JSON.parse(localStorage['geo-slicer-3']).objs.map(o=>o.navn)"))
        for k in range(3): await g2.click("[data-g=slet]"); await g2.wait_for_timeout(500)
        await g2.click("[data-pop=former]"); await g2.click("[data-grund=cylinder]"); await vent(g2); await g2.click("[data-fane=Andet]"); await g2.select_option("#f-m\\.bend","boelge"); await vent(g2); await g2.click("#se"); await g2.select_option("#farvemode","type"); bx=await g2.locator("#kerne").bounding_box(); await g2.mouse.click(bx["x"]+25,bx["y"]+bx["height"]*.5); await g2.wait_for_timeout(500); await g2.screenshot(path="ud/i4.png")
        await g2.click("#fortryd"); await vent(g2)
        await g2.click("[data-mode=vase]"); await vent(g2); await g2.click("#forb"); await g2.wait_for_timeout(400); await g2.screenshot(path="ud/i5.png")
        m=await ny(390,844); await m.click("[data-pop=former]"); await m.click("[data-grund=ring]"); await vent(m); await m.screenshot(path="ud/i6.png",full_page=True); await m.click("#se"); await m.wait_for_timeout(400); await m.screenshot(path="ud/i7.png"); print("mobil bredde",await m.evaluate("document.documentElement.scrollWidth"))
        await b.close()
asyncio.run(main())
