<!-- SPDX-FileCopyrightText: 2026 the DovahKin authors -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# DovaSins-NewVegas: Fallout: New Vegas script VM (Unreal 5 C++)

Reads and runs Fallout: New Vegas compiled scripts inside Unreal Engine 5, from the player's own game files.
No game content is in this repo: every script and record is read from the player's install at run time.
Parts of the runner follow the public fnv_decomp rebuild of `FalloutNV.exe` 1.4.0.525 (CC0-1.0); those files say so at the top, and each such part has an `@fnv` or `port:` tag. The game logic they describe belongs to its owners.
Not made by or connected to Bethesda, ZeniMax, Obsidian, Microsoft or Epic Games. Their names are trademarks of their owners.

## Parts

| File | What | Builds alone? |
|---|---|---|
| `script-vm/NvScript.h` | every type | Yes (Unreal Core) |
| `script-vm/NvScriptCommands.cpp` | the command table (data only) | Yes |
| `script-vm/NvScript.cpp` | decoder + text printer | Needs the two record structs (`FNvRecord`, `FNvField`) and `UNvGameReader::ResolveReference` from `NewVegasReader.h` |
| `script-vm/NvScriptRun.cpp` | the runner and handlers that need no game | Needs `NewVegasReader.h`, `NvGame.h`, `NvConditions.h`, and the Unreal Engine module |
| `script-vm/NvScriptWorld.cpp` | handlers that change the game | Needs the whole game (`NvGame.h` and 9 more headers) |
| `script-vm/NvScriptCheck.cpp` | self-check | Needs a real reader and the check runner |

All code is Unreal C++ (FString, TArray, TMap, UE_LOG), not plain C++. Tools named in some comments (`Check-Reader.ps1`) are part of the main project and not in this repo.

## Where things are

- `NvScript.h`: opcodes, block types, parameter types, `FCommand`; decoded script (`FProgram` > `FLine` > `FCall` > `FArg`); runner (`FWorld`, `FInstance`, `FRun`, `FCtx`).
- `NvScriptCommands.cpp`: the command table, Begin-block rows, type names, look-ups.
- `NvScript.cpp`: the decoder (`ProgramsFromRecord` > `Decode` > `ParseLine` > `ParseParams` / `Tokenize`) and `ToText()`. The byte layout is in the comment at the top.
- `NvScriptRun.cpp`: the runner (`EvalExpr`, `ExecCall`, `ExecRange`), entry points (`RunEvent`, `RunOnce`, `RunQuestTick`, `SetQuestStage`) and handlers that need no game.
- `NvScriptWorld.cpp`: handlers that change the game, grouped by `// ====` headers (references, inventory, actors, AI, speech, player, condition adapter).
- `NvScriptCheck.cpp`: decodes every script in the game files, prints usage and which commands have no handler, runs small self-tests.

## Main entry points

- Decode: `ProgramsFromRecord(Reader, Record)` gives one `FProgram` per script; `bCanRun` = every byte understood; `ToText()` prints it back.
- Run: make one `FWorld`, set `Reader`, an `FInstance` per script owner (`InstanceFor` / `NewInstance`), a fresh `FRun` per run, then call `RunEvent`, `RunOnce`, `RunQuestTick` or `SetQuestStage`, and read `Errors`, `Warnings`, `NotImplemented`.

## How to add a command

- The row is already in the table. Write only a handler: `NV_HANDLER(0x1234, Cmd_Name)` in `NvScriptRun.cpp` (no game), `NV_H(0x1234, Name)` in `NvScriptWorld.cpp` (with the game, `G`), `NV_PARTIAL(op, Name, "partial: why")` (cannot do it yet).
- In a handler: `C` = context, `Call` = the decoded call, `Result` = the number an expression sees. Read arguments with `C.ArgNumber(Call, i, Out, Default)` and `C.ArgForm(Call, i)`. Return `false` only when the game itself would stop the script.
- Two handlers for one opcode: the later wins silently, so grep the opcode first.
- A command with no handler answers 0 and is listed in `FRun::NotImplemented`. Never fake a result.
- Never edit, sort or renumber table rows (they are the game's own: names and ids only). `GRefTypes` and `GTypeNames` stay 70 long and in step.
- After any decoder or table change, run the Script check: every byte read, 0 unknown opcodes.

## Rules of the code

- **Where knowledge comes from:** docs, the game's own data files, measuring the real game, and the fnv_decomp rebuild. A part that follows fnv_decomp carries its `@fnv` / `port:` tag; never hide where code came from.
- **Ship no game content.** Check reports and game data stay out of git.
- **Mods work automatically:** general readers, never code for one object.
- Numbers from the game carry a `src:` or `@fnv` comment; a thing nobody could prove is left off and registered with `FNvUnproven`, never guessed.
- Every failure is a text in `FRun` or `FProgram::Problems`; no exceptions, almost no logging.
- No private notes in comments: no dates, no "user said", no job or ticket numbers, no local paths. History lives in git.
- Unreal naming (`F`, `E`, `b`, `G` file tables), everything in `namespace NvScr`. Dense style on purpose: match it, do not reformat.
- A file stays under about 3,000 lines.

## Credits

- **Fallout: New Vegas decompilation** (github.com/momusdigital/fnv_decomp, CC0-1.0): the runner and handlers follow its rebuild of the game's script functions; the `@fnv 0x...` and `port: 0x...` comments name each one.
- **xEdit / FNVEdit** (github.com/TES5Edit/TES5Edit, MPL-2.0): record layout facts (SCHR, SCDA, SLSD, SCRO, SCRV, QUST stages and objectives). No code copied.
- **Fallout: New Vegas** (Obsidian Entertainment / Bethesda Softworks): the command table holds the game's own command names, opcodes and parameter types (interop data), plus a few setting names.
- **DovahKin** (same authors): this code began as a fork of DovahKin's Skyrim script runner.
- **Unreal Engine 5** (Epic Games, Unreal Engine EULA): engine API only; no engine source included.

## Licence

GPL-3.0-or-later (full text in `LICENSE`) for the authors' own work. Every file starts with two REUSE lines; a new file gets the same two lines.
`NvScript.cpp`, `NvScriptRun.cpp` and `NvScriptWorld.cpp` also say which parts follow fnv_decomp and that the game logic belongs to its owners; no rights in that logic are claimed.
