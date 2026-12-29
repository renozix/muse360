using System.Text;
using System.Text.RegularExpressions;
using Mono.Cecil;

record StructInfo(string Key, string Name, int Size, int Align, string Text);

// Pasa tipos de C# a C++ y calcula su disposición en la consola: 32 bits, con la alineación natural de cada campo.
class Native(Library lib)
{
	public readonly List<StructInfo> Structs = new();
	readonly Dictionary<string, StructInfo> byKey = new();
	readonly HashSet<string> names = new();

	static string Primitive(string name) => name switch
	{
		"System.Void" => "void", "System.Boolean" => "bool", "System.Char" => "Il2CppChar", "System.SByte" => "int8_t", "System.Byte" => "uint8_t",
		"System.Int16" => "int16_t", "System.UInt16" => "uint16_t", "System.Int32" => "int32_t", "System.UInt32" => "uint32_t", "System.Int64" => "int64_t",
		"System.UInt64" => "uint64_t", "System.Single" => "float", "System.Double" => "double", "System.IntPtr" => "intptr_t", "System.UIntPtr" => "uintptr_t",
		"System.String" => "Il2CppString*", "System.Type" => "Il2CppReflectionType*", "System.Object" => "Il2CppObject*", "System.Exception" => "Il2CppException*",
		"System.Array" => "Il2CppArray*", _ => null
	};

	public string C(TypeReference t)
	{
		switch (t)
		{
			case IModifierType q: return C(q.ElementType);
			case ByReferenceType b: return C(b.ElementType) + "*";
			case PointerType p: return C(p.ElementType) + "*";
			case ArrayType: return "Il2CppArray*";
			case FunctionPointerType: return "Il2CppMethodPointer";
			case GenericParameter: return "Il2CppObject*";
		}
		if (Primitive(t.FullName) is { } simple) return simple;
		var d = lib.Definition(t) ?? throw new Exception("tipo sin resolver: " + t.FullName);
		if (d.IsEnum) return C(d.Fields.First(f => !f.IsStatic).FieldType);
		if (d.IsValueType) return Struct(t).Name;
		return lib.IsDelegate(d) ? "Il2CppDelegate*" : "Il2CppObject*";
	}

	public string Parameters(MethodDefinition d, bool named)
	{
		var list = new List<string>();
		if (d.HasThis) list.Add((d.DeclaringType.IsValueType ? C(d.DeclaringType) + "*" : "Il2CppObject*") + (named ? " self" : ""));
		foreach (var x in d.Parameters) list.Add(C(x.ParameterType) + (named ? " " + Text.Identifier(x.Name, x.Index) : ""));
		return string.Join(", ", list);
	}

	// En una firma, una matriz o una lista solo son punteros: el tipo de sus elementos se declara aparte para que el motor pueda recorrerlas.
	public void RegisterElement(TypeReference t)
	{
		if (t is ByReferenceType b) t = b.ElementType;
		if (t is ArrayType a) C(a.ElementType);
		else if (t is GenericInstanceType { ElementType.FullName: "System.Collections.Generic.List`1" } g) C(g.GenericArguments[0]);
	}

	(int Size, int Align) Measure(string c) => c.EndsWith('*') ? (4, 4) : c switch
	{
		"bool" or "int8_t" or "uint8_t" => (1, 1),
		"Il2CppChar" or "int16_t" or "uint16_t" => (2, 2),
		"int32_t" or "uint32_t" or "float" or "intptr_t" or "uintptr_t" or "Il2CppMethodPointer" => (4, 4),
		"int64_t" or "uint64_t" or "double" => (8, 8),
		_ => Structs.First(s => s.Name == c) is var s ? (s.Size, s.Align) : default
	};

	static int Up(int value, int align) => (value + align - 1) / align * align;

	// Cambia los parámetros genéricos del tipo por sus argumentos.
	static TypeReference Substitute(TypeReference t, GenericInstanceType g)
	{
		switch (t)
		{
			case GenericParameter p when g != null: return g.GenericArguments[p.Position];
			case ArrayType a: return new ArrayType(Substitute(a.ElementType, g), a.Rank);
			case PointerType q: return new PointerType(Substitute(q.ElementType, g));
			case GenericInstanceType i:
				var made = new GenericInstanceType(i.ElementType);
				foreach (var x in i.GenericArguments) made.GenericArguments.Add(Substitute(x, g));
				return made;
			default: return t;
		}
	}

	StructInfo Struct(TypeReference t)
	{
		string key = t.FullName;
		if (byKey.TryGetValue(key, out var known)) return known ?? throw new Exception("tipo que se contiene a sí mismo: " + key);
		byKey[key] = null;
		var d = lib.Definition(t);
		string name = "Muse" + Text.Short(t);
		if (!names.Add(name)) names.Add(name = "Muse" + Text.Clean(key));
		bool fixedPlaces = d.IsExplicitLayout;
		int pack = d.PackingSize, declared = d.ClassSize, offset = 0, end = 0, align = 1;
		string indent = declared > 0 ? "\t\t\t" : "\t";
		var body = new StringBuilder();
		foreach (var f in d.Fields.Where(f => !f.IsStatic))
		{
			string type = C(Substitute(f.FieldType, t as GenericInstanceType)), id = Text.Identifier(Regex.Replace(f.Name, @"^<(.*)>k__BackingField$", "$1"), 0);
			var (size, natural) = Measure(type);
			if (pack > 0 && !fixedPlaces) natural = Math.Min(natural, pack);
			int at = fixedPlaces ? f.Offset : Up(offset, natural);
			offset = at + size;
			end = Math.Max(end, offset);
			align = Math.Max(align, natural);
			string note = Primitive(Text.Strip(f.FieldType).FullName) == null || f.FieldType.IsArray ? " // " + f.FieldType.FullName : "";
			if (fixedPlaces) body.Append($"\t\tstruct {{ {(at > 0 ? $"uint8_t pad_{id}[{at}]; " : "")}{type} {id}; }};{note}\n");
			else body.Append($"{indent}{type} {id};{note}\n");
		}
		int total = Up(Math.Max(Up(end, align), Math.Max(declared, 1)), declared > 0 ? align : 1);
		string text;
		// Un tipo de disposición explícita se empaqueta a 1 en cada campo, como hace il2cpp, y conserva la alineación natural.
		if (fixedPlaces) text = $"struct {name}\n{{\n\tunion\n\t{{\n#pragma pack(push, 1)\n{body}{(declared > 0 ? $"\t\tuint8_t size_[{declared}];\n" : "")}#pragma pack(pop)\n{(align > 1 ? $"\t\tuint{align * 8}_t align_;\n" : "")}\t}};\n}};\n";
		else if (declared > 0) text = $"struct {name}\n{{\n\tunion\n\t{{\n\t\tstruct\n\t\t{{\n{body}\t\t}};\n\t\tuint8_t size_[{declared}];\n\t}};\n}};\n";
		else text = (pack > 0 ? $"#pragma pack(push, {pack})\n" : "") + $"struct {name}\n{{\n{body}}};\n" + (pack > 0 ? "#pragma pack(pop)\n" : "");
		var made = byKey[key] = new(key, name, total, align, text);
		Structs.Add(made);
		return made;
	}

	// Los objetos empiezan con su clase y su monitor (8 bytes); una clase derivada aprovecha el hueco final de su base.
	public int OffsetOf(TypeDefinition t, FieldDefinition wanted)
	{
		int found = -1;
		int End(TypeDefinition x)
		{
			if (x == null || x.FullName == "System.Object") return 8;
			int offset = End(lib.Definition(x.BaseType));
			foreach (var f in x.Fields.Where(f => !f.IsStatic))
			{
				var (size, align) = Measure(C(f.FieldType));
				offset = Up(offset, align);
				if (f == wanted) found = offset;
				offset += size;
			}
			return offset;
		}
		End(t);
		return found;
	}
}

// Nombres de C++ a partir de los de C#.
static class Text
{
	static readonly HashSet<string> Keywords = ("auto bool break case char class const continue default delete do double else enum explicit extern false float for goto if inline int long namespace new operator "
		+ "private protected public register return short signed sizeof static struct switch template this throw true try typedef union unsigned using virtual void volatile while near far and or not xor self").Split(' ').ToHashSet();

	public static string Clean(string s) => Regex.Replace(s, "[^A-Za-z0-9_]", "_");
	public static string Identifier(string name, int index) => string.IsNullOrEmpty(name) ? "a" + index : Keywords.Contains(name) ? name + "_" : Regex.Replace(name, @"\W", "_");
	public static string Nested(TypeReference t) => (t.DeclaringType != null ? Nested(t.DeclaringType) + "_" : "") + Clean(t.Name);
	public static string Path(TypeReference t) => (t.DeclaringType != null ? Path(t.DeclaringType) + "/" : "") + t.Name;
	public static string Namespace(TypeReference t) => t.DeclaringType != null ? Namespace(t.DeclaringType) : t.Namespace;
	public static string Base(MethodDefinition d) => Nested(d.DeclaringType) + "_" + Clean(d.Name).TrimStart('_');
	public static string Il2CppName(TypeReference t) => (t is IModifierType q ? q.ElementType : t).FullName.Replace('/', '.');
	public static TypeReference Strip(TypeReference t) => t is TypeSpecification s and not GenericInstanceType ? Strip(s.ElementType) : t;
	public static string Short(TypeReference t) => t switch
	{
		ByReferenceType b => Short(b.ElementType) + "Ref", PointerType p => Short(p.ElementType) + "Ptr", ArrayType a => Short(a.ElementType) + "Array",
		GenericInstanceType g => Clean(g.Name) + "_" + string.Join("_", g.GenericArguments.Select(Short)), IModifierType q => Short(q.ElementType), _ => Nested(t)
	};
}
