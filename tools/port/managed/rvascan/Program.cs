// Dice con qué anchura de elemento usa el código cada campo cuyos datos van dentro del ensamblado (las matrices constantes).
// Los metadatos de il2cpp guardan esos datos como bytes sueltos: sin esto no se sabe cómo pasarlos a big-endian.
// Uso: rvascan <carpeta de ensamblados> <salida.tsv>
// Cada línea: ensamblado, token del campo, bytes, tipos de elemento de las matrices que llena InitializeArray, otros usos y los campos
// estáticos en los que se guardan esas matrices.
using Mono.Cecil;
using Mono.Cecil.Cil;

using var output = new StreamWriter(args[1]) { NewLine = "\n" };
using var resolver = new DefaultAssemblyResolver();
resolver.AddSearchDirectory(args[0]);
int fields = 0;
foreach (var file in Directory.GetFiles(args[0], "*.dll").OrderBy(x => x, StringComparer.Ordinal))
{
	using var module = ModuleDefinition.ReadModule(file, new ReaderParameters { AssemblyResolver = resolver });
	var types = module.GetTypes().ToList();
	var used = types.SelectMany(t => t.Fields).Where(f => f.Attributes.HasFlag(FieldAttributes.HasFieldRVA)).ToDictionary(f => f, f => new Use());
	if (used.Count == 0) continue;
	foreach (var method in types.SelectMany(t => t.Methods).Where(m => m.HasBody)) Scan(method.Body.Instructions, used);
	foreach (var (field, use) in used.OrderBy(x => x.Key.MetadataToken.ToUInt32()))
	{
		output.WriteLine(string.Join('\t', Path.GetFileName(file), field.MetadataToken.ToUInt32(), field.InitialValue.Length, string.Join(',', use.Elements), use.Other, string.Join(',', use.Kept)));
		fields++;
	}
}
using var console = new StreamWriter(Console.OpenStandardOutput());     // siempre en UTF-8
console.WriteLine("campos con datos: " + fields);

// newarr T; dup; ldtoken campo; call InitializeArray: la matriz es la última que se creó.
static void Scan(IEnumerable<Instruction> code, Dictionary<FieldDefinition, Use> used)
{
	string element = "?";
	foreach (var i in code)
	{
		if (i.OpCode.Code == Code.Newarr) element = Element((TypeReference)i.Operand);
		else if (i.OpCode.Code == Code.Newobj && ((MethodReference)i.Operand).DeclaringType is ArrayType many) element = Element(many.ElementType);
		else if (i.Operand is FieldDefinition f && used.TryGetValue(f, out var use))
		{
			if (i.OpCode.Code == Code.Ldtoken && i.Next?.Operand is MethodReference { Name: "InitializeArray" })
			{
				use.Elements.Add(element);
				if (i.Next.Next is { OpCode.Code: Code.Stsfld, Operand: FieldReference kept }) use.Kept.Add(kept.DeclaringType.FullName + "." + kept.Name);
			}
			else use.Other++;
		}
	}
}

// El tipo primitivo; de una enumeración, el que lleva debajo.
static string Element(TypeReference t)
{
	if (t.IsPrimitive) return t.Name;
	return t.Resolve() is { IsEnum: true } e ? e.Fields.First(f => !f.IsStatic).FieldType.Name : "?";
}

class Use { public readonly SortedSet<string> Elements = new(StringComparer.Ordinal), Kept = new(StringComparer.Ordinal); public int Other; }
