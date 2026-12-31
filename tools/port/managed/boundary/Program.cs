// Escribe la frontera entre el motor y el código C# convertido: las declaraciones de C++ de las llamadas internas de UnityEngine, de
// los métodos que llama el motor y de los campos y tipos que comparten. Todo sale de los ensamblados recortados del usuario.
//
// Uso: boundary <ensamblados recortados> <ensamblados sin recortar> <carpeta de salida> <lista.xml>
//
// lista.xml queda con los métodos que el motor llama y el recorte quitó, en el formato de UnityLinker. El paso link la usa para repetir
// el recorte sin perderlos; en el paso boundary, que lee el recorte definitivo, tiene que salir vacía.
// Dos ejecuciones dan los mismos bytes.
using System.Text;
using System.Text.RegularExpressions;
using Mono.Cecil;
using Mono.Cecil.Cil;

const string Head = "// Archivo generado por tools/port/managed/boundary a partir del código C# recortado. No se edita a mano.\n";
string linked = args[0], whole = args[1], folder = args[2], lost = args[3];
var lib = new Library(linked);
var native = new Native(lib);
var sb = new StringBuilder();

// ---------- Llamadas internas de UnityEngine ----------
var icalls = lib.Methods.Where(d => d.IsInternalCall && d.Module.Assembly.Name.Name.StartsWith("UnityEngine")).OrderBy(Resolved, StringComparer.Ordinal)
	.Select(d => new Function(d, native.C(d.ReturnType), native.Parameters(d, true), native.Parameters(d, false))).ToList();
var icallNames = Names(icalls.Select(x => x.D).ToList());
foreach (var x in icalls) foreach (var t in x.D.Parameters.Select(p => p.ParameterType).Append(x.D.ReturnType)) native.RegisterElement(t);

// El motor implementa llamadas que un juego no usa y el recorte le quita. Se declaran también, con los tipos que les falten, para que el
// mismo motor compile con cualquiera; no entran en la tabla, porque nadie las llama.
var kept = icalls.Select(x => Resolved(x.D)).ToHashSet();
var full = new Library(whole);
var fullNative = new Native(full);
var unused = new List<Function>();
foreach (var d in full.Methods.Where(d => d.IsInternalCall && d.Module.Assembly.Name.Name.StartsWith("UnityEngine") && !kept.Contains(Resolved(d)) && full.Knows(d)).OrderBy(Resolved, StringComparer.Ordinal))
{
	unused.Add(new(d, fullNative.C(d.ReturnType), fullNative.Parameters(d, true), fullNative.Parameters(d, false)));
	foreach (var t in d.Parameters.Select(p => p.ParameterType).Append(d.ReturnType)) fullNative.RegisterElement(t);
}
var unusedNames = Names(unused.Select(x => x.D).ToList());

// ---------- Métodos que llama el motor ----------
var marked = lib.Methods.Where(HasNativeMark).OrderBy(d => d.Module.Assembly.Name.Name + "|" + d.FullName, StringComparer.Ordinal).ToList();
var callNames = Names(marked);
var calls = marked.Where(d => !d.HasGenericParameters && !d.DeclaringType.HasGenericParameters)
	.Select(d => new Function(d, native.C(d.ReturnType), native.Parameters(d, true), native.Parameters(d, false))).ToList();

// ---------- Campos que el motor lee o escribe en un objeto de C# ----------
var uses = lib.FieldUses();
var fields = new List<Field>();
foreach (var t in lib.Modules.Where(m => IsEngine(m) || m.Assembly.Name.Name == "mscorlib").SelectMany(Library.AllTypes))
{
	bool list = t.FullName == "System.Collections.Generic.List`1";
	if (t.Module.Assembly.Name.Name == "mscorlib" && !list) continue;
	if (t.IsValueType || t.IsInterface || t.HasGenericParameters && !list || lib.IsDelegate(t) || lib.Derives(t, "System.Attribute")) continue;
	var own = t.Fields.Where(f => !f.IsStatic).ToList();
	if (!list && !HasNativeMark(t) && !t.IsSequentialLayout && !t.IsExplicitLayout && !own.Any(f => f.FieldType.FullName == "System.IntPtr")) continue;
	foreach (var f in own)
	{
		var u = uses.GetValueOrDefault(f);
		string who = list ? "ambos" : f.FieldType.FullName == "System.IntPtr" ? "puntero nativo" : u == default ? "sin uso gestionado"
			: !u.Written && !u.Address ? "escribe el motor" : !u.Read && !u.Address ? "lee el motor" : "gestionado, disposición compartida";
		fields.Add(new(f, who, native.OffsetOf(t, f)));
	}
}
fields = fields.OrderBy(x => x.F.DeclaringType.FullName, StringComparer.Ordinal).ThenBy(x => x.Offset).ToList();
var shared = fields.Select(x => (x.F, x.Who, x.Offset, Name: Text.Nested(x.F.DeclaringType) + "_" + Regex.Replace(x.F.Name, @"\W", "_"), Type: native.C(x.F.FieldType))).ToList();
if (shared.Select(x => x.Name).Distinct().Count() != shared.Count) throw new Exception("dos campos con el mismo nombre de C++");

// ---------- Salidas ----------
Directory.CreateDirectory(folder);
sb.Append("// Tipos por valor que cruzan la frontera, con la disposición que les da il2cpp en la consola (32 bits, big-endian).\n#pragma once\n#include \"il2cpp-config.h\"\n#include \"il2cpp-api-types.h\"\n\n");
foreach (var s in native.Structs) sb.Append($"// {s.Key} ({s.Size} bytes)\n{s.Text}\n");
var known = native.Structs.ToDictionary(s => s.Key, s => s.Name);
var more = fullNative.Structs.Where(s => !known.ContainsKey(s.Key)).ToList();
if (fullNative.Structs.Any(s => known.TryGetValue(s.Key, out var name) && name != s.Name) || more.Any(s => known.ContainsValue(s.Name))) throw new Exception("un tipo cambia de nombre de C++ con el recorte");
sb.Append("// ---- Tipos que solo usan las llamadas que quitó el recorte\n\n");
foreach (var s in more) sb.Append($"// {s.Key} ({s.Size} bytes)\n{s.Text}\n");
Write("muse_types.gen.h");

sb.Append("// Prototipos de las llamadas internas de UnityEngine. Implementar una es definirla en cualquier .cpp que incluya esta\n// cabecera: con enlace de C, una firma distinta es error de compilación y la definición sustituye al símbolo débil.\n// En comentario, el nombre con el que se resuelve; [hilos] = Unity la marca segura fuera del hilo principal.\n#pragma once\n#include \"muse_types.gen.h\"\n\n");
sb.Append($"#define MUSE_ICALL_COUNT {icalls.Count}\n\nextern \"C\" {{\n");
string last = null;
foreach (var (d, ret, pars, _) in icalls)
{
	if (last != d.DeclaringType.FullName) sb.Append($"\n// ---- {last = d.DeclaringType.FullName} ({d.Module.Assembly.Name.Name})\n");
	bool threads = HasFlag(d, "IsThreadSafe") || Attribute(d, "ThreadSafeAttribute") != null;
	sb.Append($"// {d.ReturnType.FullName} {Resolved(d)}{(threads ? " [hilos]" : "")}\n{ret} muse_{icallNames[d]}({pars});\n");
}
sb.Append("\n// ---- Las que quitó el recorte: este juego no las usa. Si una comparte nombre con otra de arriba, no se declara\n");
var taken = icallNames.Values.ToHashSet();
foreach (var (d, ret, pars, _) in unused) if (!taken.Contains(unusedNames[d])) sb.Append($"{ret} muse_{unusedNames[d]}({pars});\n");
sb.Append("}\n");
Write("muse_icalls.gen.h");

sb.Append("// Un sustituto débil por llamada interna: anota el primer uso, cuenta y devuelve cero. La tabla va ordenada por nombre.\n#include \"muse_bridge.h\"\n#include \"muse_icalls.gen.h\"\n#include <string.h>\n\n#define WEAK(stub) __attribute__((weak, alias(#stub)))\n\nextern \"C\" {\n");
for (int i = 0; i < icalls.Count; i++)
{
	var (d, ret, _, types) = icalls[i];
	var clear = new StringBuilder();
	var list = new List<string>();
	if (d.HasThis) list.Add(types.Split(", ")[0]);
	foreach (var p in d.Parameters)
	{
		bool zero = p.ParameterType.IsByReference && p.IsOut;
		list.Add(native.C(p.ParameterType) + (zero ? " o" + p.Index : ""));
		if (zero) clear.Append($"if (o{p.Index}) memset(o{p.Index}, 0, sizeof(*o{p.Index})); ");
	}
	sb.Append($"static {ret} s{i}({string.Join(", ", list)}) {{ muse_icall_miss({i}); {clear}{(ret == "void" ? "" : "return 0; ")}}}\n");
	sb.Append($"{ret} muse_{icallNames[d]}({types}) WEAK(s{i});\n");
}
sb.Append("}\n\nconst MuseIcall muse_icalls[MUSE_ICALL_COUNT] = {\n");
for (int i = 0; i < icalls.Count; i++) sb.Append($"\t{{ \"{Resolved(icalls[i].D)}\", (Il2CppMethodPointer)muse_{icallNames[icalls[i].D]}, (Il2CppMethodPointer)s{i} }},\n");
sb.Append("};\n");
Write("muse_icalls_stub.gen.cpp");

sb.Append("// Métodos gestionados que el motor llama. Cada función resuelve el método la primera vez y salta a su código compilado.\n// Una excepción gestionada sale como Il2CppExceptionWrapper: envolver la llamada en muse_guard.\n// En métodos de instancia de un tipo por valor, self es el objeto en caja.\n#pragma once\n#include \"muse_bridge.h\"\n#include \"muse_types.gen.h\"\n\n");
sb.Append($"#define MUSE_CALL_COUNT {calls.Count}\n\n");
for (int i = 0; i < calls.Count; i++)
{
	var (d, ret, pars, types) = calls[i];
	string name = callNames[d], values = (d.HasThis ? "self, " : "") + string.Concat(d.Parameters.Select(p => Text.Identifier(p.Name, p.Index) + ", "));
	if (d.HasThis && d.DeclaringType.IsValueType) { pars = Regex.Replace(pars, @"^\S+ self", "Il2CppObject* self"); types = Regex.Replace(types, @"^[^,]+", "Il2CppObject*"); }
	sb.Append($"// {d.FullName}{(IsOptional(d) ? " [opcional]" : "")}{(d.IsVirtual ? " [virtual]" : "")}\n");
	sb.Append($"typedef {ret} (*muse_fn_{name})({types}{(types == "" ? "" : ", ")}const MethodInfo*);\n");
	sb.Append($"inline {ret} muse_call_{name}({pars}) {{ const MethodInfo* m; Il2CppMethodPointer f = muse_call_resolve({i}, {(d.HasThis && d.IsVirtual ? "self" : "NULL")}, &m); ");
	sb.Append($"{(ret == "void" ? "" : "return ")}((muse_fn_{name})f)({values}m); }}\n\n");
}
Write("muse_calls.gen.h");

sb.Append("#include \"muse_calls.gen.h\"\n\n// ensamblado, espacio de nombres, tipo (los anidados con /), método, parámetros separados por coma\nconst MuseCall muse_calls[MUSE_CALL_COUNT] = {\n");
foreach (var (d, _, _, _) in calls)
	sb.Append($"\t{{ {Place(d.DeclaringType)}, \"{d.Name}\", \"{string.Join(",", d.Parameters.Select(p => Text.Il2CppName(p.ParameterType)))}\", {d.Parameters.Count}, {(d.IsStatic ? 1 : 0)} }},\n");
sb.Append("};\nMuseCallState muse_call_state[MUSE_CALL_COUNT];\nconst unsigned muse_call_total = MUSE_CALL_COUNT;\n");
Write("muse_calls.gen.cpp");

sb.Append("// Campos de instancia que el motor y el código gestionado comparten por disposición. Acceso: muse_get<muse_fields::X>(o) y\n// muse_set<muse_fields::X>(o, v); las referencias se escriben con muse_set_ref, que pasa por la barrera del recolector.\n#pragma once\n#include \"muse_types.gen.h\"\n\nnamespace muse_fields\n{\n");
foreach (var x in shared) sb.Append($"struct {x.Name} {{ typedef {x.Type} type; enum {{ offset = {x.Offset} }}; }}; // {x.F.FieldType.FullName}; {x.Who}\n");
sb.Append($"}}\n\n#define MUSE_FIELD_COUNT {shared.Count}\n");
Write("muse_fields.gen.h");

sb.Append("#include \"muse_bridge.h\"\n#include \"muse_fields.gen.h\"\n\nconst MuseField muse_field_table[MUSE_FIELD_COUNT] = {\n");
foreach (var x in shared) sb.Append($"\t{{ {Place(x.F.DeclaringType)}, \"{x.F.Name}\", muse_fields::{x.Name}::offset }},\n");
sb.Append("};\nconst unsigned muse_field_total = MUSE_FIELD_COUNT;\n");
Write("muse_fields.gen.cpp");

// ---------- Lo que el motor llama y el recorte quitó ----------
var have = lib.Methods.Select(d => d.FullName).ToHashSet();
int removed = 0;
sb.Append("<linker>\n");
foreach (var file in Directory.GetFiles(whole, "UnityEngine.*Module.dll").OrderBy(x => x, StringComparer.Ordinal))
{
	using var m = ModuleDefinition.ReadModule(file);
	if (!lib.Modules.Any(x => x.Assembly.Name.Name == m.Assembly.Name.Name)) continue;   // el juego no usa ese módulo
	var body = new StringBuilder();
	foreach (var t in Library.AllTypes(m))
	{
		var need = t.Methods.Where(d => HasNativeMark(d) && !have.Contains(d.FullName)).ToList();
		if (need.Count == 0) continue;
		removed += need.Count;
		body.Append($"\t\t<type fullname=\"{Xml(t.FullName)}\" preserve=\"nothing\">\n");
		foreach (var d in need) body.Append($"\t\t\t<method signature=\"{Xml($"{d.ReturnType.FullName} {d.Name}({string.Join(",", d.Parameters.Select(p => p.ParameterType.FullName))})")}\"/>\n");
		body.Append("\t\t</type>\n");
	}
	if (body.Length > 0) sb.Append($"\t<assembly fullname=\"{m.Assembly.Name.Name}\">\n{body}\t</assembly>\n");
}
File.WriteAllText(lost, sb.Append("</linker>\n").ToString());
using var console = new StreamWriter(Console.OpenStandardOutput());     // siempre en UTF-8
console.WriteLine($"{icalls.Count} llamadas internas, {calls.Count} métodos que llama el motor, {shared.Count} campos y {native.Structs.Count} tipos; quitados por el recorte: {removed}");

// ---------- Ayudas ----------
// Solo escribe si cambia: el motor se recompila según la fecha de estos archivos.
void Write(string name)
{
	string path = Path.Combine(folder, name), text = Head + sb;
	if (!File.Exists(path) || File.ReadAllText(path) != text) File.WriteAllText(path, text);
	sb.Clear();
}
static string Xml(string x) => x.Replace("&", "&amp;").Replace("<", "&lt;").Replace(">", "&gt;");
static string Place(TypeDefinition t) => $"\"{t.Module.Assembly.Name.Name}\", \"{Text.Namespace(t)}\", \"{Text.Path(t)}\"";
static bool IsEngine(ModuleDefinition m) => m.Assembly.Name.Name is var n && (n == "UnityEngine" || n.StartsWith("UnityEngine.") && n.EndsWith("Module"));
static CustomAttribute Attribute(ICustomAttributeProvider p, string name) => p.HasCustomAttributes ? p.CustomAttributes.FirstOrDefault(a => a.AttributeType.Name == name) : null;
static bool HasNativeMark(ICustomAttributeProvider p) => (Attribute(p, "RequiredByNativeCodeAttribute") ?? Attribute(p, "UsedByNativeCodeAttribute")) != null;
static bool HasFlag(MethodDefinition d, string name) => d.CustomAttributes.Any(a => a.Properties.Any(p => p.Name == name && p.Argument.Value is true));
static bool IsOptional(MethodDefinition d) => Attribute(d, "RequiredByNativeCodeAttribute") is { } a && (a.Properties.Any(p => p.Name == "Optional" && p.Argument.Value is true) || a.ConstructorArguments.Any(p => p.Value is true));
// il2cpp resuelve una llamada interna por el nombre completo del método, sin el tipo de retorno.
static string Resolved(MethodDefinition d) => d.FullName[(d.ReturnType.FullName.Length + 1)..];
// Nombre de C de cada método: clase y método y, si está sobrecargado, los tipos de sus parámetros.
static Dictionary<MethodDefinition, string> Names(List<MethodDefinition> methods)
{
	var count = methods.GroupBy(Text.Base).ToDictionary(g => g.Key, g => g.Count());
	var names = methods.ToDictionary(d => d, d => count[Text.Base(d)] == 1 ? Text.Base(d) : Text.Base(d) + "__" + string.Join("_", d.Parameters.Select(p => Text.Short(p.ParameterType))));
	return names.Values.Distinct().Count() == names.Count ? names : throw new Exception("dos métodos con el mismo nombre de C++");
}

record Function(MethodDefinition D, string Return, string Parameters, string Types);
record Field(FieldDefinition F, string Who, int Offset);
