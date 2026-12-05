---
name: ksp-crash-diagnosis
description: Finding why KSP crashed or died: where the Unity crash folder, Player.log and minidump are, how to read multi-gigabyte logs safely, how to get the abort message out of a Mono/Boehm GC crash without WinDbg, and the 2026-12-02 memory exhaustion case. Use when KSP crashes, freezes on a scene change, shows the Unity crash dialog, or its logs grow huge.
---

## Where things are (2026-12-02)

- KSP here is the Steam install `/mnt/d/SteamLibrary/steamapps/common/Kerbal Space Program` (`KSP.log` there).
  Unity's full log: `/mnt/c/Users/alanl/AppData/LocalLow/Squad/Kerbal Space Program/Player.log` (+ `Player-prev.log`).
- On a crash, `UnityCrashHandler64.exe` (KSP folder) writes
  `C:/Users/alanl/AppData/Local/Temp/Squad/Kerbal Space Program/Crashes/Crash_<date>/`: `error.log` (exception code,
  memory/commit numbers, native stacks of every thread), `crash.dmp` (small minidump: thread stacks and modules,
  not the heap) and a copy of Player.log.
- Player.log ends with `Crash!!!` and the native stack dump; the lines just before `Crash!!!` show what the game
  was doing.
- Read-only: never write in the KSP folder; other mods belong to the ksp-workbench session: report, do not change.

## Huge logs

- Logs can be gigabytes: never `cat` them. Use `tail -c 200000`, and sample what fills them with
  `dd if=Player.log bs=1M skip=N count=M 2>/dev/null | grep -a ... | sort | uniq -c | sort -rn | head`.
- Count over the whole file with `LC_ALL=C grep -a -c PATTERN` (fast: ~7 s for 2.4 GB).

## Minidump without WinDbg

- No WinDbg is installed. Use a venv in the session scratchpad with `pip install minidump` (user approved, 2026-12-02).
  `MinidumpFile.parse(path)`; `m.exception` gives code/thread/address; modules give base addresses. The PEB
  parse error it prints ("not in process memory space") is harmless.
- A crash inside `mono-2.0-bdwgc.dll` with EXCEPTION_BREAKPOINT (0x80000003) is a Boehm GC `ABORT`. RVA = address -
  module base; read `KSP/MonoBleedingEdge/EmbedRuntime/mono-2.0-bdwgc.dll` from disk, map RVA to file offset with
  the PE section table, decode `lea r64,[rip+disp32]` (48/4C 8D, modrm&0xC7==05) in the ~0x120 bytes before it, and
  scan the crashed thread's stack for pointers into the DLL that point at C strings. Tested (2026-12-02):

```python
import struct, sys
from minidump.minidumpfile import MinidumpFile
dmp, dll_path = sys.argv[1], sys.argv[2]   # crash.dmp, .../mono-2.0-bdwgc.dll
m = MinidumpFile.parse(dmp)
rec = m.exception.exception_records[0]
addr, tid = rec.ExceptionRecord.ExceptionAddress, rec.ThreadId
mod = next(x for x in m.modules.modules if x.baseaddress <= addr < x.baseaddress + x.size)
print(hex(int(rec.ExceptionRecord.ExceptionCode_raw)), mod.name, "rva", hex(addr - mod.baseaddress))
pe = open(dll_path, "rb").read()
o = struct.unpack_from("<I", pe, 0x3C)[0]
nsec, opt = struct.unpack_from("<H", pe, o + 6)[0], struct.unpack_from("<H", pe, o + 20)[0]
secs = [struct.unpack_from("<8sIIII", pe, o + 24 + opt + 40 * i) for i in range(nsec)]
def off(rva):
    return next((rva - va + raw for _, vs, va, rs, raw in secs if va <= rva < va + max(vs, rs)), None)
def cstr(rva):
    f = off(rva)
    return pe[f:pe.index(b"\0", f)][:120] if f is not None else None
rva = addr - mod.baseaddress; f = off(rva)
for i in range(f - 0x120, f):
    if pe[i] in (0x48, 0x4C) and pe[i + 1] == 0x8D and pe[i + 2] & 0xC7 == 0x05:
        s = cstr(rva - (f - i) + 7 + struct.unpack_from("<i", pe, i + 3)[0])
        if s and s.isascii() and len(s) > 3: print("lea ->", s)
th = next(t for t in m.threads.threads if t.ThreadId == tid)
data = m.get_reader().read(th.Stack.StartOfMemoryRange, th.Stack.MemoryLocation.DataSize)
for i in range(0, len(data) - 7, 8):
    p = struct.unpack_from("<Q", data, i)[0]
    if mod.baseaddress <= p < mod.baseaddress + mod.size:
        s = cstr(p - mod.baseaddress)
        if s and len(s) > 3 and all(32 <= c < 127 or c in (9, 10) for c in s): print("stack ->", s)
```

## Checklist

1. Crash folder -> `error.log` exception code and memory/commit lines.
2. Player.log lines just before `Crash!!!`.
3. Minidump abort string (snippet above) when the crash is in mono/GC.
4. Sample what fills the log (`dd` + `uniq -c`), count the top offender with `grep -a -c`.
5. KSPSerialIO `perf` lines (ws_mb, private_mb, gc_heap_mb, gc0-2 per 10 s window) in KSP.log: memory trend.

## Case 2026-12-02 (UTC 23:57): crash on leaving flight

- Message "Unexpected mark stack overflow" from Boehm GC (what the crash dialog calls a stack overflow).
- Cause: memory exhaustion after a long session: mono heap 7.8 of 8.2 GB, process private 37.7 GB, system commit
  65.7/70.4 GB. KSPSerialIO `perf` showed the managed heap growing ~5 MB/s from 3.2 to 7.9 GB with almost no
  collections.
- Main garbage/log source: 3.4 million NullReferenceExceptions from `HabUtils.ModuleAdjustableLeg.FixedUpdate`
  (Player.log 2.4 GB), starting after `[HabUtils]: [ModuleAdjustableLeg]: Could not find ExtenderTransformName
  Leg003` / `LegBaseTransform003` / `LegFootTransform003` and an NRE in `SetupTransform`/`Start`. Parts with those
  transforms: StarshipExpansionProject `SEP_23_SHIP_BODY.cfg` and StationPartsExpansionRedux `sspx-adjusting-base-*`.
  Two different HabUtils.dll copies are installed (SEP `Plugin/HabUtils.dll` 38400 bytes, SSPXR
  `Plugins/HabUtils.dll` 45568 bytes).
- The crash fired when a thread exited (KSPSerialIO's cleanup was stopping its link threads) and the GC ran: the
  trigger, not the cause. Do not "fix" KSPSerialIO for it; report the mod problem to ksp-workbench.
