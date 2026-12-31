// Escribe qué campos guarda Unity de cada script, leyendo sus ensamblados con las reglas de serialización documentadas de Unity 2019.4.
//
//     schema <carpeta de ensamblados> <clases: ensamblado|espacio|clase por línea> <salida>
//
// Por clase sale una línea "#ensamblado|espacio|clase|motivo" (el motivo, si no se puede) y otra por campo: nivel, especie, tipo y
// nombre, separados por tabuladores. Especies: P número, S cadena, O referencia a un objeto, B estructura del motor, A matriz o
// List (su elemento va debajo), C clase o estructura con [Serializable], R objeto guardado con [SerializeReference].
using Mono.Cecil;
using System.Text;

var folder = args[0];
var resolver = new DefaultAssemblyResolver();
resolver.AddSearchDirectory(folder);
var assemblies = new Dictionary<string, AssemblyDefinition>();
foreach (var file in Directory.GetFiles(folder, "*.dll"))
{
    try { assemblies[Path.GetFileName(file)] = AssemblyDefinition.ReadAssembly(file, new ReaderParameters { AssemblyResolver = resolver }); }
    catch (BadImageFormatException) { }     // bibliotecas nativas
}

var output = new StringBuilder();
foreach (var line in File.ReadAllLines(args[1]))
{
    var name = line.Split('|');
    var layout = new Layout();
    string why = "";
    if (!assemblies.TryGetValue(name[0].EndsWith(".dll") ? name[0] : name[0] + ".dll", out var assembly)) why = "sin ensamblado";
    else if (assembly.MainModule.GetType(name[1], name[2]) is not TypeDefinition type) why = "sin clase";
    else
    {
        try { layout.Script(type); }
        catch (NotSupportedException e) { why = e.Message; }
    }
    output.Append('#').Append(line).Append('|').Append(why).Append('\n');
    if (why == "") foreach (var field in layout.Lines) output.Append(field).Append('\n');
}
File.WriteAllText(args[2], output.ToString(), new UTF8Encoding(false));

class Layout
{
    const int MaxDepth = 7;                 // Unity deja de mirar clases anidadas a partir de aquí
    static readonly Dictionary<string, string> Numbers = new()
    {
        ["System.Boolean"] = "UInt8", ["System.Byte"] = "UInt8", ["System.SByte"] = "SInt8", ["System.Char"] = "UInt16", ["System.Int16"] = "SInt16", ["System.UInt16"] = "UInt16",
        ["System.Int32"] = "int", ["System.UInt32"] = "unsigned int", ["System.Int64"] = "SInt64", ["System.UInt64"] = "UInt64", ["System.Single"] = "float", ["System.Double"] = "double"
    };
    static readonly HashSet<string> EngineStructs = new()
    {
        "Vector2", "Vector3", "Vector4", "Quaternion", "Matrix4x4", "Color", "Color32", "Rect", "RectInt", "Bounds", "BoundsInt", "Vector2Int", "Vector3Int", "LayerMask",
        "AnimationCurve", "Gradient", "RectOffset", "GUIStyle"
    };

    public readonly List<string> Lines = new();

    void Put(int level, string sort, string type, string name) => Lines.Add($"{level}\t{sort}\t{type}\t{name}");
    static TypeDefinition Resolve(TypeReference t) => t.Resolve() ?? throw new NotSupportedException("tipo sin resolver");
    static bool Has(ICustomAttributeProvider p, string attribute) => p.HasCustomAttributes && p.CustomAttributes.Any(a => a.AttributeType.FullName == attribute);
    static bool IsEngineStruct(TypeDefinition t) => t.Namespace == "UnityEngine" && EngineStructs.Contains(t.Name);
    static string EnumBase(TypeDefinition t) => t.Fields.First(f => f.Name == "value__").FieldType.FullName;

    // Cambia los parámetros genéricos por los argumentos del tipo que los contiene.
    static TypeReference Fill(TypeReference t, GenericInstanceType owner)
    {
        if (owner == null) return t;
        if (t is GenericParameter p) return p.Type == GenericParameterType.Type ? owner.GenericArguments[p.Position] : t;
        if (t is ArrayType a) return new ArrayType(Fill(a.ElementType, owner), a.Rank);
        if (t is not GenericInstanceType g) return t;
        var filled = new GenericInstanceType(g.ElementType);
        foreach (var x in g.GenericArguments) filled.GenericArguments.Add(Fill(x, owner));
        return filled;
    }

    static bool Inherits(TypeReference t, string from)
    {
        while (t != null)
        {
            if (t.FullName == from) return true;
            t = t.Resolve()?.BaseType;
        }
        return false;
    }

    static bool IsSystem(TypeDefinition t)
    {
        var name = t.Module.Assembly.Name.Name;
        return name is "mscorlib" or "netstandard" or "System" || name.StartsWith("System.");
    }

    // La clase y sus bases, de la primera a la última, sin las del motor.
    static void Bases(TypeReference t, List<(TypeDefinition, GenericInstanceType)> found)
    {
        var type = Resolve(t);
        if (type.FullName is "UnityEngine.MonoBehaviour" or "UnityEngine.ScriptableObject" or "UnityEngine.Object" or "System.Object" or "System.ValueType") return;
        if (type.BaseType != null) Bases(Fill(type.BaseType, t as GenericInstanceType), found);
        found.Add((type, t as GenericInstanceType));
    }

    public void Script(TypeDefinition t)
    {
        if (!Inherits(t, "UnityEngine.MonoBehaviour") && !Inherits(t, "UnityEngine.ScriptableObject")) throw new NotSupportedException("no es MonoBehaviour ni ScriptableObject");
        if (t.HasGenericParameters) throw new NotSupportedException("genérica");
        Fields(t, 1, 0);
    }

    void Fields(TypeReference t, int level, int depth)
    {
        var types = new List<(TypeDefinition, GenericInstanceType)>();
        Bases(t, types);
        foreach (var (type, generic) in types) foreach (var f in type.Fields)
        {
            if (f.IsStatic || f.IsLiteral || f.IsInitOnly || f.IsNotSerialized) continue;
            if (Has(f, "UnityEngine.SerializeReference"))
            {
                // En el campo solo va un número; el objeto queda al final del script. Dentro de otra clase o en una matriz no hay ninguno.
                if (depth > 0 || Item(f.FieldType) != null) throw new NotSupportedException("SerializeReference en un sitio desconocido");
                Put(level, "R", "", f.Name);
                continue;
            }
            if (!f.IsPublic && !Has(f, "UnityEngine.SerializeField")) continue;
            if (Has(f, "System.Runtime.CompilerServices.FixedBufferAttribute")) throw new NotSupportedException("búfer fijo");
            var field = Fill(f.FieldType, generic);
            var item = Item(field);
            if (item == null)
            {
                if (IsSaved(field, depth)) Value(field, level, f.Name, depth);
            }
            else if (Item(item) == null && IsSaved(item, depth))
            {
                Put(level, "A", "", f.Name);
                Value(item, level + 1, "data", depth);
            }
        }
    }

    // El elemento de una matriz o de una List; null si no es ninguna de las dos.
    static TypeReference Item(TypeReference t)
    {
        if (t is ArrayType a) return a.Rank == 1 ? a.ElementType : null;
        return t is GenericInstanceType g && g.ElementType.FullName == "System.Collections.Generic.List`1" ? g.GenericArguments[0] : null;
    }

    static bool IsSaved(TypeReference t, int depth)
    {
        if (t is ArrayType or PointerType or ByReferenceType or GenericParameter) return false;
        if (Numbers.ContainsKey(t.FullName) || t.FullName == "System.String") return true;
        if (t.FullName is "System.Object" or "System.IntPtr" or "System.UIntPtr" or "System.Decimal") return false;
        if (t is GenericInstanceType) return false;             // Unity 2019.4 no guarda genéricas, salvo List<T>
        var type = Resolve(t);
        if (type.IsEnum) return EnumBase(type) is not ("System.Int64" or "System.UInt64");
        if (type.IsInterface) return false;
        if (Inherits(type, "UnityEngine.Object") || IsEngineStruct(type)) return true;
        if (IsSystem(type) || !type.IsSerializable || type.IsAbstract && !type.IsValueType || type.HasGenericParameters) return false;
        return !Inherits(type, "System.Delegate") && depth < MaxDepth;
    }

    void Value(TypeReference t, int level, string name, int depth)
    {
        if (Numbers.TryGetValue(t.FullName, out var number)) { Put(level, "P", number, name); return; }
        if (t.FullName == "System.String") { Put(level, "S", "string", name); return; }
        var type = Resolve(t);
        if (type.IsEnum) Put(level, "P", Numbers[EnumBase(type)], name);
        else if (Inherits(type, "UnityEngine.Object")) Put(level, "O", "$" + type.Name, name);
        else if (IsEngineStruct(type)) Put(level, "B", type.Name, name);
        else
        {
            Put(level, "C", type.Name, name);
            Fields(t, level + 1, depth + 1);
        }
    }
}
