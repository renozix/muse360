"""Reglas de código del runtime que el compilador de PC no vigila.

`runtime/core`, `runtime/app` y `runtime/plat/plat.h` tienen que compilar
también con el compilador de respaldo de la consola, que es de 2010. MSVC no
tiene un modo C++03, así que estas reglas se comprueban leyendo el código.
Ver docs/ARCHITECTURE.md.

Cada regla lleva sus propios ejemplos: texto que debe caer y texto parecido
que no. `RuleSamplesTest` los pasa todos, así que un patrón roto se nota
aunque el código real esté limpio.

    python -m unittest discover -s tests/runtime -t tests/runtime
"""
import fnmatch
import os
import re
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
RUNTIME = REPO / "runtime"
CORE = RUNTIME / "core"
APP = RUNTIME / "app"
PLAT_H = RUNTIME / "plat" / "plat.h"
PORTABLE = [CORE, APP]
# Carpetas de un solo backend: usan el SDK de su plataforma y su propio
# compilador. Quedan fuera de las reglas de C++ conservador y de la lista de
# cabeceras permitidas.
BACKEND_FOLDERS = [RUNTIME / "plat" / "pc", RUNTIME / "plat" / "x360"]

BRACE = "inicialización con llaves"
MEMBER_DEFAULT = "valor inicial en la declaración de un miembro"
RANGE_FOR = "for de rango"
RVALUE_REFERENCE = "referencia &&"

# Construcciones posteriores a C++03 o vetadas en el código portable:
# (patrón, motivo, ejemplos que deben caer, ejemplos parecidos que no).
# Los patrones se aplican al texto que devuelve strip().
FORBIDDEN_RULES = [
    (r"\benum\s+(?:class|struct)\b", "enum class",
     ["enum class A { X };", "enum struct A { X };"],
     ["enum { A = 1, B = 2 };", "enum MuseResult { MUSE_RESULT_NONE = 0, MUSE_RESULT_PERFECT = 1 };"]),
    (r"\benum\b(?:\s+(?:class|struct))?(?:\s+[A-Za-z_]\w*)?\s*:", "enum con tipo base",
     ["enum MusePhase : u8 { MUSE_PHASE_PENDING, MUSE_PHASE_DONE };", "enum : u8 { A };",
      "enum MusePhase\n    : u8\n{\n    A\n};"],
     ["enum MusePhase { MUSE_PHASE_PENDING, MUSE_PHASE_DONE };", "enum MusePhase\n{\n    A,\n    B\n};",
      "x = enum_flag ? MUSE_A : MUSE_B;"]),
    (r"\bnullptr\b", "nullptr",
     ["int* p = nullptr;"],
     ["int* p = 0;"]),
    (r"\bauto\b", "auto",
     ["auto x = 1;"],
     ["int automatic = 1;", "int x = autoplay;"]),
    (r"\bconstexpr\b", "constexpr",
     ["constexpr int N = 4;"],
     ["static const int N = 4;"]),
    (r"\bnoexcept\b", "noexcept",
     ["void f(void) noexcept;"],
     ["void f(void);"]),
    (r"\boverride\b", "override",
     ["void f(void) override;"],
     ["u32 override_count = 0;"]),
    (r"\bdecltype\b", "decltype",
     ["decltype(a) b = a;"],
     ["u32 b = a;"]),
    (r"\bstatic_assert\b", "static_assert",
     ["static_assert(sizeof(u32) == 4, \"u32\");"],
     ["typedef char muse_check_u32[sizeof(u32) == 4 ? 1 : -1];"]),
    (r"\b(?:final|alignof|alignas|thread_local|char16_t|char32_t)\b", "palabra clave de C++11",
     ["struct MuseJudge final { u32 count; };", "u32 a = alignof(MuseNote);", "alignas(16) u8 block[16];",
      "static thread_local int t;", "char16_t c;", "char32_t c;"],
     ["u32 final_count = 0;", "u32 finalize = 0;", "u32 alignment = 4;"]),
    (r"=\s*default\b", "= default",
     ["struct A { A() = default; };"],
     ["switch (x) { default: return 0; }", "x = default_value;"]),
    (r"\[\[", "atributo de C++11",
     ["[[nodiscard]] int f(void);"],
     ["x = table[row[0]];", "x = a[b[c[0]]];"]),
    (r"\busing\s+\w+\s*=", "alias con using",
     ["using Byte = unsigned char;"],
     ["u32 using_count = 0;"]),
    # Un lambda empieza donde puede empezar una expresión; un índice va detrás
    # de un nombre, de `]` o de `)`, y `operator[]` detrás de `operator`.
    (r"(?m)(?:^|[^\w\]\)\s]|\breturn)\s*\[[^\[\]]*\]\s*(?:\([^()]*\)\s*)?(?:mutable\s*)?(?:->[^{;]*)?\{",
     "lambda",
     ["sort(a, b, [&judge](u32 i) { return judge.states[i].phase; });", "run([] { return 1; });",
      "f = [=](int x) mutable -> int { return x; };", "[&]() { g(); }();",
      "sort(a, b,\n     [&judge](u32 i) { return i; });", "return [x] { return x; };"],
     ["u8& operator[](u32 index);", "u8& operator [] (u32 index) { return data[index]; }",
      "static const u8 T[2] = { 1, 2 };", "if (a[i]) { b(); }", "x = table[i][j];",
      "int main(int argc, char* argv[]) { return 0; }"]),
    (r"\bstd\s*::", "biblioteca estándar de C++",
     ["std::vector<int> v;"],
     ["u32 std_count = 0;"]),
    (r"\btemplate\b", "plantillas",
     ["template <typename T> T f();"],
     ["u32 template_id = 0;"]),
    (r"\b(?:try|catch|throw)\b", "excepciones",
     ["throw 1;", "try { f(); } catch (...) { }"],
     ["retry(count);", "u32 tries = 0;"]),
    (r"\bnew\b|\bdelete\b|\bmalloc\b|\bcalloc\b|\brealloc\b", "reserva de memoria directa",
     ["char* p = new char[4];", "delete p;", "p = (u8*)malloc(4);", "A(const A&) = delete;"],
     ["u32 new_count = 0;", "renew(p);"]),
    (r"\b(?:sn?printf|v?sn?printf|printf|sscanf|strtol|atoi)\b", "formato de la biblioteca de C",
     ["snprintf(b, 4, \"x\");", "printf(\"x\");", "n = atoi(s);"],
     ["muse_text_format(b, 4, x);"]),
    (r"\b(?:long\s+long|unsigned\s+long|long)\b", "tipos de tamaño variable (usar u32, s64...)",
     ["unsigned long n;", "long long n;", "long n;"],
     ["u32 longest = 0;", "s64 n;"]),
    (r"\bR\"", "cadena literal sin escapes",
     ["const char* s = R\"(a)\";"],
     ["const char* s = \"R\";", "const char* s = \"a\" \"b\";"]),
    # strip() vacía los literales de carácter, así que una comilla entre dos
    # caracteres de palabra solo puede ser un separador de dígitos de C++14.
    (r"\w'\w", "separador de dígitos",
     ["s64 us = 10'000;", "s64 us = 1'000'000;", "u32 mask = 0xFF'FF;"],
     ["char c = 'a';", "if (c == '0' || c == '9') { f(); }", "wide = L'a';", "c = '\\'';"]),
]
FORBIDDEN = [(pattern, what) for pattern, what, _bad, _good in FORBIDDEN_RULES]

# Inicialización con llaves de C++11.
BRACE_MEMBER = r"[:,]\s*[A-Za-z_]\w*\s*\{[^{};]*\}\s*[,{]"      # `: a{1}, b{2} {`
BRACE_RETURN = r"\breturn\s*\{"                                  # `return {1, 2};`
BRACE_ARRAY = r"\]\s*\{"                                         # `u32 t[2]{ 1, 2 };`
# `Tipo nombre{`, con lo que sea dentro de las llaves. También casa con la
# definición de un tipo (`struct Nombre {`), que descarta in_type_definition(),
# y con una directiva (`#define NOMBRE {`), que descarta is_directive_name().
BRACE_DECLARATION = r"(?<![\w:])[A-Za-z_]\w*[\s\*&]+(?!(?:do|else|try)\b)[A-Za-z_]\w*\s*\{"
BRACE_TEMPORARY = r"(?:[=(,]|\breturn\b)\s*[A-Za-z_]\w*\s*\{"    # `= Tipo{...}`, `f(Tipo{...})`
BRACE_SAMPLES = (
    ["MuseNote note{};", "int values{3};", "return {1, 2};", "Foo() : a{1}, b(2) {}",
     "MuseWindows w = MuseWindows{ 1, 2, 3, 4 };", "muse_note_windows(&note, MuseWindows{ 0, 0, 0, 0 });",
     "u32 table[2]{ 1, 2 };", "MuseJudge judge{ notes, states, { 0, 0 } };",
     "return MuseWindows{ 1, 2, 3, 4 };", "const MuseNote* p{ 0 };",
     "struct MuseGame { MuseNote first{}; };",
     "#define MUSE_ZERO_NOTE MuseNote note{}", "#define MUSE_WIDE MuseWindows{ 1, 2, 3, 4 }"],
    ["static const u8 TABLE[2][2] = { { 1, 2 }, { 3, 4 } };", "enum { A = 1, B = 2 };",
     "enum MuseResult { MUSE_RESULT_NONE = 0, MUSE_RESULT_PERFECT = 1 };",
     "enum MuseResult\n{\n    MUSE_RESULT_NONE = 0,\n    MUSE_RESULT_PERFECT = 1\n};",
     "struct PlatFile {};", "union U {};", "struct MuseNote { s32 time_us; };",
     "typedef struct MusePair { u32 a; u32 b; } MusePair;", "MuseWindows w = { 1, 2, 3, 4 };",
     "if (a) { b(); }", "} else { x = 1; }", "do { x += 1; } while (x < 4);",
     "#define MUSE_BEGIN do {", "#define PLAT_RECT_ZERO { 0, 0, 0, 0 }",
     "#  define PLAT_RECT_ZERO { 0, 0, 0, 0 }", "#define MUSE_LIMITS \\\n    { 1, 2 }",
     "#ifndef MUSE_X_H\n#define MUSE_X_H\nenum {\n    A\n};\n#endif", "namespace muse { int x; }",
     "int main(int argc, char** argv) { return 0; }"])

# Un miembro con valor inicial en su declaración (`s32 x = 0;` dentro de un struct).
STRUCT_HEAD = r"\b(?:struct|union|class)\b[^;{}()=]*\{"
# El `= 0` de una función virtual pura: cierra la sentencia y va detrás de la
# lista de parámetros de un nombre, ya vaciada. En `int (*f)(void) = 0` la
# lista va detrás de otro paréntesis y no casa.
PURE_VIRTUAL = r"[A-Za-z_]\w*\s*\(\s*\)\s*(?:(?:const|volatile)\s*)*(?P<equal>=)\s*0\s*$"
MEMBER_DEFAULT_SAMPLES = (
    ["struct MuseSettings { s32 audio_offset_us = 0; };", "struct PlatOptions { int display = 1; };",
     "union U { u32 a = 0; u8 b[4]; };", "class C { int x = 1; };",
     "struct A {\n    int f(void) { return 1; }\n    int x = 2;\n};",
     "void f(void) { struct Local { int x = 1; }; }",
     "struct A { int (*callback)(void) = 0; };", "struct A { virtual void f(void) = 0; int x = 0; };"],
    ["struct MuseNote { s32 time_us; };", "struct A { enum { N = 4 }; u8 data[N]; };",
     "struct A { void set(int value = 0); int x; };", "struct A { static const int N = 4; int x; };",
     "struct A { int f(void) { int x = 0; return x == 1; } };",
     "struct A { A& operator=(const A& other); int x; };",
     "struct MuseWindows w = { 1, 2, 3, 4 };", "struct MuseNote* p = 0;",
     "void f(struct MuseNote* note) { note->lane = 1; }",
     "struct A { virtual void f(void) = 0; };",
     "struct A { virtual u32 size(void) const = 0; virtual ~A(void) {} };",
     "struct A {\n    virtual bool operator==(const A& other) const = 0;\n"
     "    virtual void operator()(u32 index) = 0;\n};"])

RANGE_FOR_SAMPLES = (
    ["for (int v : list) {}", "for (const MuseNote& note : muse_pack_notes(pack)) { use(note); }",
     "for (int v : list) use(v);", "for (int v\n     : list) {\n}"],
    ["for (i = 0; i < n; ++i) { f(i); }", "for (i = f(a ? 1 : 2); i < n; ++i) { g(i); }",
     "for (;;) { break; }", "x = a ? b : c;", "u32 format = 1;"])

# Referencia a valor-r (`Tipo&& nombre`), que se escribe igual que el operador
# lógico. La decide rvalue_reference_positions() por lo que rodea al `&&`.
# Un nombre con forma de tipo: MuseNote, PlatRect, u32, size_t.
TYPE_LIKE_NAME = r"(?:[A-Z][A-Za-z0-9]*[a-z][A-Za-z0-9]*|[us](?:8|16|32|64)|\w+_t)$"
# Palabras que nunca son un operando: detrás de ellas `&&` es una referencia.
TYPE_KEYWORDS = set(["bool", "char", "short", "int", "long", "float", "double", "void",
                     "unsigned", "signed", "wchar_t", "const", "volatile"])
# Palabras que solo van delante de un tipo.
DECLARATION_KEYWORDS = set(["const", "volatile", "static", "extern", "inline", "typedef", "typename",
                            "struct", "class", "union", "enum", "unsigned", "signed", "virtual",
                            "explicit", "mutable", "register", "friend"])
# Palabras cuyo paréntesis encierra una expresión y no una lista de parámetros.
EXPRESSION_KEYWORDS = set(["if", "while", "switch", "return", "sizeof"])
RVALUE_REFERENCE_SAMPLES = (
    ["void take(MuseNote&& note);", "void take(u32 && value);", "PlatRect&& r = make();",
     "void take(const char&& c);", "void take(size_t&& n);",
     "void f(MuseNote&& v);", "T&& x = make();", "void f(T&&);", "Foo& operator=(Foo&& other);",
     "x = static_cast<MuseNote&&>(note);", "void f(count_t&&, int);", "const T&& x = y;",
     "void take(char*&& text);", "MuseNote&& make(void);", "struct A { Ready&& r; };",
     "void f(MuseNote\n       && v);", "if (MuseNote&& n = make()) { f(); }",
     "void f(MuseNote&& = MuseNote());", "typedef MuseNote&& MuseNoteRef;",
     "void take(long&& n);", "void take(MuseNote const&& n);", "void take(a, MuseNote&& b);"],
    ["if (a && b) { c(); }", "ok = x == MUSE_NOTE_HOLD && y;",
     "if (note->type == MUSE_NOTE_TAP && state != 0) { f(); }",
     "if (size != 0 && size < sizeof(text) && ready) { f(); }",
     "ok = count_t && other;", "ok = Ready && other;", "ok = judge->Done && other;",
     "ok = a.u8 && b;", "if (Ready && other) { f(); }", "return Ready && other;",
     "while (judge->Done && Ready) { f(); }", "ok = !Done && other;", "ok = (Ready && other) || x;",
     "ok = a || Ready && other;", "ok = x != Limit && y == Limit && z;", "ok = table[Ready && other];",
     "ok = mask & Ready && other;", "ok = a.b.Done && c->d->u8 && e;",
     "ok = Ready &&\n     other;", "ok = Ready && other == 0;",
     "bool operator&&(const A& other);"])

# Otros textos de C++03 que ninguna regla debe tocar.
GOOD_SAMPLES = [
    "u32 x = y ? 1u : 2u;", "case 1: return 2;", "void f(void) { g(); }",
    "static void zero_bytes(void* dst, u32 size) { u8* p = (u8*)dst; while (size-- != 0) { *p++ = 0; } }",
    "typedef int (*MusePackRead)(void* user, u64 offset, void* dst, u32 size);",
    "#ifndef MUSE_TYPES_H\n#define MUSE_TYPES_H\n#include <stdint.h>\ntypedef uint8_t u8;\n#endif",
    "if (meta->sample_rate != MUSE_PACK_SAMPLE_RATE || meta->channels != 2) { return MUSE_PACK_ERR_META; }",
]

# Literal de coma flotante en cualquiera de sus formas: 0.5, 2.f, .5f, 1000.,
# 1e6, 1E-3 y el hexadecimal 0x1p3. Los enteros hexadecimales (0x1e5) no casan.
FLOAT = (r"\b(?:float|double)\b"
         r"|(?<![\w.])(?:\d+\.\d*(?:[eE][+-]?\d+)?|\.\d+(?:[eE][+-]?\d+)?|\d+[eE][+-]?\d+)[fFlL]?"
         r"|\b0[xX][0-9a-fA-F.]+[pP][+-]?\d+")
FLOAT_SAMPLES = (
    ["s64 us = seconds * 1e6;", "x = y * 1E-3;", "(s32)(x * .5f)", "(s32)(x * 2.f)",
     "(s64)(ms * 1000.)", "x * 0.5", "float f;", "double d;", "x = 0x1p3;", "x = 1.5e3f;"],
    ["x = 0x1e5;", "x = 0xE1;", "x = 0x2e3;", "t = note.time_us;", "x = a[1].b;", "x = 1000;",
     "x = v1.e5;", "x = a1e3;", "void log(const char* text, ...);", "x = (y >> 1) + 16;"])

# Archivos del núcleo que trabajan solo con enteros.
INTEGER_ONLY = ["muse_judge", "muse_autoplay", "muse_clock", "muse_pack", "muse_crc32", "muse_text", "muse_bytes"]
# Cabeceras del sistema que puede incluir el código portable (núcleo y app).
ALLOWED_SYSTEM_HEADERS = {"stdint.h", "stddef.h"}
# Las que puede incluir el resto del código que no es de un solo backend
# (plat.h, plat/common y plat/null): existen en todos los toolchains.
SHARED_SYSTEM_HEADERS = {"stdio.h", "stdlib.h", "stdint.h", "stddef.h", "string.h"}


def strip(text):
    """Quita comentarios y el contenido de cadenas y caracteres, conservando las líneas.

    Un literal termina en su comilla o al final de la línea, lo que llegue
    antes: `#include "..\\"` no arrastra la línea siguiente. Solo sigue en
    otra línea si la primera acaba en barra invertida.
    """
    out = []
    i = 0
    size = len(text)
    while i < size:
        two = text[i:i + 2]
        if two == "//":
            while i < size and text[i] != "\n":
                i += 1
        elif two == "/*":
            end = text.find("*/", i + 2)
            end = size if end < 0 else end + 2
            out.append("\n" * text.count("\n", i, end))
            i = end
        elif text[i] == "'" and is_digit_separator(text, i):
            # 10'000 no abre un literal de carácter: se deja para que lo vea su regla.
            out.append("'")
            i += 1
        elif text[i] in "\"'":
            quote = text[i]
            out.append(quote)
            i += 1
            while i < size and text[i] != quote and text[i] != "\n":
                if text[i] == "\\":
                    if text[i + 1:i + 2] == "\n":
                        out.append("\n")   # literal partido con barra invertida: sigue abajo
                    i += 2
                else:
                    i += 1
            out.append(quote)
            if text[i:i + 1] == quote:
                i += 1   # sin cierre, el salto de línea se queda donde está
        else:
            out.append(text[i])
            i += 1
    return "".join(out)


def is_digit_separator(text, i):
    """Dice si la comilla de text[i] está dentro de un número (10'000, 0xFF'FF)."""
    if i == 0 or i + 1 >= len(text) or not text[i - 1].isalnum() or not text[i + 1].isalnum():
        return False
    start = i
    while start > 0 and (text[start - 1].isalnum() or text[start - 1] in "_'."):
        start -= 1
    return text[start].isdigit()


def sources(folder):
    return sorted(p for p in folder.rglob("*") if p.suffix in (".h", ".cpp"))


def conservative_sources():
    """Código que también compila el compilador de respaldo de la consola."""
    return sources(CORE) + sources(APP) + [PLAT_H]


def in_backend_folder(path):
    return any(folder == path or folder in path.parents for folder in BACKEND_FOLDERS)


def line_of(code, position):
    return code.count("\n", 0, position) + 1


def find(pattern, code):
    return [line_of(code, m.start()) for m in re.finditer(pattern, code)]


def closing(code, start):
    """Posición del cierre que corresponde al paréntesis o la llave de code[start]."""
    opener = code[start]
    closer = ")" if opener == "(" else "}"
    depth = 0
    for i in range(start, len(code)):
        if code[i] == opener:
            depth += 1
        elif code[i] == closer:
            depth -= 1
            if depth == 0:
                return i
    return len(code)


def range_for_positions(code):
    """Un `for` cuya cabecera no tiene ningún punto y coma es un for de rango."""
    out = []
    for match in re.finditer(r"\bfor\s*\(", code):
        end = closing(code, match.end() - 1)
        if ";" not in code[match.end():end]:
            out.append(match.start())
    return out


def last_word(text):
    """La palabra con la que termina un texto, como objeto de coincidencia, o None."""
    return re.search(r"(?<!\w)[A-Za-z_]\w*$", text)


def is_rvalue_reference(left, right):
    """Decide un `&&` por el código que tiene a la izquierda y a la derecha, ya sin espacios.

    Primero lo que no deja dudas. Es una referencia si detrás no cabe un
    operando (`T&&)`, `T&&,`, `T&&>`), si delante hay `*`, `>` o una palabra
    que no puede ser un operando (`int&&`, `const&&`), si lo que sigue es
    `nombre =` (a `a && b` no se le asigna nada), si el nombre de la izquierda
    viene detrás de una palabra de declaración (`const T&& x`) o si es el
    primer parámetro de un `operator`. Es el operador lógico si ese nombre
    viene detrás de `.`, `->`, otro operador, `return` o un paréntesis de
    expresión, como en `ok = judge->Done && other`.

    En lo demás (`f(Ready && other)` frente a `void f(Ready&& other)`) el
    texto no alcanza y decide el nombre de la izquierda, con TYPE_LIKE_NAME.
    """
    if re.search(r"\boperator$", left):
        return False   # `operator&&` es una sobrecarga de C++03
    if re.match(r"[,);>{]|\.\.\.|=(?!=)", right) or left.endswith(("*", ">")):
        return True
    name = last_word(left)
    if not name:
        return False   # detrás de `)`, de `]` o de un número
    if name.group(0) in TYPE_KEYWORDS or re.match(r"[A-Za-z_]\w*\s*=(?!=)", right):
        return True
    before = left[:name.start()].rstrip()
    word = last_word(before)
    if word and word.group(0) in DECLARATION_KEYWORDS:
        return True
    if word and word.group(0) == "return":
        return False
    if before.endswith((".", "->", "=", "!", "<", "|", "&", "+", "-", "/", "%", "^", "~", "?", "[", "*")):
        return False
    if before.endswith("("):
        opener = before[:-1].rstrip()
        caller = last_word(opener)
        if re.search(r"\boperator\s*[^\s\w]*$", opener):
            return True
        if caller and caller.group(0) in EXPRESSION_KEYWORDS:
            return False
        if not caller and not opener.endswith((")", "]", ">")):
            return False   # paréntesis de agrupar: `x = (Ready && other)`
    return re.match(TYPE_LIKE_NAME, name.group(0)) is not None


def rvalue_reference_positions(code):
    """Los `&&` que declaran una referencia a valor-r; ver is_rvalue_reference()."""
    out = []
    for match in re.finditer(r"&&", code):
        if is_rvalue_reference(code[:match.start()].rstrip(), code[match.end():].lstrip()):
            out.append(match.start())
    return out


def in_type_definition(code, brace):
    """Dice si la llave de code[brace] abre la definición de un tipo o un namespace.

    Mira la sentencia desde el `;`, `{` o `}` anterior. `struct MACRO Nombre {`
    también cuenta; a cambio, `struct Tipo nombre{...}` no se detecta.
    """
    start = max(code.rfind(c, 0, brace) for c in ";{}") + 1
    return re.search(r"\b(?:enum|struct|union|class|namespace)\b", code[start:brace]) is not None


def is_directive_name(code, position):
    """Dice si la palabra de code[position] es el nombre de una directiva (`# define`).

    Solo mira esa palabra: el cuerpo de la macro sigue contando como código.
    """
    line_start = code.rfind("\n", 0, position) + 1
    return code[line_start:position].strip() == "#"


def brace_init_positions(code):
    out = []
    for pattern in (BRACE_MEMBER, BRACE_RETURN, BRACE_ARRAY):
        out.extend(m.start() for m in re.finditer(pattern, code))
    for match in re.finditer(BRACE_DECLARATION, code):
        if not in_type_definition(code, match.end() - 1) and not is_directive_name(code, match.start()):
            out.append(match.start())
    for match in re.finditer(BRACE_TEMPORARY, code):
        if not in_type_definition(code, match.end() - 1):
            out.append(match.start())
    return out


def member_default_positions(code):
    """Busca `=` en las declaraciones de miembros de cada struct, union o class.

    Dentro del cuerpo se borra lo que va entre paréntesis (argumentos por
    defecto) y entre llaves (enum anidados, funciones en línea). Los miembros
    `static const` pueden llevar su valor: es C++03. Tampoco cuenta el `= 0`
    de una función virtual pura (PURE_VIRTUAL): para reconocerlo se conservan
    los paréntesis de primer nivel, ya sin contenido.
    """
    out = []
    for match in re.finditer(STRUCT_HEAD, code):
        if re.search(r"\benum\b", match.group(0)):
            continue
        first = match.end()
        body = list(code[first:closing(code, first - 1)])
        depth = 0
        for i, char in enumerate(body):
            if char in "({":
                if depth > 0 or char == "{":
                    body[i] = " "
                depth += 1
            elif char in ")}":
                depth -= 1
                if depth > 0:
                    body[i] = " "
                elif char == "}":
                    body[i] = ";"
            elif depth > 0 and char != "\n":
                body[i] = " "
        text = re.sub(r"\boperator\s*(?:\(\s*\)|[^\s\w(]+)", lambda m: " " * len(m.group(0)),
                      "".join(body))
        for statement in re.finditer(r"[^;]+", text):
            if re.search(r"\bstatic\b", statement.group(0)):
                continue
            pure = re.search(PURE_VIRTUAL, statement.group(0))
            for equal in re.finditer(r"(?<![=!<>])=(?!=)", statement.group(0)):
                if pure and equal.start() == pure.start("equal"):
                    continue
                out.append(first + statement.start() + equal.start())
    return out


def problems_in(code):
    """Lista ordenada de (línea, motivo) de un texto que ya pasó por strip()."""
    out = []
    for pattern, what in FORBIDDEN:
        out.extend((line, what) for line in find(pattern, code))
    out.extend((line_of(code, p), RANGE_FOR) for p in range_for_positions(code))
    out.extend((line_of(code, p), RVALUE_REFERENCE) for p in rvalue_reference_positions(code))
    out.extend((line_of(code, p), BRACE) for p in brace_init_positions(code))
    out.extend((line_of(code, p), MEMBER_DEFAULT) for p in member_default_positions(code))
    return sorted(set(out))


def directive_problems(code):
    """Directivas que no son un include ni la guarda de la cabecera: (línea, texto)."""
    out = []
    guard = None
    for number, line in enumerate(code.split("\n"), 1):
        text = line.strip()
        if not text.startswith("#"):
            continue
        directive = re.sub(r"^#\s*", "#", text)
        if directive.startswith("#include"):
            continue
        match = re.match(r"#ifndef\s+(\w+_H)$", directive)
        if match and guard is None:
            guard = match.group(1)
            continue
        if guard and directive == "#define %s" % guard:
            continue
        if directive == "#endif":
            continue
        out.append((number, text))
    return out


def includes(text):
    """Los `#include` de un archivo, sin los que están comentados: (línea, tipo, nombre, texto)."""
    out = []
    lines = zip(text.split("\n"), strip(text).split("\n"))
    for number, (raw, code) in enumerate(lines, 1):
        if not re.match(r"\s*#\s*include\b", code):
            continue
        match = re.match(r'\s*#\s*include\s*([<"])([^>"]+)[>"]', raw)
        if match:
            out.append((number, match.group(1), match.group(2), raw.strip()))
        else:
            out.append((number, "?", "", raw.strip()))
    return out


def exact_file(path):
    """Como is_file(), pero exige las mismas mayúsculas en cada tramo.

    Windows no las distingue; el toolchain de la consola corre en Linux y sí.
    La barra invertida de un nombre de include no llega hasta aquí como tal,
    porque en Windows `Path` la convierte en separador: la rechazan
    portable_include_ok() y shared_include_ok() antes de formar la ruta.
    """
    path = Path(os.path.normpath(str(path)))
    if not path.is_file() or REPO not in path.parents:
        return False
    current = path
    while current != REPO:
        if current.name not in os.listdir(str(current.parent)):
            return False
        current = current.parent
    return True


def portable_include_ok(path, kind, name):
    """Núcleo y app: solo cabeceras del núcleo, plat.h, stdint.h y stddef.h."""
    if "\\" in name:
        return False   # solo Windows la toma por separador; ver exact_file()
    if kind == "<":
        return name in ALLOWED_SYSTEM_HEADERS
    target = Path(os.path.normpath(str(path.parent / name)))
    return kind == '"' and exact_file(target) and (target.parent == CORE or target == PLAT_H)


def shared_include_ok(path, kind, name):
    """Código que no es de un solo backend: cabeceras comunes de C y archivos del runtime.

    Un archivo entre comillas tiene que existir dentro de `runtime` y fuera de
    las carpetas de backend. Así `"windows.h"`, `<Windows.h>` o `<dxgi.h>` no
    pasan, se escriban como se escriban.
    """
    if "\\" in name:
        return False   # solo Windows la toma por separador; ver exact_file()
    if kind == "<":
        return name in SHARED_SYSTEM_HEADERS
    target = Path(os.path.normpath(str(path.parent / name)))
    return (kind == '"' and exact_file(target) and RUNTIME in target.parents
            and not in_backend_folder(target))


def byte_problems(raw):
    """Motivos por los que un archivo de código no pasa: BOM, tabuladores o retornos de carro."""
    out = []
    if raw.startswith(b"\xef\xbb\xbf"):
        out.append("BOM")
    if b"\t" in raw:
        out.append("tabulador")
    if b"\r" in raw:
        out.append("retorno de carro")
    return out


def git_eol(relative, attribute_lines):
    """Fin de línea que `.gitattributes` fija para una ruta, o None si no fija ninguno.

    Sigue la regla de Git: gana la última línea que casa. Un patrón sin barra
    se compara con el nombre del archivo; uno con barra, con la ruta entera.
    """
    eol = None
    is_text = True
    for line in attribute_lines:
        fields = line.split()
        if not fields or fields[0].startswith("#"):
            continue
        pattern = fields[0]
        if "/" in pattern:
            matches = fnmatch.fnmatchcase(relative, pattern.lstrip("/"))
        else:
            matches = fnmatch.fnmatchcase(relative.rsplit("/", 1)[-1], pattern)
        if not matches:
            continue
        for attribute in fields[1:]:
            if attribute.startswith("eol="):
                eol = attribute[4:]
                is_text = True
            elif attribute in ("-text", "binary"):
                is_text = False
            elif attribute == "text" or attribute.startswith("text="):
                is_text = True
    return eol if is_text else None


def whats(text):
    return set(what for _line, what in problems_in(strip(text)))


class StripTest(unittest.TestCase):
    def test_strip_keeps_code_and_lines(self):
        code = strip('int a; // auto\n/* nullptr\n */ char* s = "new \\" delete"; char c = \'{\';\nint b;')
        self.assertNotIn("auto", code)
        self.assertNotIn("nullptr", code)
        self.assertNotIn("delete", code)
        self.assertIn("int b;", code)
        self.assertEqual(code.count("\n"), 3)

    def test_digit_separator_does_not_hide_the_rest_of_the_line(self):
        for line in ["s64 us = 10'000; auto x = nullptr;", "s64 us = 1'000'000; auto x = nullptr;"]:
            found = whats(line)
            self.assertIn("separador de dígitos", found, line)
            self.assertIn("auto", found, line)
            self.assertIn("nullptr", found, line)

    def test_unfinished_literal_keeps_its_line_break(self):
        """Una comilla sin cerrar, o cerrada tras una barra invertida, no junta dos líneas."""
        for text in ['#include "..\\"\n#include <windows.h>\nint b;', "char c = 'a\nint b;",
                     'const char* s = "a\\\nb";\nint b;', 'const char* s = "a\nint b;\n']:
            code = strip(text)
            self.assertEqual(code.count("\n"), text.count("\n"), text)
            self.assertEqual(code.split("\n")[-1], text.split("\n")[-1], text)
        self.assertEqual(strip('#include "..\\"\n#include <windows.h>\n'),
                         '#include ""\n#include <windows.h>\n')
        self.assertEqual(strip('s = "a\\\nauto b";\nint c;'), 's = "\n";\nint c;')

    def test_character_literals_are_still_emptied(self):
        self.assertEqual(strip("c = 'a'; d = L'b'; e = '\\''; f = '0'+'1';"),
                         "c = ''; d = L''; e = ''; f = ''+'';")


class RuleSamplesTest(unittest.TestCase):
    """Cada patrón, sobre texto que debe casar y texto que no."""

    def rules(self):
        out = [(what, bad, good) for _pattern, what, bad, good in FORBIDDEN_RULES]
        out.append((BRACE,) + BRACE_SAMPLES)
        out.append((MEMBER_DEFAULT,) + MEMBER_DEFAULT_SAMPLES)
        out.append((RANGE_FOR,) + RANGE_FOR_SAMPLES)
        out.append((RVALUE_REFERENCE,) + RVALUE_REFERENCE_SAMPLES)
        return out

    def test_every_rule_has_samples_of_both_kinds(self):
        names = [what for what, _bad, _good in self.rules()]
        self.assertEqual(len(names), len(set(names)))
        for what, bad, good in self.rules():
            self.assertTrue(bad, what)
            self.assertTrue(good, what)

    def test_bad_samples_are_caught_by_their_rule(self):
        for what, bad, _good in self.rules():
            for text in bad:
                self.assertIn(what, whats(text), text)

    def test_good_samples_pass_every_rule(self):
        for _what, _bad, good in self.rules():
            for text in good:
                self.assertEqual(problems_in(strip(text)), [], text)
        for text in GOOD_SAMPLES + FLOAT_SAMPLES[1]:
            self.assertEqual(problems_in(strip(text)), [], text)

    def test_each_brace_pattern_has_its_own_case(self):
        cases = [(BRACE_MEMBER, "Foo() : a{1}, b(2) {}"), (BRACE_RETURN, "return {1, 2};"),
                 (BRACE_ARRAY, "u32 table[2]{ 1, 2 };"), (BRACE_DECLARATION, "MuseNote note{};"),
                 (BRACE_TEMPORARY, "f(&note, MuseWindows{ 0, 0, 0, 0 });")]
        for pattern, text in cases:
            self.assertTrue(re.search(pattern, text), text)
            others = [other for other, _text in cases if other != pattern]
            self.assertFalse(any(re.search(other, text) for other in others), text)

    def test_named_types_are_not_brace_init(self):
        """Un enum con nombre o un struct vacío son C++03."""
        for text in ["enum MuseResult { MUSE_RESULT_NONE = 0, MUSE_RESULT_PERFECT = 1 };",
                     "struct PlatFile {};", "union U {};"]:
            self.assertTrue(re.search(BRACE_DECLARATION, text), text)
            self.assertEqual(brace_init_positions(text), [], text)

    def test_problems_carry_the_line(self):
        code = strip("int a;\nauto b = 1;\nstruct S {\n    int x = 1;\n};\nT3Note n{};\n")
        self.assertEqual(problems_in(code), [(2, "auto"), (4, MEMBER_DEFAULT), (6, BRACE)])

    def test_pure_virtual_is_not_a_member_default(self):
        """El `= 0` de una virtual pura no es un valor inicial; el de un miembro, sí."""
        code = strip("struct A {\n    virtual void f(void) = 0;\n    virtual u32 g(u32 a = 1) const\n"
                     "        = 0;\n    int x = 0;\n    int (*callback)(void) = 0;\n};\n")
        self.assertEqual(problems_in(code), [(5, MEMBER_DEFAULT), (6, MEMBER_DEFAULT)])
        for text in ["int x = 0", "int (*callback)() = 0", "u32 mask = () == 0", "void f() = 1",
                     "void f() = 0 + 1"]:
            self.assertFalse(re.search(PURE_VIRTUAL, text), text)
        for text in ["virtual void f() = 0", "void f() const = 0",
                     "virtual bool   () const volatile = 0\n"]:
            self.assertTrue(re.search(PURE_VIRTUAL, text), text)

    def test_reference_rule_reads_the_context(self):
        """El mismo nombre a la izquierda de `&&` cae o no según lo que lo rodea."""
        for name in ["MuseNote", "Ready", "count_t", "u8", "T", "value"]:
            for text in ["void f(%s&&);", "%s&& x = make();", "const %s&& x;", "A& operator=(%s&& other);",
                         "x = static_cast<%s&&>(y);", "void f(%s*&& p);"]:
                self.assertEqual(whats(text % name), set([RVALUE_REFERENCE]), text % name)
            for text in ["ok = %s && other;", "ok = p->%s && other;", "ok = a.%s && other;",
                         "if (%s && other) { f(); }", "return %s && other;", "ok = (%s && other);",
                         "ok = x == %s && other;", "ok = !%s && other;"]:
                self.assertEqual(whats(text % name), set(), text % name)
        # Donde el texto no alcanza decide el nombre, como antes.
        for text in ["void f(%s&& v);", "%s&& make(void);", "void f(int a, %s&& v);"]:
            for name in ["MuseNote", "PlatRect", "u32", "size_t"]:
                self.assertEqual(whats(text % name), set([RVALUE_REFERENCE]), text % name)
            for name in ["value", "MUSE_NOTE_HOLD", "ready"]:
                self.assertEqual(whats(text % name), set(), text % name)
        self.assertEqual(problems_in("int a;\nvoid f(MuseNote&& v);\nok = a\n    && Ready && b;\n"),
                         [(2, RVALUE_REFERENCE)])

    def test_directive_name_is_not_brace_init(self):
        """`#define NOMBRE {` no declara nada; el cuerpo de la macro se sigue mirando."""
        code = ("#define PLAT_RECT_ZERO { 0, 0, 0, 0 }\n  #  define MUSE_ZERO { 0 }\n"
                "#define MUSE_NOTE MuseNote note{}\n")
        self.assertEqual(problems_in(code), [(3, BRACE)])
        self.assertTrue(is_directive_name(code, code.index("define")))
        self.assertFalse(is_directive_name(code, code.index("PLAT_RECT_ZERO")))
        self.assertFalse(is_directive_name("define a {", 0))

    def test_what_plat_h_and_main_must_not_carry(self):
        """Los tres casos que motivaron ampliar la regla más allá del núcleo."""
        self.assertIn("enum class", whats("enum class PlatMode { A, B };"))
        self.assertIn(MEMBER_DEFAULT, whats("struct PlatOptions { int display = 1; };"))
        self.assertEqual(whats("static auto g_probe = nullptr;"), set(["auto", "nullptr"]))

    def test_float_pattern(self):
        bad, good = FLOAT_SAMPLES
        for text in bad:
            self.assertTrue(re.search(FLOAT, strip(text)), text)
        for text in good:
            self.assertFalse(re.search(FLOAT, strip(text)), text)

    def test_directive_rule(self):
        guard = "#ifndef MUSE_X_H\n#define MUSE_X_H\n#include \"muse_types.h\"\n#  include <stdint.h>\n#endif\n"
        self.assertEqual(directive_problems(guard), [])
        for text in ["#ifdef _WIN32", "#if defined(_XBOX)", "#else", "#elif X", "#pragma once",
                     "#define MUSE_LIMIT 4", "#undef MUSE_LIMIT", "# ifdef _WIN32"]:
            self.assertEqual(directive_problems(guard + text + "\n"), [(6, text)], text)
        # Solo la primera guarda cuenta como guarda.
        self.assertEqual(directive_problems(guard + "#ifndef MUSE_Y_H\n"), [(6, "#ifndef MUSE_Y_H")])

    def test_includes_skip_comments(self):
        text = ('#include "a.h"\n// #include <windows.h>\n/*\n#include <dxgi.h>\n*/\n'
                '  #  include <stdio.h>\nint x; // #include "b.h"\n')
        self.assertEqual([(n, k, name) for n, k, name, _raw in includes(text)],
                         [(1, '"', "a.h"), (6, "<", "stdio.h")])

    def test_include_name_keeps_its_backslashes(self):
        """includes() no arregla el nombre: la barra invertida llega a las reglas, que la rechazan."""
        found = includes('#include "..\\plat\\plat.h"\n#include "..\\"\n#include <sys\\types.h>\n')
        self.assertEqual([(n, k, name) for n, k, name, _raw in found],
                         [(1, '"', "..\\plat\\plat.h"), (2, '"', "..\\"), (3, "<", "sys\\types.h")])
        for _number, kind, name, _raw in found:
            self.assertFalse(portable_include_ok(CORE / "muse_judge.cpp", kind, name), name)
            self.assertFalse(shared_include_ok(RUNTIME / "plat" / "plat.h", kind, name), name)

    def test_portable_include_rule(self):
        path = CORE / "muse_judge.cpp"
        for kind, name in [("<", "stdint.h"), ("<", "stddef.h"), ('"', "muse_types.h"),
                           ('"', "../plat/plat.h")]:
            self.assertTrue(portable_include_ok(path, kind, name), name)
        for kind, name in [("<", "stdio.h"), ("<", "Stdint.h"), ("<", "windows.h"), ('"', "stdint.h"),
                           ('"', "MUSE_Types.h"), ('"', "../plat/PLAT.h"), ('"', "missing.h"),
                           ('"', "../plat/null/plat_null.h"), ('"', "../plat/common/plat_dxt.h"),
                           ('"', "..\\plat\\plat.h"), ('"', ".\\muse_types.h")]:
            self.assertFalse(portable_include_ok(path, kind, name), name)

    def test_shared_include_rule(self):
        path = RUNTIME / "plat" / "common" / "plat_stdio.cpp"
        for kind, name in [("<", "stdio.h"), ("<", "stdlib.h"), ("<", "string.h"), ('"', "../plat.h"),
                           ('"', "plat_dxt.h"), ('"', "../../core/muse_types.h")]:
            self.assertTrue(shared_include_ok(path, kind, name), name)
        for kind, name in [("<", "windows.h"), ("<", "Windows.h"), ('"', "windows.h"),
                           ("<", "d3dcompiler.h"), ("<", "dxgi.h"), ("<", "XInput.h"), ("<", "xaudio2.h"),
                           ("<", "STDIO.H"), ("<", "vector"), ('"', "../PLAT.h"), ('"', "missing.h"),
                           ('"', "../pc/plat_pc.cpp"), ('"', "../../../README.md"), ("?", ""),
                           ('"', "..\\plat.h"), ('"', "..\\..\\core\\muse_types.h"),
                           ('"', "..\\..\\core/muse_types.h")]:
            self.assertFalse(shared_include_ok(path, kind, name), name)

    def test_byte_rule(self):
        self.assertEqual(byte_problems(b"int a;\nint b;\n"), [])
        self.assertEqual(byte_problems(b"\xef\xbb\xbfint a;\n"), ["BOM"])
        self.assertEqual(byte_problems(b"int\ta;\n"), ["tabulador"])
        self.assertEqual(byte_problems(b"int a;\r\nint b;\r\n"), ["retorno de carro"])

    def test_git_eol_rule(self):
        self.assertEqual(git_eol("runtime/core/a.cpp", ["* text=auto eol=lf"]), "lf")
        self.assertEqual(git_eol("runtime/core/a.cpp", ["# nota", "", "*.sh text eol=lf"]), None)
        self.assertEqual(git_eol("tools/a.sh", ["*.sh text eol=lf"]), "lf")
        both = ["* text=auto eol=lf", "*.bat text eol=crlf", "/docs/*.md -text"]
        self.assertEqual(git_eol("tools/a.bat", both), "crlf")
        self.assertEqual(git_eol("tools/a.py", both), "lf")
        self.assertEqual(git_eol("docs/a.md", both), None)
        self.assertEqual(git_eol("tools/a.md", both), "lf")
        self.assertEqual(git_eol("a.cpp", ["* eol=lf", "*.cpp binary"]), None)


class CoreRulesTest(unittest.TestCase):
    maxDiff = None   # la lista de problemas se lee entera

    def test_there_is_code_to_check(self):
        self.assertGreaterEqual(len(sources(CORE)), 15)
        self.assertTrue(PLAT_H.is_file())
        self.assertGreaterEqual(len(sources(APP)), 1)

    def test_conservative_scope(self):
        """El núcleo, la app y plat.h; ningún backend, que tiene su propio compilador."""
        scope = conservative_sources()
        self.assertIn(PLAT_H, scope)
        self.assertIn(APP / "main.cpp", scope)
        self.assertIn(CORE / "muse_judge.cpp", scope)
        self.assertEqual([p for p in scope if in_backend_folder(p)], [])
        self.assertTrue(in_backend_folder(RUNTIME / "plat" / "pc" / "plat_pc.cpp"))
        self.assertTrue(in_backend_folder(RUNTIME / "plat" / "x360" / "probe" / "probe.h"))
        self.assertFalse(in_backend_folder(RUNTIME / "plat" / "common" / "plat_dxt.h"))

    def test_portable_code_uses_conservative_cpp(self):
        problems = []
        for path in conservative_sources():
            code = strip(path.read_text(encoding="utf-8"))
            for line, what in problems_in(code):
                problems.append("%s:%d: %s" % (path.relative_to(REPO).as_posix(), line, what))
        self.assertEqual(problems, [])

    def test_no_platform_conditionals_outside_plat(self):
        """Fuera de runtime/plat solo hay guardas de cabecera e includes."""
        problems = []
        for folder in PORTABLE:
            for path in sources(folder):
                code = strip(path.read_text(encoding="utf-8"))
                for number, text in directive_problems(code):
                    problems.append("%s:%d: %s" % (path.relative_to(REPO).as_posix(), number, text))
        self.assertEqual(problems, [])

    def test_core_includes_only_core_and_plat_interface(self):
        problems = []
        for folder in PORTABLE:
            for path in sources(folder):
                for number, kind, name, raw in includes(path.read_text(encoding="utf-8")):
                    if not portable_include_ok(path, kind, name):
                        problems.append("%s:%d: %s" % (path.relative_to(REPO).as_posix(), number, raw))
        self.assertEqual(problems, [])

    def test_plat_interface_is_neutral(self):
        raw = PLAT_H.read_text(encoding="utf-8")
        text = strip(raw)
        for word in ("windows.h", "HWND", "D3D", "XAUDIO", "_WIN32", "_XBOX", "xsdk"):
            self.assertNotIn(word, text)
        self.assertEqual([name for _n, _kind, name, _raw in includes(raw)], ["../core/muse_types.h"])

    def test_timing_code_is_integer_only(self):
        problems = []
        checked = 0
        for path in sources(CORE):
            if path.stem not in INTEGER_ONLY:
                continue
            checked += 1
            code = strip(path.read_text(encoding="utf-8"))
            for line in find(FLOAT, code):
                problems.append("%s:%d" % (path.relative_to(REPO).as_posix(), line))
        self.assertGreaterEqual(checked, len(INTEGER_ONLY))
        self.assertEqual(problems, [])

    def test_platform_headers_stay_in_their_backend(self):
        """Fuera de plat/pc y plat/x360 no entra ninguna cabecera de un SDK."""
        problems = []
        checked = 0
        for path in sources(RUNTIME):
            if in_backend_folder(path):
                continue
            checked += 1
            for number, kind, name, raw in includes(path.read_text(encoding="utf-8")):
                if not shared_include_ok(path, kind, name):
                    problems.append("%s:%d: %s" % (path.relative_to(REPO).as_posix(), number, raw))
        self.assertGreaterEqual(checked, len(conservative_sources()) + 2)
        self.assertEqual(problems, [])

    def test_sources_are_utf8_without_bom_or_tabs(self):
        problems = []
        for path in sources(RUNTIME) + sources(REPO / "tests" / "runtime"):
            raw = path.read_bytes()
            for what in byte_problems(raw):
                problems.append("%s: %s" % (path.relative_to(REPO).as_posix(), what))
            raw.decode("utf-8")
        self.assertEqual(problems, [])

    def test_gitattributes_keeps_lf_on_checkout(self):
        """Sin esto, Git para Windows (core.autocrlf=true) extrae el código con CRLF
        y la prueba anterior falla en cualquier clon."""
        lines = (REPO / ".gitattributes").read_text(encoding="utf-8").split("\n")
        paths = sources(RUNTIME) + sources(REPO / "tests" / "runtime") + [Path(__file__).resolve()]
        problems = []
        for path in paths:
            relative = path.relative_to(REPO).as_posix()
            if git_eol(relative, lines) != "lf":
                problems.append(relative)
        self.assertEqual(problems, [])
        self.assertEqual(git_eol("tools/x360/build.sh", lines), "lf")


if __name__ == "__main__":
    unittest.main()
