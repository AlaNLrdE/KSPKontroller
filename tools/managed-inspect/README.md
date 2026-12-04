# managed-inspect

Two tiny .NET 8 console tools that read a managed (C#) assembly with System.Reflection.Metadata, without
loading it (no Unity/KSP references needed, no NuGet beyond the SDK).

- `members`: for each given type (full name `Ns.Type`, nested `Outer/Inner`, or simple name), prints fields with
  type, attributes and constant value, properties with get/set, and methods with signatures. `LIST` prints all
  type names. Compiler-generated names (`<...>`, `$`) are skipped.
- `il`: for `Type.Method` or `Type.*`, prints only the `call`/`callvirt`/`newobj`/`ldfld`/`stfld`/`ldsfld`/`stsfld`/
  `ldstr`/`ldc.i4` instructions, with operands resolved to `Type::Member`. Enough to see what a button or an
  engage path really calls. `IL_ALL=1` prints every instruction (arithmetic, branches, float constants) to read
  a formula, e.g. `PlanetariumCamera.LateUpdate`'s `camHdg * 57.29578 + Planetarium.InverseRotAngle`.

## Build (output under build/, ignored)

```
~/.dotnet/dotnet build -c Release -o build/managed-inspect/members tools/managed-inspect/members
~/.dotnet/dotnet build -c Release -o build/managed-inspect/il tools/managed-inspect/il
```

## Use

Copy the DLL into a scratch folder first; never write into the KSP install.

```
cp ".../GameData/MechJeb2/Plugins/MechJeb2.dll" "$SCRATCH/"
~/.dotnet/dotnet build/managed-inspect/members/members.dll "$SCRATCH/MechJeb2.dll" LIST
~/.dotnet/dotnet build/managed-inspect/members/members.dll "$SCRATCH/MechJeb2.dll" MechJebModuleTranslatron MechJebCore
~/.dotnet/dotnet build/managed-inspect/il/il.dll "$SCRATCH/MechJeb2.dll" 'MechJebModuleRendezvousAutopilotWindow.*'
```
