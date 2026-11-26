<!-- SPDX-FileCopyrightText: 2026 the DovahKin authors -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# DovaSins-NewVegas

Reads and runs Fallout: New Vegas compiled scripts inside Unreal Engine 5, from the player's own game files.

| Folder | What |
|---|---|
| `script-vm/` | Script decoder and text printer, the command table, the runner, world commands and a self-check. |

- **No game content is included.** You need your own copy of the game; everything is read from it at run time.
- **Based in part on [fnv_decomp](https://github.com/momusdigital/fnv_decomp)** (CC0-1.0): parts of the runner follow its rebuild of the game exe. Those files say so at the top; the game logic belongs to its owners.
- **Not standalone yet:** the runner needs the rest of the main project (its game-file reader). The command table needs nothing else; the decoder needs two record structs and one reader call. See `CLAUDE.md`.
- Not made by or connected to Bethesda, ZeniMax, Obsidian, Microsoft or Epic Games. Their names are trademarks of their owners.

How the code is laid out, how to add commands, the code rules and the credits: [`CLAUDE.md`](CLAUDE.md).

Licence: GPL-3.0-or-later ([`LICENSE`](LICENSE)) for the authors' own work.
