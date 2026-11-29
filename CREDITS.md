# Credits: other people's work Nukacola reads or learns from

List made from a search of the code (2026-11-29). Each source below is named in the code comments where it
is used. Licence texts that must travel with borrowed code are in [NOTICE.md](NOTICE.md). Reference copies
of docs and tools sat in a local folder on the dev PC; none of them is in this repo.

## Code and data projects

| Source | Licence | What we use | Where the code names it |
|---|---|---|---|
| DovahKin v6 (the author's own Skyrim reader, commit `576cc2d`) | GPL-3.0-or-later (same author) | The starting code: archive and plugin reader (`GameFiles`), model reader (`NifFile`), the skinned-mesh technique, project layout. Its Skyrim parts and its tool names (DumpRefs, ue_xform) are still in some comments. | `GameFiles`, `NifFile`, `NvActors`, `NvWorldBuild` |
| [fnv_decomp](https://github.com/momusdigital/fnv_decomp) (local copy at commit `91e1b6e8`) and its contributors, coordinated on fnvdecomp.com | CC0-1.0 for the contributors' work. Its README says CC0 grants no rights in Fallout: New Vegas, its code, data or assets, and that the libraries linked into the game belong to their owners. | Game rules, function addresses, layouts and setting names. Our C++ follows its functions step by step in most files (lines with `port:`, `@fnv`, `src:` and an address). Comments quote its labels (`FUN_`, `DAT_`, `g_`), its file paths and line numbers, and short decompiled lines. The logic it shows belongs to the game's owners and to the middleware owners below. | most files |
| [xEdit / TES5Edit](https://github.com/TES5Edit/TES5Edit), `Core/wbDefinitionsFNV.pas` and `Core/wbDefinitionsTES5.pas` (and BSArch, which ships with it) | MPL-2.0 (see NOTICE.md) | Record field names and layouts, followed and written fresh in C++. Two enum name tables taken as is from `wbDefinitionsTES5.pas` (LIGH flag names, WTHR colour names); a few REFR / REGN / texture-swap / destruction / furniture / cell-extra layouts marked "used and edited". BSArch was used as a tool to check the archive reader. | `GameFiles`, `NvForms*`, `NvConditions*`, `NvDialogue`, `NvSound`, `NvEffects`, `NvHud`, `NvWorld*` |
| [NifSkope](https://github.com/niftools/nifskope) | BSD-3-Clause (text in NOTICE.md) | The `bhkNiTriStripsShape` scale from `src/gl/glnode.cpp` `drawHvkShape`: code used and edited. | `NifFile` |
| [NifTools nif.xml](https://github.com/niftools/nifxml) | GPL-3.0 | Read as a file-format reference only: NIF and KF block layouts, flag bits and key orders (facts about the files). No code and no files copied; nothing of nif.xml is in this repo. | `NifFile`, `NvActors`, `NvCharGen`, `NvWorldBuild` |
| [fopdoc](https://github.com/TES5Edit/fopdoc) (Fallout 3 / New Vegas file format docs) | MIT (as the code states) | Record layouts (the `NV_PROOF` lines name the page). | `NvForms*`, `NvWorldLod` |
| ByroRedux | MIT | Record layouts, read as a second document to cross-check xEdit and fopdoc. No code copied. | `NvForms.h` |
| [OpenMW](https://openmw.org) | GPL-3.0 | Rules read from its source online, no code copied: NIF editor-marker and hidden flags, the row order of NIF 3x3 matrices. | `NifFile` |
| [xNVSE](https://github.com/xNVSE/NVSE) | no licence file found; see that repo | Its two plugin entry points, so the game loads our logger in `RealGame\` (no xNVSE code is copied). Its headers were read as a reference for facts: form-type numbers (`GameForms.h`) and one field layout (`GameObjects.h` `Actor::combatTargets`). It is also needed to run the logger. | `RealGame\NvProbe.cpp`, `NvPackages`, `NvGame`, `NvConditionsWorld` |

## Docs, specs and tools

| Source | What it gave | Where the code names it |
|---|---|---|
| UESP (uesp.net, CC BY-SA 2.5): "Mod File Format", "Archive File Format", "VMAD Field", "Leveled Lists", "String Table File Format" | file-format facts and record layouts (mostly the DovahKin core); facts only, no text copied | `GameFiles`, `NvConditionsWorld`, `NvDialogue`, `NvGame.h` |
| GECK wiki (geckwiki.com and geck.uesp.net) | script functions, PlayerRef, quest data tab rules; facts only (`// src: doc` lines) | `NvGame`, `NvDialogue`, `NvSound`, `NvScriptRun`, `NvFormsStory` |
| FaceGen SDK file-format manual (facegen.com) | the EGM / EGT file layouts (the TRI reader follows the decompile, see the FaceGen row under "Middleware") | `NvFace` |
| Xiph.Org Vorbis I specification | the Vorbis decoder, written from the spec (no library) | `NvSound` |
| game8.co Fallout: New Vegas guide pages | form IDs and item stats, used as an independent answer in the Forms check | `NvFormsStory` |
| Walter et al. 2007 "Microfacet Models for Refraction", Brian Karis "Specular BRDF Reference" | the Blinn-Phong power to GGX roughness match | `NvWorldBuild` |
| Microsoft Learn (Direct3D blend states, DirectInput) | API facts | `NvEffects`, `NvPipBoy`, `NvHud`, `RealGame\NvProbe.cpp` |
| Epic Unreal Engine docs and source (Unreal Engine EULA) | Unreal classes, settings and shader behaviour, cited by file and line; no engine code is in this repo | many files |
| [FFmpeg](https://ffmpeg.org) (LGPL / GPL, its own terms) | an outside program, run by `NvIntroMovie` to turn the game's intro movie into a file Unreal plays. Not shipped: you install it yourself (`NV_FFMPEG` or PATH). | `NvIntroMovie` |
| DevBench 1.32.0 by alandtse (GPL-3.0), a game plugin that lets a tool ask the running game questions. Test tool used for DovahKin; not in this repo, not shipped | one measured value in the DovahKin core (the "devbench" line) | `GameFiles.cpp` |
| Nexus Mods page 81281 ("Epic Games Patcher") | how the Epic copy of the game starts, used as a doc for the logger's start-up | `RealGame\Probe.ps1` |

## The game's own files and exe

| Source | What it gave | Where |
|---|---|---|
| The player's own `FalloutNV.exe` (version 1.4.0.525; read on the dev PC; the exe file itself is never stored or shipped, the values listed here are in the code) | Values, tables and strings read from its data sections and its disassembly: the script command table (opcodes, names, parameter types), the condition function table, the combat planner tables, setting (GMST) defaults, default UI strings (fallbacks when no plugin sets them), float constants, string and vtable addresses. Marked "exe data 0x...", "exe initializer", "read from FalloutNV.exe" in the code. `RealGame\NvProbe.cpp` also hooks the running exe to measure it. | `NvScriptCommands`, `NvConditionsTable`, `NvGame`, `NvRules`, `NvPause`, `NvMenu`, `NvCharGen`, `NvHud`, `NvPackages` and more |
| The game's own shader packages (taken apart to text on the dev PC, not in this repo) | light, sky and screen-effect maths; some shaders followed line for line (`ISCinematic.pso` in `NvEffects`, `ISIFSCANBLEND.pso` in `NvPipBoy`, `SKY.vso` / `SKY.pso` in `NvWorldSkyParts`, the SLS / SKIN skin, hair, eye and land shaders in `NvWorldBuild`) | `NvWorldSky`, `NvWorldSkyParts`, `NvWorldBuild`, `NvEffects`, `NvPipBoy`, `NvActors`, `NvFace`, `NvWorld`, `NvWorldLod` |
| The game's data files (plugins, archives, models, menus, ini) | everything the game shows; read from your own copy at run time, none of it is in this repo | everywhere |

## Middleware inside the game's exe

The exe holds libraries made by other companies. Where our code follows those parts, it says so. No source
files of theirs were used; our code follows the decompiled copy built into the game's exe (through
fnv_decomp). These parts belong to their owners, not to us and not to the game's owners.

| Middleware | Owner | What our code follows |
|---|---|---|
| SpeedTreeRT | IDV (Interactive Data Visualization), now Unity | `NvSpeedTree.cpp`: only the `.spt` reader (token numbers, value types, check order, learned from the loader in fnv_decomp). The tree shapes are our own code (rewritten 2026-11-29), not SpeedTree's. |
| Havok (Physics / Animation) | Havok, now Microsoft | `NvPackageRender.cpp`: head-tracking frame rules and limits (`LookAtSolve` and `LimitBoneRot` now use Nukacola's own plain vector/quaternion math). |
| Gamebryo 2.2 | Gamebase (earlier Emergent / NDL) | `NifFile`: `.kf` key and spline evaluation (`nianimation` functions: Hermite / TCB keys, B-splines) and the quaternion steps from `nimain\niquaternion.cpp` (Log, Exp, Intermediate, Squad, TCB rotation tangents); node/matrix rules in `NvAnim`, `NvWorldBuild`, `NvWorldSky`. Only the inner slerp step is Unreal's `FQuat4f::Slerp` now. |
| FaceGen SDK | Singular Inversions | `NvFace.cpp`: the `.ctl`, `.egt` and `.tri` file readers and linear control math; the `.egm` / `.egt` layouts themselves come from the FaceGen manual listed above (`NvFaceGaussian` now uses Unreal's `FMath::FRand()` Box-Muller and `BaseMod` uses floating-point blending). |

Fallout: New Vegas was developed by Obsidian Entertainment and published by Bethesda Softworks.
