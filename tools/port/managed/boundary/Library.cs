using Mono.Cecil;
using Mono.Cecil.Cil;

record struct FieldUse(bool Read, bool Written, bool Address);

// Los ensamblados de una carpeta, con cada definición una sola vez.
class Library
{
	public readonly List<ModuleDefinition> Modules;
	public readonly List<MethodDefinition> Methods;
	readonly Dictionary<string, ModuleDefinition> byName;
	readonly Dictionary<(string, string), TypeDefinition> types = new();
	readonly Dictionary<TypeReference, TypeDefinition> cache = new();

	public Library(string folder)
	{
		var resolver = new DefaultAssemblyResolver();
		resolver.AddSearchDirectory(folder);
		Modules = Directory.GetFiles(folder, "*.dll").OrderBy(x => x, StringComparer.Ordinal)
			.Select(f => ModuleDefinition.ReadModule(f, new ReaderParameters { AssemblyResolver = resolver, InMemory = true })).ToList();
		byName = Modules.GroupBy(m => m.Assembly.Name.Name).ToDictionary(g => g.Key, g => g.First());     // sin recortar, la misma biblioteca puede venir en dos archivos
		foreach (var m in Modules) foreach (var t in AllTypes(m)) types[(m.Assembly.Name.Name, t.FullName)] = t;
		Methods = Modules.SelectMany(AllTypes).SelectMany(t => t.Methods).ToList();
	}

	// Cada tipo seguido de los que lleva dentro.
	public static IEnumerable<TypeDefinition> AllTypes(ModuleDefinition m)
	{
		var stack = new Stack<TypeDefinition>(m.Types.Reverse());
		while (stack.Count > 0)
		{
			var t = stack.Pop();
			yield return t;
			foreach (var n in t.NestedTypes.Reverse()) stack.Push(n);
		}
	}

	// La definición de un tipo, sin sus argumentos; null si es un parámetro genérico o una matriz. El resolutor de Cecil abriría copias propias.
	public TypeDefinition Definition(TypeReference t)
	{
		if (t == null) return null;
		if (t is TypeDefinition d || cache.TryGetValue(t, out d)) return d;
		var e = t.GetElementType();
		if (e is GenericParameter or ArrayType) return cache[t] = null;
		if (e is TypeDefinition own) return cache[t] = own;
		string scope = e.Scope is AssemblyNameReference a ? a.Name : e.Module.Assembly.Name.Name;
		if (!types.TryGetValue((scope, e.FullName), out d) && byName.TryGetValue(scope, out var m))
			d = m.ExportedTypes.Where(x => x.FullName == e.FullName).Select(x => types.GetValueOrDefault(((x.Scope as AssemblyNameReference)?.Name ?? scope, x.FullName))).FirstOrDefault();
		return cache[t] = d;
	}

	// Si están todos los tipos de su firma: un ensamblado puede nombrar los de un módulo que el juego no trae.
	public bool Knows(MethodDefinition d) => d.Parameters.Select(p => p.ParameterType).Append(d.ReturnType).All(Knows);
	bool Knows(TypeReference t) => t switch
	{
		GenericParameter or FunctionPointerType => true,
		GenericInstanceType g => Definition(g) != null && g.GenericArguments.All(Knows),
		TypeSpecification s => Knows(s.ElementType),
		_ => Definition(t) != null
	};

	public bool IsDelegate(TypeDefinition t) => t.BaseType?.FullName is "System.MulticastDelegate" or "System.Delegate";

	public bool Derives(TypeDefinition t, string name)
	{
		for (; t != null; t = Definition(t.BaseType)) if (t.FullName == name) return true;
		return false;
	}

	// Cómo usa cada campo el código C#: lo que solo lee, lo escribe el motor, y al revés.
	public Dictionary<FieldDefinition, FieldUse> FieldUses()
	{
		var uses = new Dictionary<FieldDefinition, FieldUse>();
		foreach (var i in Methods.Where(d => d.HasBody).SelectMany(d => d.Body.Instructions))
		{
			if (i.Operand is not FieldReference r || Definition(r.DeclaringType)?.Fields.FirstOrDefault(x => x.Name == r.Name) is not { } f) continue;
			var u = uses.GetValueOrDefault(f);
			uses[f] = i.OpCode.Code switch { Code.Ldfld or Code.Ldsfld => u with { Read = true }, Code.Stfld or Code.Stsfld => u with { Written = true }, _ => u with { Address = true } };
		}
		return uses;
	}
}
