# Turns the pictures into a small film without the long waits, and writes it to the log.
import base64, glob, os, shutil, subprocess
from PIL import Image, ImageChops
import imageio_ffmpeg
os.makedirs("film/u", exist_ok=True); last = None; still = n = 0
for f in sorted(glob.glob("film/*.jpg")):
    try: s = Image.open(f).convert("L").resize((256, 192))
    except OSError: continue
    if last is not None: still = still + 1 if sum(ImageChops.difference(s, last).histogram()[12:]) < 25 else 0
    last = s
    if still > 3: continue
    shutil.copy(f, "film/u/%05d.jpg" % n); n += 1
subprocess.run([imageio_ffmpeg.get_ffmpeg_exe(), "-y", "-loglevel", "error", "-framerate", "5", "-i", "film/u/%05d.jpg", "-vf", "scale=1024:-2,format=yuv420p", "-c:v", "libx264", "-crf", "24", "-preset", "slow", "-movflags", "+faststart", "film/film.mp4"], check=True)
b = base64.b64encode(open("film/film.mp4", "rb").read()).decode()
print("DATA film", n, len(b)); print("BILLEDE film START")
for i in range(0, len(b), 4000): print("B64:" + b[i:i + 4000])
print("BILLEDE film SLUT")
