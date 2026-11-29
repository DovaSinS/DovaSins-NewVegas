// NvProbe.cpp: our own logger + controller for the real FalloutNV.exe (1.4.0.525).
// It runs inside the game (xNVSE loads it from Data\NVSE\Plugins) and takes orders on 127.0.0.1.
// Every game address and layout comes from the decompile (fnv_decomp, commit 91e1b6e8)
// and has "src:" on its line. No xNVSE code is used: only its two plugin entry points (see the end).
// Build, start, send: RealGame\Probe.ps1.

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <share.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned char U8;

#ifndef NVPROBE_DIR
#define NVPROBE_DIR "."
#endif

// ==== Output buffer and log file ====

struct Out { char* p; size_t n, cap; };

static void Put(Out& o, const char* fmt, ...)
{
    char tmp[4096];
    va_list a; va_start(a, fmt);
    int len = _vsnprintf_s(tmp, sizeof tmp, _TRUNCATE, fmt, a);
    va_end(a);
    if (len < 0) len = (int)strlen(tmp);
    if (o.n + len + 1 > o.cap)
    {
        o.cap = (o.n + len + 1) * 2 + 4096;
        o.p = (char*)realloc(o.p, o.cap);
    }
    memcpy(o.p + o.n, tmp, len + 1);
    o.n += len;
}

static void PutRaw(Out& o, const char* text, size_t len)
{
    if (o.n + len + 1 > o.cap)
    {
        o.cap = (o.n + len + 1) * 2 + 4096;
        o.p = (char*)realloc(o.p, o.cap);
    }
    memcpy(o.p + o.n, text, len);
    o.n += len;
    o.p[o.n] = 0;
}

// A game string on one line: quotes it, turns tabs and line ends into \t \n.
static void PutStr(Out& o, const char* s)
{
    PutRaw(o, "\"", 1);
    int i = 0, run = 0;
    for (; s[i] && i < 2000; i++)
    {
        const char* esc = s[i] == '\n' ? "\\n" : s[i] == '\r' ? "\\r" : s[i] == '\t' ? "\\t" : s[i] == '"' ? "\\\"" : 0;
        if (!esc) continue;
        PutRaw(o, s + run, i - run);   // plain text goes in whole runs, not one char at a time
        PutRaw(o, esc, 2);
        run = i + 1;
    }
    PutRaw(o, s + run, i - run);
    PutRaw(o, "\"", 1);
}

static FILE* g_log;
static DWORD g_mainThread;   // the game's main (window) thread, set when the window is hooked
static CRITICAL_SECTION g_logLock;
static char g_dir[MAX_PATH];

static void Log(const char* text)
{
    EnterCriticalSection(&g_logLock);
    if (g_log) { fputs(text, g_log); fflush(g_log); }
    LeaveCriticalSection(&g_logLock);
}

static void Logf(const char* fmt, ...)
{
    char tmp[2048];
    va_list a; va_start(a, fmt);
    _vsnprintf_s(tmp, sizeof tmp, _TRUNCATE, fmt, a);
    va_end(a);
    Log(tmp);
}

// ==== Console: run one line the way the game's own console does ====

// src: ConsoleManager::Idle menuconsole.cpp:454-457 (Script script; NotifySaveLoadGameOfFormChange; SetText; CompileScriptText)
static void RunConsole(Out& o, const char* text)
{
    U8* con = ((U8* (__cdecl*)(bool))0x0071b160)(true);                 // src: ConsoleManager::Instance 0x0071b160
    U8* oldHead = *(U8**)(con + 4);                                     // src: ConsoleManager::m_kOutputLines +0x4 (menuconsole_idle.h)
    U8* oldTail = *(U8**)(con + 8);

    char line[1024];
    strncpy_s(line, text, _TRUNCATE);
    for (char* c = line; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';   // src: menuconsole.cpp:451-453

    // Command replies only print while the console is open or "verbose messages" is on
    // (src: Interface_PrintLine 0x00703c00, processlists.cpp:3494; CombatController_GetShowVerboseMessages 0x005b6f70 reads DAT_011f158c).
    // So it is on just while our line runs, then put back.
    U8 oldVerbose = *(U8*)0x011f158c;
    *(U8*)0x011f158c = 1;
    __declspec(align(8)) U8 script[0x60];                               // src: sizeof(Script) == 0x54 (tesdatahandler_forms.h:99)
    ((void (__thiscall*)(void*))0x005aa0f0)(script);                    // src: Script::Script 0x005aa0f0
    ((void (__thiscall*)(void*))0x00484490)(script);                    // src: TESForm::NotifySaveLoadGameOfFormChange 0x00484490
    ((void (__thiscall*)(void*, const char*))0x005abe50)(script, line); // src: Script::SetText 0x005abe50
    // src: Script::CompileScriptText 0x005ac400; compiler = ConsoleManager::m_pScriptCompiler +0x0;
    //      1 = COMPILER_NAME_SYSTEM_WINDOW_COMPILER; last = the console's picked reference (none here)
    __try { ((void (__thiscall*)(void*, void*, int, void*))0x005ac400)(script, *(void**)con, 1, 0); }
    __finally { *(U8*)0x011f158c = oldVerbose; }
    ((void (__thiscall*)(void*))0x005aa1a0)(script);                    // src: Script::~Script 0x005aa1a0

    // What the command printed: the new items at the end of the console's line list, back to the old last item.
    // src: ConsoleText::Console_Print 0x0071d0a0 adds lines with AddTail and drops old ones with PopFront (history full).
    // List item = { next, prev, BSStringT{char*} }  src: Gamebryo NiTListItem (NiTListBase_..._Tile___.h has head, tail, count)
    U8* items[400]; int n = 0;
    U8* head = *(U8**)(con + 4);
    U8* tail = *(U8**)(con + 8);
    if (tail != oldTail)
        for (U8* it = tail; it && it != oldTail && n < 400; it = *(U8**)(it + 4)) items[n++] = it;
    for (int i = n - 1; i >= 0; i--)
    {
        const char* s = *(const char**)(items[i] + 8);
        if (s) Put(o, "%s\n", s);
    }
    if (!n) Put(o, "(no console output; lines %d, list count %u, head %p->%p, tail %p->%p)\n", *(int*)(con + 0x24), *(unsigned*)(con + 0xC), oldHead, head, oldTail, tail);
}

// forcesave <name>: save even where the game refuses (the wake-up bed scene: player under AI control).
// src: BGSSaveLoadManager::SaveGame_008503b0 (bgssaveloadmanager.cpp:912) has one gate, BGSSaveLoadManager::CanSave
// 0x00850fe0 (243 bytes, fnv-index). For this one save its first bytes become "mov al,1 ; ret n", n = its own return
// size, read from its last 3 bytes (ret n = C2 n 00; it takes one bool, so n should be 4). Anything else: refuse.
static void ForceSave(Out& o, const char* name)
{
    if (!*name) { Put(o, "forcesave <name>\n"); return; }
    U8* fn = (U8*)0x00850fe0;
    const U8* end = fn + 243 - 3;
    if (end[0] != 0xC2 || end[2] != 0x00 || end[1] != 4)
    {
        Put(o, "forcesave refused: CanSave does not end in ret 4 (bytes %02X %02X %02X)\n", end[0], end[1], end[2]);
        return;
    }
    U8 patch[5] = { 0xB0, 0x01, 0xC2, 0x04, 0x00 };   // mov al,1 ; ret 4
    U8 old[5]; memcpy(old, fn, 5);
    DWORD prot;
    VirtualProtect(fn, 5, PAGE_EXECUTE_READWRITE, &prot);
    memcpy(fn, patch, 5);
    FlushInstructionCache(GetCurrentProcess(), fn, 5);
    char line[600]; sprintf_s(line, "save %s", name);
    __try { RunConsole(o, line); }
    __finally
    {
        memcpy(fn, old, 5);
        FlushInstructionCache(GetCurrentProcess(), fn, 5);
        VirtualProtect(fn, 5, prot, &prot);
    }
    Put(o, "forced save '%s' (CanSave gate off for this save only)\n", name);
}

// ==== Menus: every tile of an open menu with every value it has ====

// src: Tile_TraitToText 0x00a01a70 (walks the game's trait name map)
static const char* TraitName(unsigned id)
{
    static unsigned ids[1024]; static const char* names[1024];
    unsigned slot = id & 1023;
    if (ids[slot] != id || !names[slot])
    {
        ids[slot] = id;
        names[slot] = ((const char* (__cdecl*)(unsigned))0x00a01a70)(id);
    }
    return names[slot];
}

// Tile layout  src: tilemenu_private.h (class Tile, 56 bytes): +0x4 child list {head, tail, count},
//   +0x10 BSSimpleArray<Value*> {vtable, buffer +0x14, size +0x18}, +0x20 name, +0x28 parent
// Value layout  src: Tile_GetValue 0x00a00f30 (key = id, parent, float, string, action), Tile_GetString 0x00a011f0 (+0xC)
static void DumpTile(Out& o, const U8* t, char* path, size_t pathLen, int depth)
{
    if (!t || depth > 48) return;
    const char* name = *(const char**)(t + 0x20);
    size_t add = _snprintf_s(path + pathLen, 1024 - pathLen, _TRUNCATE, depth ? "/%s" : "%s", name ? name : "?");
    if ((int)add < 0) add = 0;

    void** vt = *(void***)t;
    const char* type = ((const char* (__thiscall*)(const void*))vt[4])(t);   // src: Tile virtual 4 = GetTypeStr (tilemenu_private.h)
    Put(o, "%s\t%s", path, type ? type : "?");

    U8** vals = *(U8***)(t + 0x14);
    unsigned count = *(unsigned*)(t + 0x18);
    for (unsigned i = 0; vals && i < count && i < 2000; i++)
    {
        const U8* v = vals[i];
        if (!v) continue;
        unsigned id = *(unsigned*)v;
        const char* tn = TraitName(id);
        if (tn) Put(o, "\t%s=", tn); else Put(o, "\t#%x=", id);
        Put(o, "%.7g", *(float*)(v + 8));
        const char* s = *(const char**)(v + 0xC);
        if (s) { Put(o, ","); PutStr(o, s); }
    }
    Put(o, "\n");

    for (U8* it = *(U8**)(t + 4); it; it = *(U8**)it)
        DumpTile(o, *(U8**)(it + 8), path, pathLen + add, depth + 1);
    path[pathLen] = 0;
}

static bool MenuVisible(int id)
{
    return id >= 1001 && id <= 1084 && *(bool*)(0x011f308f + id);   // src: Menu_IsMenuVisible 0x007027b0 (DAT_011f308f[id])
}

// ids: space separated menu numbers; empty = every visible menu.
static void DumpMenus(Out& o, const char* ids)
{
    EnterCriticalSection((LPCRITICAL_SECTION)0x011f3330);            // src: AutoTileLock_AutoTileLock 0x00a044f0
    __try {   // a fault below must still let go of the game's tile lock
    for (int id = 1001; id <= 1084; id++)
    {
        if (*ids)
        {
            bool wanted = false;
            for (const char* c = ids; *c; ) { char* e; long v = strtol(c, &e, 10); if (e == c) break; if (v == id) wanted = true; c = e; }
            if (!wanted) continue;
        }
        if (!MenuVisible(id)) continue;
        const U8* tile = ((const U8* (__cdecl*)(int))0x00a09030)(id); // src: Tile_GetMenuByClass 0x00a09030
        if (!tile) continue;
        Put(o, "## menu %d\n", id);
        char path[1024]; path[0] = 0;
        DumpTile(o, tile, path, 0, 0);
    }
    } __finally { LeaveCriticalSection((LPCRITICAL_SECTION)0x011f3330); }
}

// ==== Player: the look the face menu edits ====

static unsigned FormId(const U8* form) { return form ? *(unsigned*)(form + 0xC) : 0; }   // src: TESForm::iFormID +0xC (include/TESForm.h)

static void PlayerLook(Out& o, const char*)
{
    // src: the player's NPC record is form 7 (TESNPC::UpdateActorBaseData 0x00603be0 tests GetFormID() == 7)
    U8* npc = ((U8* (__cdecl*)(unsigned))0x004839c0)(7);                // src: TESForm_GetFormByNumericID 0x004839c0
    if (!npc) { Put(o, "player: no NPC record yet\n"); return; }
    const U8* race = ((const U8* (__thiscall*)(void*))0x004ac110)(npc); // src: TESNPC_GetRace 0x004ac110
    int sex = ((int (__thiscall*)(void*))0x005f0cc0)(npc);              // src: TESActorBase::GetSex 0x005f0cc0 (0 male, 1 female)
    // src: TESNPC m_pHair +0x1b8 (include/TESNPC.h, before m_fHairLength), GetHairLength 0x00602130 (+0x1bc),
    //      SetEyes 0x00603200 (+0x1c0), TESNPC_SetHairColor 0x007b3720 (+0x1d8)
    Put(o, "player\trace=%08X\tsex=%d\thair=%08X\thairLength=%.7g\teyes=%08X\thairColor=%08X",
        FormId(race), sex, FormId(*(U8**)(npc + 0x1b8)), *(float*)(npc + 0x1bc), FormId(*(U8**)(npc + 0x1c0)), *(unsigned*)(npc + 0x1d8));
    // src: DAT_011dea3c = the player reference (actor.cpp:43765); TESObjectREFR: PlacedObjectInfo +0x20 =
    //      {base, Angle +0x24, Location +0x30} (include/PlacedObjectInfo.h), m_pOwningCell +0x40 (include/TESObjectREFR.h)
    const U8* ref = *(const U8**)0x011dea3c;
    if (ref)
    {
        const float* f = (const float*)(ref + 0x24);
        Put(o, "\tcell=%08X\tpos=%.1f,%.1f,%.1f\tangle=%.4f,%.4f,%.4f", FormId(*(const U8**)(ref + 0x40)), f[3], f[4], f[5], f[0], f[1], f[2]);
    }
    Put(o, "\n");
}

// ==== NPCs: every high-process actor (the ones near the player) with package, sitting state, place ====

// src: ProcessLists at 0x011e0e80 (include/ProcessLists.h); MobileObjectProcessArray at +0x04 = NiTPrimitiveArray
//      {vtable, data +0x4, max +0x8 (u16), size +0xA (u16), ...} then m_auiProcessHeadIndices[4] +0x10, tails +0x20
//      (include/MobileObjectProcessArray.h). Level 0 = high process.
// src: MobileObject::GetCurrentPackage 0x009344a0 (process at actor +0x68); TESPackage type byte +0x20 (include/TESPackage.h);
//      TESObjectREFR::GetFullName 0x0055d480; MiddleHighProcess::GetSitSleepState 0x008d8b20 (BaseProcess virtual,
//      called only when the process's own method table points there: middle-high and high processes).
// A middle-high or high process: its method table holds MiddleHighProcess::GetSitSleepState 0x008d8b20. The scan stops
// at the table's end, the first slot that does not point into the game's code (0x00401000-0x00fff000).
static bool IsMiddleHigh(U8* proc)
{
    void** vt = *(void***)proc;
    for (int k = 0; k < 1024; k++)
    {
        unsigned p = (unsigned)(size_t)vt[k];
        if (p < 0x00401000 || p >= 0x00fff000) return false;
        if (p == 0x008d8b20) return true;
    }
    return false;
}

static void Npcs(Out& o, const char*)
{
    U8* arr = (U8*)0x011e0e80 + 4;
    U8** data = *(U8***)(arr + 4);
    unsigned size = *(unsigned short*)(arr + 0xA);
    unsigned head = *(unsigned*)(arr + 0x10), tail = *(unsigned*)(arr + 0x20);
    const U8* player = *(const U8**)0x011dea3c;
    int n = 0;
    for (unsigned i = head; data && i < tail && i < size && i < 2000; i++)
    {
        U8* a = data[i];
        if (!a || a == player) continue;
        // src: TESFullName_GetFullName 0x00482720 (tesfullname.cpp:50): the game's own cast of the base form to its
        //      TESFullName, the display name. (TESForm::GetName, vtable +0x130, is the editor ID: empty at run time.)
        U8* base = *(U8**)(a + 0x20);
        const char* name = base ? ((const char* (__cdecl*)(void*))0x00482720)(base) : 0;
        const float* f = (const float*)(a + 0x24);
        Put(o, "npc\tref=%08X\tbase=%08X\tname=", FormId(a), FormId(*(U8**)(a + 0x20)));
        PutStr(o, name ? name : "");
        Put(o, "\tcell=%08X\tpos=%.0f,%.0f,%.0f\tangle=%.2f", FormId(*(U8**)(a + 0x40)), f[3], f[4], f[5], f[2]);
        U8* pkg = ((U8* (__thiscall*)(void*))0x009344a0)(a);
        if (pkg) Put(o, "\tpackage=%08X\ttype=%u", FormId(pkg), *(U8*)(pkg + 0x20));
        U8* proc = *(U8**)(a + 0x68);
        if (proc && IsMiddleHigh(proc)) Put(o, "\tsit=%d", ((int (__thiscall*)(void*))0x008d8b20)(proc));
        Put(o, "\n");
        n++;
    }
    if (!n) Put(o, "npcs: none in high process (head %u tail %u size %u)\n", head, tail, size);
}

// ==== Scripts: which script ran, on which object, called from where ====

// src: Script::Run 0x005ac1e0 (tesscript.cpp:666), thiscall (ecx = Script*, ownerObject, ownerVars, container, partial):
//      every script run goes through it. Its first 6 bytes are push ebp / mov ebp,esp / sub esp,8 (measured:
//      55 8B EC 83 EC 08); they become a jump to our stub, which logs and then runs those 3 instructions itself.
//      Each (script, caller) pair is logged once, the first time; `scripts` lists all pairs with run counts.
//      caller = the return address: look it up in tools\reference\fnv-index.tsv to name the calling function.
// key = the Script, or for a temporary script (form ID 0: dialogue / stage result scripts, a new object each run) its
// owner, so its repeat runs count up instead of each writing a line.
struct ScriptSeen { U8* key; U8* script; unsigned caller; U8* owner; unsigned count; };
static ScriptSeen g_seen[4096];
static int g_seenCount;
static CRITICAL_SECTION g_seenLock;

static void __cdecl LogScriptRun(U8* script, U8* owner, unsigned caller)
{
    U8* key = FormId(script) ? script : (U8*)((size_t)owner | 1);
    EnterCriticalSection(&g_seenLock);
    unsigned h = (((unsigned)(size_t)key >> 4) ^ caller * 2654435761u) & 4095;
    for (int k = 0; k < 4096; k++, h = (h + 1) & 4095)
    {
        ScriptSeen& s = g_seen[h];
        if (s.key == key && s.caller == caller) { s.count++; break; }
        if (!s.key)
        {
            if (g_seenCount >= 4000)
            {
                static bool told;
                if (!told) { told = true; Logf("# script list full (4000 pairs): new scripts are no longer logged\n"); }
                break;
            }
            s.key = key; s.script = script; s.caller = caller; s.owner = owner; s.count = 1; g_seenCount++;
            Logf("# script t=%lu script=%08X owner=%08X caller=%08X\n", GetTickCount(), FormId(script), FormId(owner), caller);
            break;
        }
    }
    LeaveCriticalSection(&g_seenLock);
}

static const unsigned SCRIPT_RUN = 0x005ac1e0;
__declspec(naked) static void ScriptRunStub()
{
    __asm
    {
        pushad
        push dword ptr [esp + 32]   // caller (return address)
        push dword ptr [esp + 40]   // ownerObject (first argument)
        push ecx                    // the Script
        call LogScriptRun
        add esp, 12
        popad
        push ebp                    // the 3 instructions our jump replaced
        mov ebp, esp
        sub esp, 8
        push 0x005ac1e6             // back into Script::Run after them
        ret
    }
}

static void HookScriptRun()
{
    U8* fn = (U8*)SCRIPT_RUN;
    static const U8 expect[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08 };
    if (memcmp(fn, expect, 6)) { Logf("# script hook NOT set: Script::Run starts with other bytes\n"); return; }
    DWORD prot;
    VirtualProtect(fn, 6, PAGE_EXECUTE_READWRITE, &prot);
    fn[0] = 0xE9;
    *(int*)(fn + 1) = (int)((U8*)ScriptRunStub - (fn + 5));
    fn[5] = 0x90;
    VirtualProtect(fn, 6, prot, &prot);
    FlushInstructionCache(GetCurrentProcess(), fn, 6);
    Logf("# script hook set on Script::Run 0x005ac1e0\n");
}

// ---- Each command inside a script ----
// src: ScriptRunner::ParseBlock (tesscriptrunmanager.cpp:391) runs each command through its entry's m_pfnExecute; the
//      entry comes from GetFunctionByOpcode 0x005b1120 (tesscriptcompiler.cpp:28), opcodes 0x100-0x1CC and 0x1000-0x127F.
//      We ask that same function for each entry, because xNVSE moves the script-function table (measured: the running
//      code adds 0x0184CBA0, the decompile's g_scriptCommands is 0x01190910); an earlier hard-coded address was wrong,
//      broke real entries and crashed the game. Entry = ScriptFunctionInfo, 0x28 bytes: name +0x0, m_eOutputType (the
//      opcode) +0x8, m_pfnExecute +0x18 (include/ScriptFunctionInfo.h); an entry whose +0x8 is not its opcode is skipped.
//      Each m_pfnExecute is pointed at a 10-byte stub (push index; jmp CmdStub) that logs, then goes on to the real one.
//      Set on the first input-timer tick (the game's main thread, after xNVSE's start-up). xNVSE's own commands
//      (0x1400 and up) are not covered. Each (script, line offset) is logged once: `# cmd t= script= ref= at= name`.
//      Execute args (cdecl): params, data, thisObj, container, script, locals, &result, &offset.
static const int CMD_COUNT = 0xCD + 0x280;
static void* g_cmdOrig[CMD_COUNT];
static void** g_cmdSlot[CMD_COUNT];   // where each hooked m_pfnExecute lives, for `unhook`
static const char* g_cmdName[CMD_COUNT];
struct CmdSeen { U8* script; unsigned at; unsigned count; short cmd; };   // script = the key: the Script, or a temporary one's object | 1
static CmdSeen g_cmdSeen[65536];
static int g_cmdSeenCount;

static void __cdecl LogCmd(unsigned* frame)
{
    unsigned i = frame[0];
    U8* thisObj = (U8*)(size_t)frame[4];
    U8* script = (U8*)(size_t)frame[6];
    unsigned at = frame[9] ? *(unsigned*)(size_t)frame[9] : 0;
    if (!script) return;
    U8* key = FormId(script) ? script : (U8*)((size_t)thisObj | 1);   // temporary scripts (form ID 0): by their object, as in LogScriptRun
    EnterCriticalSection(&g_seenLock);
    unsigned h = (((unsigned)(size_t)key >> 4) * 2654435761u ^ at * 40503u) & 65535;
    for (int k = 0; k < 65536; k++, h = (h + 1) & 65535)
    {
        CmdSeen& s = g_cmdSeen[h];
        if (s.script == key && s.at == at && s.cmd == (short)i) { s.count++; break; }
        if (!s.script)
        {
            if (g_cmdSeenCount > 60000)   // table nearly full: stop adding, and say so once
            {
                static bool told;
                if (!told) { told = true; Logf("# command list full (60000 lines): new command lines are no longer logged\n"); }
                break;
            }
            s.script = key; s.at = at; s.cmd = (short)i; s.count = 1; g_cmdSeenCount++;
            Logf("# cmd t=%lu script=%08X ref=%08X at=%u %s\n", GetTickCount(), FormId(script), FormId(thisObj), at, g_cmdName[i] ? g_cmdName[i] : "?");
            break;
        }
    }
    LeaveCriticalSection(&g_seenLock);
}

__declspec(naked) static void CmdStub()
{
    __asm
    {
        pushad
        lea eax, [esp + 32]          // frame: index, return address, the 8 arguments
        push eax
        call LogCmd
        add esp, 4
        popad
        push eax                     // swap the index on the stack for the real function, then "return" into it
        mov eax, [esp + 4]
        mov eax, [g_cmdOrig + eax * 4]
        mov [esp + 4], eax
        pop eax
        ret
    }
}

static void HookCommands()
{
    U8* stubs = (U8*)VirtualAlloc(0, CMD_COUNT * 10, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!stubs) return;
    int n = 0, skipped = 0;
    for (int i = 0; i < CMD_COUNT; i++)
    {
        unsigned op = i < 0xCD ? 0x100 + i : 0x1000 + (i - 0xCD);
        U8* entry = ((U8* (__cdecl*)(unsigned))0x005b1120)(op);
        if (!entry || *(unsigned*)(entry + 8) != op) { skipped++; continue; }
        void** exec = (void**)(entry + 0x18);
        if (!*exec) continue;
        g_cmdOrig[i] = *exec;
        g_cmdSlot[i] = exec;
        g_cmdName[i] = *(const char**)entry;
        U8* s = stubs + i * 10;
        s[0] = 0x68; *(int*)(s + 1) = i;                                     // push i
        s[5] = 0xE9; *(int*)(s + 6) = (int)((U8*)CmdStub - (s + 10));        // jmp CmdStub
        DWORD prot;
        VirtualProtect(exec, 4, PAGE_READWRITE, &prot);
        *exec = s;
        VirtualProtect(exec, 4, prot, &prot);
        n++;
    }
    FlushInstructionCache(GetCurrentProcess(), stubs, CMD_COUNT * 10);
    Logf("# command hook set on %d commands (%d entries skipped: opcode did not match)\n", n, skipped);
}

// ---- Which animation starts, on what ----
// src: NiControllerSequence::StartSequence 0x00a34f20 (nicontrollersequence.cpp:1164) starts every animation sequence.
//      Its first 7 bytes are push esi / mov esi,ecx / cmp dword [esi+0x44],0 (measured: 56 8B F1 83 7E 44 00); +0x44 =
//      m_eAnimationState, 0 = not playing (it only starts then). Layout (include/NiControllerSequence.h, NiObject = 8 bytes):
//      m_kName +0x08, m_pkOwnerManager +0x40; NiTimeController::m_pkTarget +0x2C; NiObjectNET::m_kName +0x08.
//      Logged: `# anim t= target=<node name> seq=<sequence name>`.
// Which actor owns a controller manager. src: an actor's Animation = MiddleHighProcess::pCurrentAnimation +0x1C0
//      (include/MiddleHighProcess.h:150; process at actor +0x68, only middle-high/high processes, checked as in Npcs);
//      Animation::GetControllerManager 0x00496940; the player's two (third / first person): PlayerCharacter::GetAnimation(bool)
//      0x00950a60. Doors and activators keep theirs elsewhere (ExtraDataList_GetAnimation 0x00418220): they log as owner none.
static U8* AnimOwner(U8* mgr, int* firstPerson)
{
    typedef U8* (__thiscall* GetMgr)(void*);
    U8* player = *(U8**)0x011dea3c;
    for (int fp = 0; player && fp < 2; fp++)
    {
        U8* anim = ((U8* (__thiscall*)(void*, bool))0x00950a60)(player, fp != 0);
        if (anim && ((GetMgr)0x00496940)(anim) == mgr) { *firstPerson = fp; return player; }
    }
    U8* arr = (U8*)0x011e0e80 + 4;
    U8** data = *(U8***)(arr + 4);
    unsigned size = *(unsigned short*)(arr + 0xA), head = *(unsigned*)(arr + 0x10), tail = *(unsigned*)(arr + 0x20);
    for (unsigned i = head; data && i < tail && i < size && i < 2000; i++)
    {
        U8* a = data[i];
        U8* proc = a ? *(U8**)(a + 0x68) : 0;
        if (!proc) continue;
        U8* anim = IsMiddleHigh(proc) ? *(U8**)(proc + 0x1C0) : 0;
        if (anim && ((GetMgr)0x00496940)(anim) == mgr) { *firstPerson = 0; return a; }
    }
    return 0;
}

static void __cdecl LogAnim(U8* seq)
{
    if (*(unsigned*)(seq + 0x44)) return;   // already playing: StartSequence does nothing
    const char* name = *(const char**)(seq + 0x08);
    U8* mgr = *(U8**)(seq + 0x40);
    // The same sequence on the same manager (a looping idle) logs at most once per 10 s; the next line says how many were skipped.
    static struct { U8* mgr; const char* name; DWORD t; unsigned skipped; } recent[512];
    DWORD now = GetTickCount();
    unsigned h = (((unsigned)(size_t)mgr >> 4) ^ ((unsigned)(size_t)name >> 2)) & 511;
    unsigned skipped = 0;
    if (recent[h].mgr == mgr && recent[h].name == name)
    {
        if (now - recent[h].t < 10000) { recent[h].skipped++; return; }
        skipped = recent[h].skipped;
    }
    recent[h].mgr = mgr; recent[h].name = name; recent[h].t = now; recent[h].skipped = 0;
    // Finding the owner walks the actor lists: only on the game's main thread, where the game itself changes them.
    U8* owner = 0; int fp = 0;
    bool main = GetCurrentThreadId() == g_mainThread;
    if (main) __try { owner = mgr ? AnimOwner(mgr, &fp) : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { owner = 0; }
    const char* oname = "";
    __try { if (owner) oname = ((const char* (__cdecl*)(void*))0x00482720)(*(U8**)(owner + 0x20)); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    char more[64] = "";
    if (skipped) sprintf_s(more, " (started %u more times since the last line)", skipped);
    Logf("# anim t=%lu owner=%08X%s%s name=\"%s\" seq=%s%s\n", now, FormId(owner), fp ? " (1st person)" : "", main ? "" : " (other thread: owner not looked up)",
         oname ? oname : "", name ? name : "?", more);
}

__declspec(naked) static void AnimStub()
{
    __asm
    {
        pushad
        push ecx
        call LogAnim
        add esp, 4
        popad
        push esi                         // the 3 instructions our jump replaced
        mov esi, ecx
        cmp dword ptr [esi + 0x44], 0
        push 0x00a34f27                  // back into StartSequence after them (push/ret keep the flags)
        ret
    }
}

static void HookAnims()
{
    U8* fn = (U8*)0x00a34f20;
    static const U8 expect[7] = { 0x56, 0x8B, 0xF1, 0x83, 0x7E, 0x44, 0x00 };
    if (memcmp(fn, expect, 7)) { Logf("# anim hook NOT set: StartSequence starts with other bytes\n"); return; }
    DWORD prot;
    VirtualProtect(fn, 7, PAGE_EXECUTE_READWRITE, &prot);
    fn[0] = 0xE9;
    *(int*)(fn + 1) = (int)((U8*)AnimStub - (fn + 5));
    fn[5] = 0x90; fn[6] = 0x90;
    VirtualProtect(fn, 7, prot, &prot);
    FlushInstructionCache(GetCurrentProcess(), fn, 7);
    Logf("# anim hook set on NiControllerSequence::StartSequence 0x00a34f20\n");
}

// unhook: put back every spot the logs patched, as the game had it (only where our hook is still there). The stub
// memory is kept: a call already inside a stub still finishes. The logs stop; restart the game to hook again.
static void PutBack(U8* fn, const U8* bytes, int n, Out& o, const char* what)
{
    if (fn[0] != 0xE9) { Put(o, "%s: not hooked\n", what); return; }
    DWORD prot;
    VirtualProtect(fn, n, PAGE_EXECUTE_READWRITE, &prot);
    memcpy(fn, bytes, n);
    VirtualProtect(fn, n, prot, &prot);
    FlushInstructionCache(GetCurrentProcess(), fn, n);
    Put(o, "%s: put back\n", what);
}

static void Unhook(Out& o, const char*)
{
    static const U8 run[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08 };          // Script::Run, as measured
    static const U8 start[7] = { 0x56, 0x8B, 0xF1, 0x83, 0x7E, 0x44, 0x00 };   // StartSequence, as measured
    PutBack((U8*)SCRIPT_RUN, run, 6, o, "Script::Run 0x005ac1e0");
    PutBack((U8*)0x00a34f20, start, 7, o, "NiControllerSequence::StartSequence 0x00a34f20");
    int n = 0;
    for (int i = 0; i < CMD_COUNT; i++)
    {
        void** slot = g_cmdSlot[i];
        if (!slot || !g_cmdOrig[i]) continue;
        U8* stub = (U8*)*slot;
        if (stub[0] != 0x68 || *(int*)(stub + 1) != i) continue;   // not our stub any more: leave it
        DWORD prot;
        VirtualProtect(slot, 4, PAGE_READWRITE, &prot);
        *slot = g_cmdOrig[i];
        VirtualProtect(slot, 4, prot, &prot);
        g_cmdSlot[i] = 0;
        n++;
    }
    Put(o, "commands: %d put back\n", n);
    Logf("# unhook: logs stopped\n");
}

// scripts: every (script, owner, caller) seen so far with how often it ran
static void Scripts(Out& o, const char*)
{
    EnterCriticalSection(&g_seenLock);
    for (int k = 0; k < 4096; k++)
        if (g_seen[k].key)
            Put(o, "script=%08X\towner=%08X\tcaller=%08X\truns=%u\n", FormId(g_seen[k].script), FormId(g_seen[k].owner), g_seen[k].caller, g_seen[k].count);
    LeaveCriticalSection(&g_seenLock);
    Put(o, "%d pairs\n", g_seenCount);
}

// ==== Keys: hold a keyboard key down the way the game reads it (DirectInput scan codes) ====

// src: InputPoller::Controls_UpdateValues 0x00a23010: each frame the game calls, on its keyboard device (+0x2C),
//      Acquire, Poll, GetDeviceState(256, +0x18F8). We give that one device object our own copy of its method
//      table, so our held keys are added to what the real keyboard reports. Works with the window not in front.
//      The mouse is the same: device +0x30, GetDeviceState(20, +0x1B24) = x, y, wheel moves then 8 buttons.
//      So neither the real keyboard nor the real mouse has to be on the game.
static U8 g_keys[256];
static U8 g_buttons[8];
static long g_mouseMove[3];   // x, y, wheel still to hand to the game on its next read

// src: doc https://learn.microsoft.com/en-us/previous-versions/windows/desktop/ee417816(v=vs.85) IDirectInputDevice8 has 32 methods
//      (not confirmed in the game code); Acquire = 7, GetDeviceState = 9 (PollingDevice, blk_00a20000_od.cpp:5126)
struct DeviceHook { void** real; void* ours[32]; };
static DeviceHook g_kb, g_ms;

static long RealState(DeviceHook& d, void* self, unsigned size, void* data)
{
    long r = ((long (__stdcall*)(void*, unsigned, void*))d.real[9])(self, size, data);
    if (r < 0) memset(data, 0, size);
    return r;
}

// Free input (default while the probe is armed): the game never really takes the keyboard or mouse, so the user's
// own mouse and Alt+Tab stay free. The game asks for them as exclusive (src: Controls_Controls 0x00a22660,
// SetCooperativeLevel 0x15 keyboard / 5 mouse = exclusive + foreground). Our own keys and moves still reach it.
// Modes: auto (default) = free until the user clicks inside the game, free again when the game loses focus;
// free = always; game = the game's own behaviour. g_free is the state in force now.
static int g_mode;          // 0 auto, 1 free, 2 game
static bool g_took;         // auto: the user clicked into the game
static bool g_free = true;
static void SetFree() { g_free = g_mode == 1 || (g_mode == 0 && !g_took); }

static long __stdcall KbAcquire(void* self) { if (g_free) return 0; long r = ((long (__stdcall*)(void*))g_kb.real[7])(self); return r < 0 ? 0 : r; }
static long __stdcall MsAcquire(void* self) { if (g_free) return 0; long r = ((long (__stdcall*)(void*))g_ms.real[7])(self); return r < 0 ? 0 : r; }

static long __stdcall KbState(void* self, unsigned size, void* data)
{
    RealState(g_kb, self, size, data);
    if (size == 256)
        for (int i = 0; i < 256; i++) if (g_keys[i]) ((U8*)data)[i] |= 0x80;
    return 0;
}

static long __stdcall MsState(void* self, unsigned size, void* data)
{
    RealState(g_ms, self, size, data);
    if (size == 20)
    {
        long* move = (long*)data;
        for (int i = 0; i < 3; i++) { move[i] += g_mouseMove[i]; g_mouseMove[i] = 0; }
        for (int i = 0; i < 8; i++) if (g_buttons[i]) ((U8*)data)[12 + i] |= 0x80;
    }
    return 0;
}

// Checked again every second: the game can make a new device object (src: MouseInputStandIn::RecreateDevice, startmenu.cpp:2640).
static bool HookDevice(DeviceHook& d, int offset, void* acquire, void* state)
{
    U8* input = ((U8* (__cdecl*)())0x007fdf30)();   // src: Controls_GetInstance 0x007fdf30
    void*** device = input ? *(void****)(input + offset) : 0;
    if (!device) return false;
    if (*device != d.ours)
    {
        d.real = *device;
        memcpy(d.ours, d.real, sizeof d.ours);
        d.ours[7] = acquire;
        d.ours[9] = state;
        *device = d.ours;
    }
    if (g_free) ((long (__stdcall*)(void*))d.real[8])(device);   // Unacquire (method 8, same doc as above)
    return true;
}

static bool HookKeyboard() { return HookDevice(g_kb, 0x2C, KbAcquire, KbState); }
static bool HookMouse() { return HookDevice(g_ms, 0x30, MsAcquire, MsState); }

static HWND g_wnd;
static const UINT_PTR KEY_TIMER = 0x4E560000;   // + scan code: releases a tapped key
static const UINT_PTR INPUT_TIMER = 0x4E564E57; // every second: keep our device hooks on (and the devices let go when free)

// input auto | input free | input game
static void Input(Out& o, const char* arg)
{
    if (!_stricmp(arg, "auto")) g_mode = 0, g_took = false;
    else if (!_stricmp(arg, "free")) g_mode = 1;
    else if (!_stricmp(arg, "game")) g_mode = 2;
    SetFree();
    HookKeyboard(); HookMouse();
    Put(o, "input %s, now %s\n", g_mode == 0 ? "auto" : g_mode == 1 ? "free" : "game",
        g_free ? "free (the game does not take the real mouse and keyboard)" : "taken (the game has the real mouse and keyboard while in front)");
}

// key down <code> | key up <code> | key tap <code> [ms] | key clear      (code: DirectInput scan code, e.g. 0x1C Enter, 0x39 Space, 0x11 W)
static void Key(Out& o, const char* arg)
{
    if (!HookKeyboard()) { Put(o, "no keyboard device yet\n"); return; }
    char verb[16] = ""; unsigned code = 0; unsigned ms = 100;
    if (sscanf_s(arg, "%15s %i %u", verb, (unsigned)sizeof verb, &code, &ms) < 3) ms = 0;
    code &= 255;
    if (!_stricmp(verb, "clear")) memset(g_keys, 0, sizeof g_keys);
    else if (!_stricmp(verb, "up")) g_keys[code] = 0;
    else if (!_stricmp(verb, "down")) { g_keys[code] = 1; SetTimer(g_wnd, KEY_TIMER + code, ms ? ms : 10000, 0); }   // let go by itself after 10 s (or ms)
    else if (!_stricmp(verb, "tap") && !ms) { g_keys[code] = 1; SetTimer(g_wnd, KEY_TIMER + code, 100, 0); }
    else if (!_stricmp(verb, "tap")) { g_keys[code] = 1; SetTimer(g_wnd, KEY_TIMER + code, ms, 0); }
    else { Put(o, "key down <code> | key up <code> | key tap <code> [ms] | key clear\n"); return; }
    Put(o, "held:");
    for (int i = 0; i < 256; i++) if (g_keys[i]) Put(o, " 0x%02X", i);
    Put(o, "\n");
}

// mouse move <dx> <dy> | mouse wheel <dz> | mouse down <button> | mouse up <button> | mouse tap <button> [ms] | mouse clear   (button 0 = left, 1 = right)
static void Mouse(Out& o, const char* arg)
{
    if (!HookMouse()) { Put(o, "no mouse device yet\n"); return; }
    char verb[16] = ""; int a = 0; int b = 0;
    sscanf_s(arg, "%15s %i %i", verb, (unsigned)sizeof verb, &a, &b);
    if (!_stricmp(verb, "move")) { g_mouseMove[0] += a; g_mouseMove[1] += b; }
    else if (!_stricmp(verb, "wheel")) g_mouseMove[2] += a;
    else if (!_stricmp(verb, "clear")) memset(g_buttons, 0, sizeof g_buttons);
    else if (!_stricmp(verb, "up")) g_buttons[a & 7] = 0;
    else if (!_stricmp(verb, "down")) { g_buttons[a & 7] = 1; SetTimer(g_wnd, KEY_TIMER + 256 + (a & 7), b > 0 ? b : 10000, 0); }   // let go by itself after 10 s (or ms)
    else if (!_stricmp(verb, "tap")) { g_buttons[a & 7] = 1; SetTimer(g_wnd, KEY_TIMER + 256 + (a & 7), b > 0 ? b : 100, 0); }
    else { Put(o, "mouse move <dx> <dy> | mouse wheel <dz> | mouse down|up|tap <button> [ms] | mouse clear\n"); return; }
    Put(o, "buttons held:");
    for (int i = 0; i < 8; i++) if (g_buttons[i]) Put(o, " %d", i);
    Put(o, "\n");
}

// ==== Click: press a menu tile the way the game does after a mouse click, with no mouse ====

static bool HasTrait(const U8* t, unsigned id)
{
    U8** vals = *(U8***)(t + 0x14);
    unsigned count = *(unsigned*)(t + 0x18);
    for (unsigned i = 0; vals && i < count; i++) if (vals[i] && *(unsigned*)vals[i] == id) return true;
    return false;
}

// The nth tile (0 = first) whose full path is `want`, in the same order the dump prints them.
static U8* FindTile(U8* t, const char* want, int& nth, char* path, size_t pathLen, int depth)
{
    if (!t || depth > 48) return 0;
    const char* name = *(const char**)(t + 0x20);
    int add = _snprintf_s(path + pathLen, 1024 - pathLen, _TRUNCATE, depth ? "/%s" : "%s", name ? name : "?");
    if (add < 0) add = 0;
    if (!_stricmp(path, want) && nth-- == 0) return t;
    for (U8* it = *(U8**)(t + 4); it; it = *(U8**)it)
    {
        U8* hit = FindTile(*(U8**)(it + 8), want, nth, path, pathLen + add, depth + 1);
        if (hit) return hit;
    }
    path[pathLen] = 0;
    return 0;
}

// click <menu id> <tile path> [n]
// src: interfacemanager.cpp:5127-5149: from the tile under the cursor go up to the first tile with trait 0xfaf, then
//      Set(0xfc7, 1), Set(0xfc7, 0), GetMenu()->HandleSelection(GetFloat(0xfaa), tile). The click sound (0xfcb) is not played here.
static void Click(Out& o, const char* arg)
{
    char* e; int menuId = strtol(arg, &e, 10);
    while (*e == ' ') e++;
    char want[1024]; strncpy_s(want, e, _TRUNCATE);
    int nth = 0;
    char* gap = strrchr(want, ' ');
    if (gap && gap[1] >= '0' && gap[1] <= '9') { nth = atoi(gap + 1); *gap = 0; }

    U8* root = MenuVisible(menuId) ? ((U8* (__cdecl*)(int))0x00a09030)(menuId) : 0;   // src: Tile_GetMenuByClass 0x00a09030
    if (!root) { Put(o, "menu %d is not open\n", menuId); return; }
    char path[1024]; path[0] = 0;
    U8* tile = FindTile(root, want, nth, path, 0, 0);
    if (!tile) { Put(o, "no tile '%s' in menu %d\n", want, menuId); return; }
    while (tile && !HasTrait(tile, 0xfaf)) tile = *(U8**)(tile + 0x28);               // src: Tile::pParent +0x28 (tilemenu_private.h)
    if (!tile) { Put(o, "that tile and its parents take no clicks (no trait 0xfaf)\n"); return; }

    U8* menu = ((U8* (__thiscall*)(void*))0x00a03c90)(tile);                          // src: Tile_GetMenu 0x00a03c90
    if (!menu) { Put(o, "the tile has no menu\n"); return; }
    // A real click happens with the mouse over the tile: the game keeps that tile and its menu in
    // InterfaceManager pActiveTile +0xcc and pActiveMenu +0xd0 (include/InterfaceManager.h; singleton DAT_011d8a80,
    // InterfaceManager_GetSingleton 0x004b7210). List items read it (without it: fault in BSSimpleArray::BinarySearch, measured).
    U8* im = *(U8**)0x011d8a80;
    U8* oldTile = *(U8**)(im + 0xcc); U8* oldMenu = *(U8**)(im + 0xd0);
    *(U8**)(im + 0xcc) = tile; *(U8**)(im + 0xd0) = menu;
    __try
    {
        ((void (__thiscall*)(void*, int, int))0x00700320)(tile, 0xfc7, 1);            // src: Tile::Set(int, int) 0x00700320
        ((void (__thiscall*)(void*, int, int))0x00700320)(tile, 0xfc7, 0);
        float id = ((float (__thiscall*)(void*, int))0x00a011b0)(tile, 0xfaa);        // src: Tile::GetFloat 0x00a011b0
        void** vt = *(void***)menu;
        ((void (__thiscall*)(void*, int, void*))vt[3])(menu, (int)id, tile);          // src: Menu virtual 3 = HandleSelection (include/Menu.h)
    }
    __finally
    {
        if (*(U8**)(im + 0xcc) == tile) { *(U8**)(im + 0xcc) = oldTile; *(U8**)(im + 0xd0) = oldMenu; }
    }
    float id = ((float (__thiscall*)(void*, int))0x00a011b0)(tile, 0xfaa);
    const char* name = *(const char**)(tile + 0x20);
    Put(o, "clicked '%s' id %d\n", name ? name : "?", (int)id);
}

// point <x> <y>: put the game's menu cursor at client pixel x, y of the game window, or at screen fractions when both
// numbers have a dot (0.5 0.5 = the middle). Then `mouse tap 0` clicks there like a player.
// src: Interface_SetCursorPos 0x00703080 (x, y as fractions of the screen), the call the game's own
// TESMain_HandleMouseMove 0x00871d10 makes with x / screen width, y / screen height.
static WNDPROC g_oldProc;
static bool g_unicode;
static void Point(Out& o, const char* arg)
{
    float x = 0, y = 0;
    if (sscanf_s(arg, "%f %f", &x, &y) != 2) { Put(o, "point <x> <y>   (client pixels, or fractions 0-1 written with a dot)\n"); return; }
    RECT r; GetClientRect(g_wnd, &r);
    if (r.right <= 0 || r.bottom <= 0) { Put(o, "no client area\n"); return; }
    bool fractions = strchr(arg, '.') != 0;
    float fx = fractions ? x : x / r.right, fy = fractions ? y : y / r.bottom;
    ((void (__cdecl*)(float, float))0x00703080)(fx, fy);
    Put(o, "cursor set to %.4f,%.4f of %dx%d (%d,%d)\n", fx, fy, (int)r.right, (int)r.bottom, (int)(fx * r.right), (int)(fy * r.bottom));
}

// ==== Raw memory: for measuring a value the decompile names by address ====

// peek <hex address> [count]: count 4-byte words, each also shown as a float.
static void Peek(Out& o, const char* arg)
{
    char* e; unsigned addr = strtoul(arg, &e, 16); long n = strtol(e, 0, 10);
    for (long i = 0; i < (n > 0 ? n : 1) && i < 256; i++)
        Put(o, "%08X: %08X  %.7g\n", addr + i * 4, *(unsigned*)(addr + i * 4), *(float*)(addr + i * 4));
}

// str <hex address>: the text at that address.
static void Str(Out& o, const char* arg)
{
    PutStr(o, (const char*)strtoul(arg, 0, 16));
    Put(o, "\n");
}

static void ListMenus(Out& o, const char*)
{
    Put(o, "visible:");
    for (int id = 1001; id <= 1084; id++) if (MenuVisible(id)) Put(o, " %d", id);
    Put(o, "\n");
}

// ==== Orders: run on the game's main thread, between frames ====

static char g_watchIds[256];
static const UINT WM_PROBE = WM_APP + 0x4E5;
static const UINT_PTR WATCH_TIMER = 0x4E564E56;

// state: 0 waiting, 1 running, 2 done, 3 given up by the listener (whoever sees the other side finished frees it)
struct Cmd { const char* text; Out out; volatile LONG state; };
static void FreeCmd(Cmd* c) { free(c->out.p); free((void*)c->text); free(c); }

static const char* Rest(const char* text, const char* word)
{
    size_t n = strlen(word);
    if (_strnicmp(text, word, n) || (text[n] && text[n] != ' ')) return 0;
    text += n;
    while (*text == ' ') text++;
    return text;
}

// A game call that faults must not take the game down: report it instead.
// The fault place, its memory address, and the return addresses found on the stack (callers, nearest first;
// game code is 0x00401000-0x00fff000; a stack scan, so an odd entry can be stale).
static unsigned g_faultStack[12];
static int FaultInfo(EXCEPTION_POINTERS* e, unsigned* at, unsigned* addr)
{
    *at = (unsigned)(size_t)e->ExceptionRecord->ExceptionAddress;
    *addr = e->ExceptionRecord->NumberParameters > 1 ? (unsigned)e->ExceptionRecord->ExceptionInformation[1] : 0;
    memset(g_faultStack, 0, sizeof g_faultStack);
    const unsigned* sp = (const unsigned*)(size_t)e->ContextRecord->Esp;
    for (int i = 0, n = 0; i < 512 && n < 12 && !IsBadReadPtr(sp + i, 4); i++)
        if (sp[i] > 0x00401000 && sp[i] < 0x00fff000) g_faultStack[n++] = sp[i];
    return EXCEPTION_EXECUTE_HANDLER;
}

static void Guarded(void (*fn)(Out&, const char*), Out& o, const char* arg)
{
    unsigned at = 0, addr = 0;
    __try { fn(o, arg); }
    __except (FaultInfo(GetExceptionInformation(), &at, &addr))
    {
        Put(o, "FAULT %08x at code %08X (memory %08X) in the game call; stack:", GetExceptionCode(), at, addr);
        for (int i = 0; i < 12 && g_faultStack[i]; i++) Put(o, " %08X", g_faultStack[i]);
        Put(o, "\n");
    }
}

static void Watch(Out& o, const char* arg)
{
    char* e; long ms = strtol(arg, &e, 10);
    KillTimer(g_wnd, WATCH_TIMER);
    if (ms <= 0) { Put(o, "watch off\n"); return; }
    while (*e == ' ') e++;
    strncpy_s(g_watchIds, e, _TRUNCATE);
    SetTimer(g_wnd, WATCH_TIMER, ms < 50 ? 50 : ms, 0);
    Put(o, "watch every %ld ms, menus: %s\n", ms, *g_watchIds ? g_watchIds : "all visible");
}

static void RunCmd(Cmd* c)
{
    const char* a;
    if ((a = Rest(c->text, "con"))) Guarded(RunConsole, c->out, a);
    else if ((a = Rest(c->text, "menu"))) Guarded(DumpMenus, c->out, a);
    else if ((a = Rest(c->text, "menus"))) Guarded(ListMenus, c->out, a);
    else if ((a = Rest(c->text, "player"))) Guarded(PlayerLook, c->out, a);
    else if ((a = Rest(c->text, "key"))) Guarded(Key, c->out, a);
    else if ((a = Rest(c->text, "mouse"))) Guarded(Mouse, c->out, a);
    else if ((a = Rest(c->text, "click"))) Guarded(Click, c->out, a);
    else if ((a = Rest(c->text, "peek"))) Guarded(Peek, c->out, a);
    else if ((a = Rest(c->text, "str"))) Guarded(Str, c->out, a);
    else if ((a = Rest(c->text, "input"))) Guarded(Input, c->out, a);
    else if ((a = Rest(c->text, "point"))) Guarded(Point, c->out, a);
    else if ((a = Rest(c->text, "forcesave"))) Guarded(ForceSave, c->out, a);
    else if ((a = Rest(c->text, "npcs"))) Guarded(Npcs, c->out, a);
    else if ((a = Rest(c->text, "scripts"))) Guarded(Scripts, c->out, a);
    else if ((a = Rest(c->text, "unhook"))) Guarded(Unhook, c->out, a);
    else if ((a = Rest(c->text, "watch"))) Watch(c->out, a);
    else if ((a = Rest(c->text, "log"))) { Logf("# note %s\n", a); Put(c->out, "ok\n"); }
    else Put(c->out, "unknown order. Orders: ping | con <console line> | menus | menu [ids] | player | npcs | scripts | unhook | point <x> <y> | forcesave <name> | input auto|free|game | key down|up|tap|clear <code> [ms] | mouse move|wheel|down|up|tap|clear ... | click <menu> <tile path> [n] | peek <hex> [n] | str <hex> | watch <ms> [ids] | log <text>\n");
}

// Logs a sample only when it differs from the last one written.
static void Sample()
{
    static Out last;
    Out o = {};
    Guarded(DumpMenus, o, g_watchIds);
    Guarded(PlayerLook, o, "");
    Guarded(Npcs, o, "");
    if (o.n && (o.n != last.n || memcmp(o.p, last.p, o.n)))
    {
        Logf("# sample t=%lu\n", GetTickCount());
        Log(o.p);
        free(last.p);
        last = o;
    }
    else free(o.p);
}

static LRESULT CALLBACK ProbeProc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    // Auto input: the user clicked into the game, or came back to it (Alt+Tab, click) after it had lost focus once
    // (the first time it comes to the front by itself at start does not count). The click is seen through
    // WM_SETCURSOR, which Windows sends straight to the window: the game's own message loop never handed us WM_LBUTTONDOWN (measured).
    static bool beenOut;
    if (m == WM_ACTIVATE) Logf("# focus t=%lu %s took=%d free=%d\n", GetTickCount(), LOWORD(wp) != WA_INACTIVE ? "in" : "out", g_took, g_free);
    if (g_mode == 0 && !g_took &&
        ((m == WM_SETCURSOR && LOWORD(lp) == HTCLIENT && (HIWORD(lp) == WM_LBUTTONDOWN || HIWORD(lp) == WM_RBUTTONDOWN)) ||
         (m == WM_ACTIVATE && LOWORD(wp) != WA_INACTIVE && beenOut)))
    {
        g_took = true; SetFree();
        Logf("# input taken by the game t=%lu\n", GetTickCount());
    }
    // src: WinProc 0x0086a0a0 (blk_00860000_od.cpp:6672-6700): WM_ACTIVATE with WA_INACTIVE opens the pause menu
    //      (Interface_QueueMenuCreate(6, ...)). Auto and free: the game keeps running when the user goes to another window.
    if (g_mode != 2 && m == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE)
    {
        beenOut = true;
        g_took = false; SetFree();   // auto: leaving the game frees the mouse and keyboard again
        if (g_free) { HookKeyboard(); HookMouse(); while (ShowCursor(1) < 0) {} }
        return g_unicode ? DefWindowProcW(w, m, wp, lp) : DefWindowProcA(w, m, wp, lp);
    }
    // Free input: keep the user's cursor shown over the game. src: WinProc 0x0086a0a0 (blk_00860000_od.cpp:6719-6746):
    // on WM_NCHITTEST over the client area it hides the cursor (ShowCursor(0) loop), WM_MOUSEMOVE goes to its own handler.
    if (g_free && (m == WM_NCHITTEST || m == WM_MOUSEMOVE))
    {
        LRESULT r = g_unicode ? DefWindowProcW(w, m, wp, lp) : DefWindowProcA(w, m, wp, lp);
        if (m == WM_NCHITTEST) while (ShowCursor(1) < 0) {}
        return r;
    }
    if (g_free && m == WM_SETCURSOR && LOWORD(lp) == HTCLIENT) { SetCursor(LoadCursor(0, IDC_ARROW)); return TRUE; }
    if (m == WM_PROBE && !lp) { SetTimer(w, INPUT_TIMER, 1000, 0); return 1; }
    if (m == WM_PROBE)
    {
        Cmd* c = (Cmd*)lp;
        if (InterlockedCompareExchange(&c->state, 1, 0) != 0) { FreeCmd(c); return 0; }   // timed out before it ran: never run it late
        RunCmd(c);
        if (InterlockedCompareExchange(&c->state, 2, 1) == 3) FreeCmd(c);                 // the listener gave up while it ran
        return 1;
    }
    if (m == WM_TIMER && wp == INPUT_TIMER)
    {
        __try { HookKeyboard(); HookMouse(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        static bool cmds;
        if (!cmds) { cmds = true; __try { HookCommands(); } __except (EXCEPTION_EXECUTE_HANDLER) { Logf("# command hook FAULT\n"); } }
        if (g_free) ClipCursor(0);
        return 0;
    }
    if (m == WM_TIMER && wp == WATCH_TIMER) { Sample(); return 0; }
    if (m == WM_TIMER && wp >= KEY_TIMER && wp < KEY_TIMER + 256) { g_keys[wp - KEY_TIMER] = 0; KillTimer(w, wp); return 0; }
    if (m == WM_TIMER && wp >= KEY_TIMER + 256 && wp < KEY_TIMER + 264) { g_buttons[wp - KEY_TIMER - 256] = 0; KillTimer(w, wp); return 0; }
    return g_unicode ? CallWindowProcW(g_oldProc, w, m, wp, lp) : CallWindowProcA(g_oldProc, w, m, wp, lp);
}

static BOOL CALLBACK FindWnd(HWND w, LPARAM)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(w) || GetWindow(w, GW_OWNER)) return TRUE;
    g_wnd = w;
    return FALSE;
}

static bool HookWindow()
{
    if (g_wnd && IsWindow(g_wnd)) return true;
    g_wnd = 0;
    EnumWindows(FindWnd, 0);
    if (!g_wnd) return false;
    g_unicode = IsWindowUnicode(g_wnd) != 0;
    g_mainThread = GetWindowThreadProcessId(g_wnd, 0);   // the thread that runs the game's window = its main thread
    g_oldProc = (WNDPROC)(g_unicode ? SetWindowLongPtrW(g_wnd, GWLP_WNDPROC, (LONG_PTR)ProbeProc)
                                    : SetWindowLongPtrA(g_wnd, GWLP_WNDPROC, (LONG_PTR)ProbeProc));
    char cls[128] = "", title[128] = "";
    GetClassNameA(g_wnd, cls, sizeof cls);
    GetWindowTextA(g_wnd, title, sizeof title);
    Logf("# window hooked: class '%s' title '%s'\n", cls, title);
    // Keep the game running when its window is not in front, so orders still work while the user does other things.
    // src: WinMain_0086a850 main.cpp:5877 runs Main_OnIdle when the window is in front OR this setting is on;
    //      0x011deed8 is named "bAlwaysActive:General" in the running game (measured), value at +4.
    *(U8*)(0x011deed8 + 4) = 1;
    PostMessageA(g_wnd, WM_PROBE, 0, 0);   // starts the input timer on the game's own thread
    return true;
}

// ==== The local link: one small HTTP listener on 127.0.0.1 (curl can talk to it) ====

static void Answer(Out& o, char* text)
{
    while (*text == ' ' || *text == '\n' || *text == '\r') text++;
    for (char* e = text + strlen(text); e > text && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' '); ) *--e = 0;

    if (!_stricmp(text, "ping"))
    {
        Put(o, "NvProbe 1 pid=%lu window=%s log=%s\\NvProbe.log\n", GetCurrentProcessId(), HookWindow() ? "yes" : "no", g_dir);
        return;
    }
    if (!HookWindow()) { Put(o, "no game window yet\n"); return; }

    // The order is kept alive if the game is too busy to take it (loading), so a late run cannot touch freed memory.
    Cmd* c = (Cmd*)calloc(1, sizeof(Cmd));
    c->text = _strdup(text);
    DWORD_PTR done = 0;
    if (SendMessageTimeoutA(g_wnd, WM_PROBE, 0, (LPARAM)c, SMTO_NORMAL, 20000, &done) && c->state == 2)
    {
        if (c->out.n) PutRaw(o, c->out.p, c->out.n);
        FreeCmd(c);
    }
    else
    {
        // Not taken yet (0 -> 3): it will be dropped, never run. Running now (1 -> 3): the game thread frees it.
        LONG was = InterlockedCompareExchange(&c->state, 3, 0);
        if (was == 1) was = InterlockedCompareExchange(&c->state, 3, 1);
        if (was == 2) FreeCmd(c);
        Put(o, "TIMEOUT: the game did not finish the order in 20 s; %s\n", was == 0 ? "it was dropped and will not run" : "it was already running");
    }
    Logf("> %s\n", text);
    if (o.n) Log(o.p);
}

static DWORD WINAPI Server(void*)
{
    while (!HookWindow()) Sleep(500);   // hook the window as soon as it shows, so the input is freed from the start
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // this PC only
    char portText[16] = "";
    GetEnvironmentVariableA("NVPROBE_PORT", portText, sizeof portText);
    int port = atoi(portText) ? atoi(portText) : 8571;
    addr.sin_port = htons((u_short)port);
    if (bind(s, (sockaddr*)&addr, sizeof addr) || listen(s, 4))
    {
        Logf("# cannot listen on 127.0.0.1:%d (error %d)\n", port, WSAGetLastError());
        return 0;
    }
    Logf("# listening on 127.0.0.1:%d\n", port);

    for (;;)
    {
        SOCKET c = accept(s, 0, 0);
        if (c == INVALID_SOCKET) continue;
        DWORD wait = 5000;
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (char*)&wait, sizeof wait);

        static char req[65536];
        int n = 0, bodyAt = -1, bodyLen = 0;
        for (;;)
        {
            int got = recv(c, req + n, (int)sizeof req - 1 - n, 0);
            if (got <= 0) break;
            n += got; req[n] = 0;
            if (bodyAt < 0)
            {
                char* end = strstr(req, "\r\n\r\n");
                if (!end) continue;
                bodyAt = (int)(end - req) + 4;
                for (char* h = req; h < end; h++)
                    if (!_strnicmp(h, "\nContent-Length:", 16)) bodyLen = atoi(h + 16);
            }
            if (n - bodyAt >= bodyLen || n >= (int)sizeof req - 1) break;
        }

        Out o = {};
        bool web = false;   // a browser always sends Origin on a cross-site POST: refuse it, so a web page cannot send orders
        for (char* h = req; bodyAt >= 0 && h < req + bodyAt; h++) if (!_strnicmp(h, "\nOrigin:", 8)) web = true;
        if (web) Put(o, "refused: request from a web page\n");
        else if (bodyAt >= 0) Answer(o, req + bodyAt);
        else Put(o, "bad request\n");
        char head[128];
        int hl = sprintf_s(head, "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: %u\r\nConnection: close\r\n\r\n", (unsigned)o.n);
        send(c, head, hl, 0);
        if (o.n) send(c, o.p, (int)o.n, 0);
        free(o.p);
        shutdown(c, SD_SEND);
        closesocket(c);
    }
}

// ==== Start-up: the two entry points xNVSE calls on every plugin DLL ====

// src: doc https://github.com/xNVSE/NVSE (plugin API: NVSEPlugin_Query fills PluginInfo, NVSEPlugin_Load returns true; not confirmed in the game code)
struct PluginInfo { unsigned infoVersion; const char* name; unsigned version; };

extern "C" __declspec(dllexport) bool NVSEPlugin_Query(const void*, PluginInfo* info)
{
    info->infoVersion = 1;
    info->name = "NvProbe";
    info->version = 1;
    return true;
}

extern "C" __declspec(dllexport) bool NVSEPlugin_Load(const void*)
{
    static bool started;
    if (started) return true;
    started = true;
    InitializeCriticalSection(&g_logLock);
    strcpy_s(g_dir, NVPROBE_DIR);   // the log folder, baked in by Probe.ps1 build
    char path[MAX_PATH];
    // Asleep unless Probe.ps1 start wrote the "armed" file in the last 15 minutes (a slow Epic start can take minutes): when the user plays by themself,
    // no port, no always-active, no input change. Probe.ps1 stop deletes it.
    sprintf_s(path, "%s\\armed", g_dir);
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &fa)) return true;
    FILETIME now; GetSystemTimeAsFileTime(&now);
    ULONGLONG age = ((((ULONGLONG)now.dwHighDateTime << 32) | now.dwLowDateTime) - (((ULONGLONG)fa.ftLastWriteTime.dwHighDateTime << 32) | fa.ftLastWriteTime.dwLowDateTime)) / 10000000;
    if (age > 900) return true;
    sprintf_s(path, "%s\\NvProbe.log", g_dir);
    g_log = _fsopen(path, "w", _SH_DENYNO);
    Logf("# NvProbe 1 loaded, pid %lu\n", GetCurrentProcessId());
    InitializeCriticalSection(&g_seenLock);   // shared by the script and command logs
    HookScriptRun();
    HookAnims();   // HookCommands runs later, on the first input-timer tick
    CloseHandle(CreateThread(0, 0, Server, 0, 0, 0));
    return true;
}
