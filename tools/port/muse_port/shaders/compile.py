"""En Linux: compila carpetas de GLSL con glslang y el compilador de sombreadores de xsdk.

    python3 -m muse_port.shaders.compile <salida> <carpeta de GLSL> ...

Deja en la salida <archivo>.bin y compiled.json: por cada archivo, lo que el microcódigo necesita (needs) y en qué registro lee cada
recurso (resources), o por qué el compilador lo rechazó (refused).
"""
import json
import multiprocessing
import os
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, os.environ["XSDK_ROOT"] + "/xenos-toolchain")
import xsc.native as native  # noqa: E402

GLSLANG = os.environ["XSDK_TOOLCHAIN"] + "/bin/glslang"


def compile_one(job):
    source, out = job
    with tempfile.NamedTemporaryFile(suffix=".spv") as spirv:
        done = subprocess.run([GLSLANG, "-V", str(source), "-o", spirv.name], capture_output=True, text=True)
        if done.returncode:
            return source.name, {"broken": (done.stdout + done.stderr)[-600:]}
        try:
            container, manifest, resources = native.compile_spirv(Path(spirv.name).read_bytes(), 64, 64, optimize=True)
        except native.CompileError as e:
            return source.name, {"refused": str(e)}
    needs = []
    for item in manifest:
        if isinstance(item[0], int):
            needs.append({"literal": item[:2]})
        elif item[0] == "fixed_loop":
            needs.append({"loop": item[1:3]})
        else:
            return source.name, {"refused": "necesita %s" % item[0]}
    (out / (source.name + ".bin")).write_bytes(container)
    return source.name, {"needs": needs, "resources": [r[:4] for r in resources]}


def main():
    out, folders = Path(sys.argv[1]), map(Path, sys.argv[2:])
    out.mkdir(parents=True, exist_ok=True)
    jobs = [(source, out) for folder in folders for source in sorted(folder.iterdir()) if source.suffix in (".vert", ".frag")]
    with multiprocessing.Pool(int(os.environ.get("JOBS", 1))) as pool:
        result = dict(pool.imap_unordered(compile_one, jobs, chunksize=4))
    (out / "compiled.json").write_text(json.dumps(result), encoding="utf-8")


if __name__ == "__main__":
    main()
