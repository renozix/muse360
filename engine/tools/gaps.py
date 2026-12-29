# Escribe muse_gaps.gen.cpp en la carpeta que se le pase: una definición débil de cada función y variable de include/. Con ella, cada paquete enlaza y se
# prueba solo; la definición de verdad sustituye al hueco. Cada declaración va en una sola línea del encabezado.
import re, pathlib, sys
S = pathlib.Path(__file__).resolve().parents[1]
HS = ['muse_base.h', 'muse_object.h', 'muse_script.h', 'muse_scene.h', 'muse_serial.h', 'muse_bundle.h', 'muse_async.h', 'muse_value.h', 'muse_player.h', 'engine_render.h', 'muse_render.h', 'muse_ui.h', 'muse_media.h']
out = ['// Archivo generado por engine/tools/gaps.py a partir de include/. No se edita a mano.', '// Un hueco anota su nombre la primera vez y devuelve cero.', '#include <stdlib.h>']
out += ['#include "%s"' % h for h in HS]
out += ['#define GAP(name) do { static bool seen; if (!seen) { seen = true; xsdk_log_write("contrato: sin escribir %s", name); } } while (0)', '']
n = v = 0
for h in HS:
    out.append('// ---- ' + h)
    for l in (S / 'include' / h).read_text('utf8').splitlines():
        m = re.match(r'extern (\w+) (\w+);', l)
        if m: out.append('__attribute__((weak)) %s %s;' % m.groups()); v += 1; continue
        if re.match(r'(static|inline|typedef|template|extern|struct \w+;|enum|return|#|//|\s|$|\{|\})', l): continue
        m = re.match(r'((?:const |struct )?\w+[ *]+)(\w+)\((.*?)\)( __attribute__\(\(.*\)\))?;', l)
        if not m: continue
        r, name, args, att = m.groups(); r = r.strip()
        body = 'GAP("%s");' % name
        if att and 'noreturn' in att: body += ' abort();'
        elif r != 'void': body += ' return (%s)0;' % r
        args = re.sub(r'(\w+)(?=(\[\w*\])?(,|$))', r'\1', args)
        out.append('__attribute__((weak)) %s %s(%s) { %s }' % (r, name, args, body)); n += 1
path, text = pathlib.Path(sys.argv[1]) / 'muse_gaps.gen.cpp', '\n'.join(out) + '\n'
if not path.is_file() or path.read_text('utf8') != text: path.write_text(text, 'utf8', newline='\n')     # la misma fecha evita recompilar
print('funciones=%d variables=%d' % (n, v))
