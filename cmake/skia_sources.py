"""Prints the Skia source files we use, one per line, read from Skia's own build lists.
usage: skia_sources.py <skia folder> <windows|linux>"""
import re
import sys
from pathlib import Path

root = Path(sys.argv[1])
windows = sys.argv[2] == "windows"

lists = {}
for gni in ("core", "effects", "effects_imagefilters", "gpu", "pathops", "ports", "sksl", "utils"):
    text = re.sub(r"#.*", "", (root / "gn" / f"{gni}.gni").read_text(encoding="utf-8"))
    for name, op, body in re.findall(r"^(\w+)\s*(\+?=)\s*\[(.*?)\]", text, re.S | re.M):
        files = [f.replace("$_src", "src").replace("$_modules", "modules") for f in re.findall(r'"([^"]+)"', body)]
        lists[name] = (lists.get(name, []) if op == "+=" else []) + files

wanted = """skia_core_sources skia_effects_sources skia_colorfilters_sources skia_effects_imagefilter_sources
skia_pathops_sources skia_utils_private skia_ports_sources skia_sksl_core_sources skia_sksl_core_module_sources
skia_sksl_tracing_sources skia_sksl_pipeline_sources skia_sksl_codegen_sources skia_shared_gpu_sources
skia_ganesh_private skia_gpu_gl_private""".split()
files = [f for name in wanted for f in lists[name]]
files += ["src/gpu/ganesh/gl/GrGLMakeNativeInterface_none.cpp", "src/ports/SkDiscardableMemory_none.cpp", "src/ports/SkMemory_malloc.cpp", "src/opts/SkOpts_ml3.cpp", "src/opts/SkOpts_ml4.cpp"]
files += ["modules/skcms/skcms.cc", "modules/skcms/src/skcms_TransformBaseline.cc", "modules/skcms/src/skcms_TransformHsw.cc", "modules/skcms/src/skcms_TransformSkx.cc"]
if windows:
    files += lists["skia_ports_windows_sources"] + ["src/ports/SkLog_win.cpp"]
else:
    files += ["src/ports/SkOSFile_posix.cpp", "src/ports/SkLog_stdio.cpp"]
seen = [f for f in dict.fromkeys(files) if f.endswith((".cpp", ".cc")) and (root / f).exists()]
print("\n".join(seen))
