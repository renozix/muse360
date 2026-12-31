import json
import shutil

from ..errors import PortError, need
from ..shaders import donor, extract, pack
from ..shaders.translate import Translator, Unsupported, constants

TITLE = "sombreadores a la GPU de la consola"
NEEDS = ["copy"]
CASES = 12   # ejecuciones al azar con las que se compara cada programa


def sources(ctx):
    out = [ctx.tools / "muse_port" / "shaders", ctx.tools / "shaders", ctx.engine / "xenos" / "shaders", ctx.toolchain]
    if donor.needed(ctx):
        try:
            out.append(donor.place(ctx))
        except PortError as e:
            out.append(str(e))
    return out


def outputs(ctx):
    return [ctx.gen / "shaders.bin"]


def doctor(ctx):
    out = ctx.script(ctx.tools / "shaders" / "run.sh", "ready", check=False).strip()
    ok = out.splitlines()[-1:] == ["listo"]
    found = [("Compilador de sombreadores de xsdk", ok, "presente" if ok else out)]
    if donor.needed(ctx):
        try:
            found.append(("Sombreadores de Windows", True, str(donor.place(ctx))))
        except PortError as e:
            found.append(("Sombreadores de Windows", False, str(e)))
    return found


def translate(shaders, codes, folder):
    """Escribe el GLSL de cada programa que usa la consola. Devuelve {sha: (archivo, interfaz, constantes fijas)} y {sha: motivo} de los que no se pueden."""
    done, refused = {}, {}
    for shader in shaders.values():
        for p in (p for sub in shader["subs"] for p in sub["passes"]):
            for one in pack.drawn(p):
                sha = one["sha"]
                if sha in done or sha in refused:
                    continue
                try:
                    translator = Translator(codes[sha])
                    text = translator.glsl()
                except Unsupported as e:
                    refused[sha] = str(e)
                    continue
                (folder / "dxbc" / (sha + ".dxbc")).write_bytes(codes[sha])
                name = sha + (".frag" if translator.pixel else ".vert")
                (folder / "glsl" / name).write_text(text, encoding="utf-8", newline="\n")
                inputs = [] if translator.pixel else [(translator.locations[e["register"]], pack.CHANNELS[e["semantic"]] + e["index"], e["mask"])
                                                      for e in translator.program["inputs"] if e["register"] in translator.locations]
                done[sha] = name, (translator.pixel, constants(one, translator.registers), inputs, list(translator.samples)), translator.table
    return done, refused


def run(ctx):
    folder, script = ctx.temp / "shaders", ctx.tools / "shaders" / "run.sh"
    shutil.rmtree(folder, ignore_errors=True)
    for name in ("dxbc", "glsl", "xenos"):
        (folder / name).mkdir(parents=True)
    shaders, codes, materials, empty = extract.extract(ctx)
    pack.resolve_uses(shaders.values())
    code = b"".join(path.read_bytes() for path in sorted((ctx.game_data / "Managed").glob("*.dll")))
    words = pack.reachable_words(shaders.values(), materials, code)
    ctx.log("%d variantes no pueden salir y no van" % pack.prune(shaders.values(), words))
    translated, refused = translate(shaders, codes, folder)
    ctx.log("%d sombreadores; %d programas traducidos y %d sin equivalente en la consola" % (len(shaders), len(translated), len(refused)))

    ctx.script(script, "compile", folder / "xenos", folder / "glsl", ctx.engine / "xenos" / "shaders", log="shaders")
    compiled = json.loads((folder / "xenos" / "compiled.json").read_text(encoding="utf-8"))
    for name, one in sorted(compiled.items()):
        need("broken" not in one, "glslang no acepta %s:\n%s" % (name, one.get("broken")))
    programs = {}
    for key, (name, interface, table) in {**translated, **{name: (name, interface, {}) for name, interface in pack.OWN_PROGRAMS.items()}}.items():
        if "refused" in compiled[name]:
            refused[key] = compiled[name]["refused"]
        else:
            programs[key] = pack.program(interface, compiled[name], (folder / "xenos" / (name + ".bin")).read_bytes(), table)
    need(not set(pack.OWN_PROGRAMS) & set(refused), "xsdk no compila los sombreadores de engine/xenos/shaders; actualiza xsdk")
    check(ctx)

    data, library = pack.pack(shaders, programs)
    ctx.gen.mkdir(parents=True, exist_ok=True)
    (ctx.gen / "shaders.bin").write_bytes(data)
    (folder / "refused.json").write_text(json.dumps({"programs": refused, "shaders": library.gaps, "without_programs": empty}, ensure_ascii=False, indent=1), encoding="utf-8")
    ctx.log("shaders.bin: %d sombreadores, %d programas, %d bytes. %d tienen algún pase sin traducir (temp/shaders/refused.json)"
            % (len(library.shaders), len(library.programs), len(data), len(library.gaps)))


def check(ctx, cases=CASES):
    """Compara lo compilado con los programas originales, en simuladores."""
    ctx.script(ctx.tools / "shaders" / "run.sh", "check", ctx.temp / "shaders", cases, log="shaders_check")
    ctx.log("los programas dan lo mismo que los originales en %d casos al azar" % cases)
