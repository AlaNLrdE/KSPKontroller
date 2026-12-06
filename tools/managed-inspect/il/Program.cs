// Prints what a managed method touches, without loading the assembly (System.Reflection.Metadata only).
// Usage: il <assembly.dll> Type.Method [Type.* ...]
// Only call/callvirt/newobj/ldfld/stfld/ldsfld/stsfld/ldstr/ldc.i4 are printed, operands resolved to Type::Member
// (IL_ALL=1: every instruction, float constants too).
// Type is the full name (Namespace.Type, Outer/Nested) or the simple name.
using System.Reflection;
using System.Reflection.Emit;
using System.Reflection.Metadata;
using System.Reflection.Metadata.Ecma335;
using System.Reflection.PortableExecutable;

if (args.Length < 2)
{
    Console.Error.WriteLine("usage: il <assembly.dll> Type.Method|Type.* [...]");
    return 2;
}

var one = new Dictionary<short, OpCode>();
var two = new Dictionary<short, OpCode>();
foreach (var f in typeof(OpCodes).GetFields(BindingFlags.Public | BindingFlags.Static))
{
    var op = (OpCode)f.GetValue(null);
    if (op.Size == 1) one[(short)(op.Value & 0xff)] = op; else two[(short)(op.Value & 0xff)] = op;
}
var shown = new HashSet<string> { "call", "callvirt", "newobj", "ldfld", "stfld", "ldsfld", "stsfld", "ldstr" };

// IL_ALL=1 prints every instruction (arithmetic and float constants too), for reading a formula.
var all = Environment.GetEnvironmentVariable("IL_ALL") == "1";
using var stream = File.OpenRead(args[0]);
using var pe = new PEReader(stream);
var md = pe.GetMetadataReader();
int status = 0;

string TypeName(EntityHandle h)
{
    switch (h.Kind)
    {
        case HandleKind.TypeDefinition:
        {
            var t = md.GetTypeDefinition((TypeDefinitionHandle)h);
            var n = md.GetString(t.Name);
            var outer = t.GetDeclaringType();
            if (!outer.IsNil) return TypeName(outer) + "/" + n;
            var ns = md.GetString(t.Namespace);
            return ns.Length > 0 ? ns + "." + n : n;
        }
        case HandleKind.TypeReference:
        {
            var t = md.GetTypeReference((TypeReferenceHandle)h);
            var n = md.GetString(t.Name);
            if (t.ResolutionScope.Kind == HandleKind.TypeReference) return TypeName((EntityHandle)t.ResolutionScope) + "/" + n;
            var ns = md.GetString(t.Namespace);
            return ns.Length > 0 ? ns + "." + n : n;
        }
        case HandleKind.TypeSpecification:
        {
            // Generic instantiation: show the generic type definition name.
            var r = md.GetBlobReader(md.GetTypeSpecification((TypeSpecificationHandle)h).Signature);
            if (r.ReadSignatureTypeCode() == SignatureTypeCode.GenericTypeInstance)
            {
                r.ReadSignatureTypeCode();
                return TypeName(r.ReadTypeHandle()) + "<>";
            }
            return "typespec";
        }
        default:
            return h.Kind.ToString();
    }
}

string Member(EntityHandle h)
{
    switch (h.Kind)
    {
        case HandleKind.MethodDefinition:
        {
            var m = md.GetMethodDefinition((MethodDefinitionHandle)h);
            return TypeName(m.GetDeclaringType()) + "::" + md.GetString(m.Name);
        }
        case HandleKind.FieldDefinition:
        {
            var f = md.GetFieldDefinition((FieldDefinitionHandle)h);
            return TypeName(f.GetDeclaringType()) + "::" + md.GetString(f.Name);
        }
        case HandleKind.MemberReference:
        {
            var m = md.GetMemberReference((MemberReferenceHandle)h);
            var parent = m.Parent.Kind == HandleKind.MethodDefinition ? Member(m.Parent) : TypeName(m.Parent);
            return parent + "::" + md.GetString(m.Name);
        }
        case HandleKind.MethodSpecification:
            return Member(md.GetMethodSpecification((MethodSpecificationHandle)h).Method) + "<>";
        default:
            return TypeName(h);
    }
}

foreach (var spec in args.Skip(1))
{
    var dot = spec.LastIndexOf('.');
    if (dot <= 0)
    {
        Console.Error.WriteLine("expected Type.Method: " + spec);
        status = 1;
        continue;
    }
    var typeWanted = spec[..dot];
    var methodWanted = spec[(dot + 1)..];
    var found = false;
    foreach (var th in md.TypeDefinitions)
    {
        var t = md.GetTypeDefinition(th);
        if (TypeName(th) != typeWanted && md.GetString(t.Name) != typeWanted) continue;
        foreach (var mh in t.GetMethods())
        {
            var m = md.GetMethodDefinition(mh);
            var name = md.GetString(m.Name);
            if (methodWanted != "*" && name != methodWanted) continue;
            found = true;
            Console.WriteLine("== " + TypeName(th) + "::" + name);
            if (m.RelativeVirtualAddress == 0)
            {
                Console.WriteLine("   (no body)");
                continue;
            }
            var il = pe.GetMethodBody(m.RelativeVirtualAddress).GetILReader();
            while (il.RemainingBytes > 0)
            {
                var offset = il.Offset;
                var b = il.ReadByte();
                var op = b == 0xFE ? two[(short)il.ReadByte()] : one[(short)b];
                string text = null;
                switch (op.OperandType)
                {
                    case OperandType.InlineNone: break;
                    case OperandType.ShortInlineBrTarget:
                    {
                        var d = il.ReadSByte();
                        if (all) text = "IL_" + (il.Offset + d).ToString("x4");
                        break;
                    }
                    case OperandType.ShortInlineVar:
                        il.ReadByte(); break;
                    case OperandType.ShortInlineI:
                    {
                        var v = il.ReadSByte();
                        if (op.Name == "ldc.i4.s") text = v.ToString();
                        break;
                    }
                    case OperandType.InlineVar: il.ReadUInt16(); break;
                    case OperandType.InlineI:
                    {
                        var v = il.ReadInt32();
                        if (op.Name == "ldc.i4") text = v.ToString();
                        break;
                    }
                    case OperandType.ShortInlineR:
                    {
                        var v = il.ReadSingle();
                        if (all) text = v.ToString("R", System.Globalization.CultureInfo.InvariantCulture);
                        break;
                    }
                    case OperandType.InlineR:
                    {
                        var v = il.ReadDouble();
                        if (all) text = v.ToString("R", System.Globalization.CultureInfo.InvariantCulture);
                        break;
                    }
                    case OperandType.InlineBrTarget:
                    {
                        var d = il.ReadInt32();
                        if (all) text = "IL_" + (il.Offset + d).ToString("x4");
                        break;
                    }
                    case OperandType.InlineSig:
                        il.ReadInt32(); break;
                    case OperandType.InlineI8:
                    {
                        var v = il.ReadInt64();  // ControlTypes masks (InputLockManager) are ldc.i8
                        if (all) text = v.ToString();
                        break;
                    }
                    case OperandType.InlineSwitch:
                    {
                        var n = il.ReadInt32();
                        var deltas = new int[n];
                        for (var i = 0; i < n; i++) deltas[i] = il.ReadInt32();
                        if (all)  // case i -> target (IL_ALL=1: needed to read enum-to-index tables)
                            text = string.Join(" ", deltas.Select((d, i) => i + ":IL_" + (il.Offset + d).ToString("x4")));
                        break;
                    }
                    case OperandType.InlineString:
                    {
                        var token = il.ReadInt32();
                        if (shown.Contains(op.Name))
                            text = "\"" + md.GetUserString(MetadataTokens.UserStringHandle(token & 0xFFFFFF)) + "\"";
                        break;
                    }
                    default: // InlineMethod, InlineField, InlineType, InlineTok
                    {
                        var token = il.ReadInt32();
                        if (shown.Contains(op.Name) || all) text = Member(MetadataTokens.EntityHandle(token));
                        break;
                    }
                }
                if (op.Name.StartsWith("ldc.i4.") && op.Name != "ldc.i4.s")
                    text = op.Name == "ldc.i4.m1" ? "-1" : op.Name[7..];
                if (text == null && all) text = "";
                if (text != null)
                    Console.WriteLine("   IL_" + offset.ToString("x4") + " " + (op.Name.StartsWith("ldc.i4") ? "ldc.i4" : op.Name) + " " + text);
            }
        }
    }
    if (!found)
    {
        Console.Error.WriteLine("not found: " + spec);
        status = 1;
    }
}
return status;
