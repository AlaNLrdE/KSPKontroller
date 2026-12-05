// Prints the members of managed types without loading the assembly (System.Reflection.Metadata only).
// Usage: members <assembly.dll> LIST            -> all type names
//        members <assembly.dll> TypeA [TypeB..] -> fields, properties and methods of each type
// A type name matches the full name (Namespace.Type, Outer/Nested) or the simple name.
using System.Collections.Immutable;
using System.Reflection;
using System.Reflection.Metadata;
using System.Reflection.Metadata.Ecma335;
using System.Reflection.PortableExecutable;

if (args.Length < 2)
{
    Console.Error.WriteLine("usage: members <assembly.dll> LIST | TypeName [TypeName...]");
    return 2;
}

using var stream = File.OpenRead(args[0]);
using var pe = new PEReader(stream);
var md = pe.GetMetadataReader();
var names = new TypeNames(md);
var sig = new SigProvider(names);

bool Generated(string n) => n.Contains('<') || n.Contains('$');

if (args[1] == "LIST")
{
    foreach (var h in md.TypeDefinitions)
    {
        var n = names.Def(h);
        if (!Generated(n)) Console.WriteLine(n);
    }
    return 0;
}

int status = 0;
foreach (var wanted in args.Skip(1))
{
    var hits = md.TypeDefinitions.Where(h =>
    {
        var full = names.Def(h);
        return full == wanted || md.GetString(md.GetTypeDefinition(h).Name) == wanted;
    }).ToList();
    if (hits.Count == 0)
    {
        Console.Error.WriteLine("type not found: " + wanted);
        status = 1;
        continue;
    }
    foreach (var h in hits)
    {
        var t = md.GetTypeDefinition(h);
        var baseName = t.BaseType.IsNil ? "" : " : " + names.Any(t.BaseType);
        Console.WriteLine("type " + names.Def(h) + baseName + "  [" + t.Attributes + "]");
        foreach (var fh in t.GetFields())
        {
            var f = md.GetFieldDefinition(fh);
            var n = md.GetString(f.Name);
            if (Generated(n)) continue;
            var line = "  field " + f.DecodeSignature(sig, null) + " " + n + "  [" + f.Attributes + "]";
            var c = f.GetDefaultValue();
            if (!c.IsNil) line += " = " + ConstantText(md, md.GetConstant(c));
            Console.WriteLine(line);
        }
        foreach (var ph in t.GetProperties())
        {
            var p = md.GetPropertyDefinition(ph);
            var n = md.GetString(p.Name);
            if (Generated(n)) continue;
            var acc = p.GetAccessors();
            var ps = p.DecodeSignature(sig, null);
            var idx = ps.ParameterTypes.Length > 0 ? "[" + string.Join(", ", ps.ParameterTypes) + "]" : "";
            Console.WriteLine("  prop  " + ps.ReturnType + " " + n + idx + " {" +
                (acc.Getter.IsNil ? "" : " get;") + (acc.Setter.IsNil ? "" : " set;") + " }");
        }
        foreach (var mh in t.GetMethods())
        {
            var m = md.GetMethodDefinition(mh);
            var n = md.GetString(m.Name);
            if (Generated(n)) continue;
            var ms = m.DecodeSignature(sig, null);
            var pnames = m.GetParameters().Select(x => md.GetParameter(x))
                .Where(x => x.SequenceNumber > 0).ToDictionary(x => x.SequenceNumber, x => md.GetString(x.Name));
            var parms = ms.ParameterTypes.Select((pt, i) =>
                pt + (pnames.TryGetValue(i + 1, out var pn) ? " " + pn : ""));
            var stat = (m.Attributes & MethodAttributes.Static) != 0 ? "static " : "";
            var vis = (m.Attributes & MethodAttributes.MemberAccessMask).ToString().ToLowerInvariant();
            Console.WriteLine("  meth  " + vis + " " + stat + ms.ReturnType + " " + n + "(" + string.Join(", ", parms) + ")");
        }
    }
}
return status;

static string ConstantText(MetadataReader md, Constant c)
{
    var r = md.GetBlobReader(c.Value);
    return c.TypeCode switch
    {
        ConstantTypeCode.Boolean => r.ReadBoolean().ToString(),
        ConstantTypeCode.Char => "'" + r.ReadChar() + "'",
        ConstantTypeCode.SByte => r.ReadSByte().ToString(),
        ConstantTypeCode.Byte => r.ReadByte().ToString(),
        ConstantTypeCode.Int16 => r.ReadInt16().ToString(),
        ConstantTypeCode.UInt16 => r.ReadUInt16().ToString(),
        ConstantTypeCode.Int32 => r.ReadInt32().ToString(),
        ConstantTypeCode.UInt32 => r.ReadUInt32().ToString(),
        ConstantTypeCode.Int64 => r.ReadInt64().ToString(),
        ConstantTypeCode.UInt64 => r.ReadUInt64().ToString(),
        ConstantTypeCode.Single => r.ReadSingle().ToString("R"),
        ConstantTypeCode.Double => r.ReadDouble().ToString("R"),
        ConstantTypeCode.String => "\"" + r.ReadUTF16(r.Length) + "\"",
        _ => "null",
    };
}

sealed class TypeNames(MetadataReader md)
{
    public string Def(TypeDefinitionHandle h)
    {
        var t = md.GetTypeDefinition(h);
        var n = md.GetString(t.Name);
        var outer = t.GetDeclaringType();
        if (!outer.IsNil) return Def(outer) + "/" + n;
        var ns = md.GetString(t.Namespace);
        return ns.Length > 0 ? ns + "." + n : n;
    }

    public string Ref(TypeReferenceHandle h)
    {
        var t = md.GetTypeReference(h);
        var n = md.GetString(t.Name);
        if (t.ResolutionScope.Kind == HandleKind.TypeReference)
            return Ref((TypeReferenceHandle)t.ResolutionScope) + "/" + n;
        var ns = md.GetString(t.Namespace);
        return ns.Length > 0 ? ns + "." + n : n;
    }

    public string Any(EntityHandle h) => h.Kind switch
    {
        HandleKind.TypeDefinition => Def((TypeDefinitionHandle)h),
        HandleKind.TypeReference => Ref((TypeReferenceHandle)h),
        HandleKind.TypeSpecification => md.GetTypeSpecification((TypeSpecificationHandle)h)
            .DecodeSignature(new SigProvider(this), null),
        _ => h.Kind.ToString(),
    };
}

sealed class SigProvider(TypeNames names) : ISignatureTypeProvider<string, object>
{
    public string GetPrimitiveType(PrimitiveTypeCode c) => c.ToString().ToLowerInvariant();
    public string GetTypeFromDefinition(MetadataReader r, TypeDefinitionHandle h, byte k) => names.Def(h);
    public string GetTypeFromReference(MetadataReader r, TypeReferenceHandle h, byte k) => names.Ref(h);
    public string GetTypeFromSpecification(MetadataReader r, object ctx, TypeSpecificationHandle h, byte k) =>
        r.GetTypeSpecification(h).DecodeSignature(this, ctx);
    public string GetSZArrayType(string e) => e + "[]";
    public string GetArrayType(string e, ArrayShape s) => e + "[" + new string(',', s.Rank - 1) + "]";
    public string GetByReferenceType(string e) => e + "&";
    public string GetPointerType(string e) => e + "*";
    public string GetPinnedType(string e) => e + " pinned";
    public string GetGenericInstantiation(string g, ImmutableArray<string> a) => g + "<" + string.Join(", ", a) + ">";
    public string GetGenericTypeParameter(object ctx, int i) => "!" + i;
    public string GetGenericMethodParameter(object ctx, int i) => "!!" + i;
    public string GetFunctionPointerType(MethodSignature<string> s) => "fnptr";
    public string GetModifiedType(string m, string u, bool req) => u;
    public string GetTypeFromSerializedName(string n) => n;
    public PrimitiveTypeCode GetUnderlyingEnumType(string t) => PrimitiveTypeCode.Int32;
    public bool IsSystemType(string t) => t == "System.Type";
}
