"""Builds assets/wallpaper/engine.js, the player that goes into every exported wallpaper.

  python tools/wallpaper_engine_js.py build EMCC CLIPPER2_DIR JSON_DIR
  python tools/wallpaper_engine_js.py check     fails when the sources changed since the last build
"""
import glob, hashlib, os, subprocess, sys, tempfile

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
out = os.path.join(root, "assets", "wallpaper", "engine.js")
skip = {"skia_path.cpp", "skia_path.h", "replay.cpp", "replay.h", "svg_export.cpp", "wallpaper.cpp", "wallpaper.h", "arrange.cpp", "arrange.h"}
core = sorted(p for p in glob.glob(os.path.join(root, "src", "core", "*")) if os.path.basename(p) not in skip)
player = [os.path.join(root, "src", "wallpaper", n) for n in ("player.cpp", "player.js")]


def stamp():
    h = hashlib.sha256()
    for p in core + player:
        h.update(open(p, "rb").read().replace(b"\r\n", b"\n"))
    return "// PulsePath wallpaper player. Built by tools/wallpaper_engine_js.py from sources " + h.hexdigest()[:16]


if sys.argv[1] == "check":
    if open(out, encoding="utf-8").readline().strip() != stamp():
        sys.exit("assets/wallpaper/engine.js is older than the nodes it plays. Run tools/wallpaper_engine_js.py build.")
    print("the wallpaper player is up to date")
else:
    emcc, clipper, js = sys.argv[2:5]
    with tempfile.TemporaryDirectory() as tmp:
        made = os.path.join(tmp, "e.js")
        sources = [p for p in core if p.endswith(".cpp")] + [player[0]] + glob.glob(os.path.join(clipper, "CPP/Clipper2Lib/src/*.cpp"))
        subprocess.check_call([emcc, "-std=c++20", "-O3", "-flto", "-w", "-DPULSEPATH_NO_SKIA", "-include", "iterator", "-I" + os.path.join(root, "src"),
                               "-I" + os.path.join(clipper, "CPP/Clipper2Lib/include"), "-I" + os.path.join(js, "include"), *sources,
                               "-sDEFAULT_TO_CXX", "-sSTACK_SIZE=1MB", "-sMODULARIZE", "-sEXPORT_NAME=PulsePathEngine", "-sSINGLE_FILE", "-sALLOW_MEMORY_GROWTH", "-sENVIRONMENT=web",
                               "-sEXPORTED_FUNCTIONS=_malloc,_free", "-sEXPORTED_RUNTIME_METHODS=HEAPF32,HEAPU8", "-o", made])
        text = open(made, encoding="utf-8").read() + "\n" + open(player[1], encoding="utf-8").read()
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write(stamp() + "\n" + text)
    print(out, os.path.getsize(out) // 1024, "KB")
