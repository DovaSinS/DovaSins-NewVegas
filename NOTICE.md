# Notices

## 1. Additional permission for Unreal Engine (GNU GPL version 3, section 7)

Copyright (C) 2026 the Nukacola authors

Nukacola is licensed under GPL-3.0-or-later (see `LICENSE`), with this additional permission:

If you modify this Program, or any covered work, by linking or combining it with Unreal Engine (or a
modified version of that engine), containing parts covered by the terms of the Unreal Engine End User
License Agreement, the licensors of this Program grant you additional permission to convey the resulting
work. The Corresponding Source for a non-source form of such a combination shall include the source code
of this Program, but need not include the source code of the parts of Unreal Engine used.

This permission covers only code written for Nukacola (and for DovahKin, which it is forked from) by its
own authors. Code from other people under GPL-3 may not be added to this repo unless its authors grant the
same permission. Unreal Engine itself stays under Epic Games' own licence; none of it is in this repo.

## 2. Other people's code that parts of Nukacola are based on

A few small parts of the source follow code from the projects below ("used and edited" comments mark the
places). Their licences ask that these notices travel with the code.

### NifSkope (BSD 3-Clause)

Used in: `Source/Nukacola/NifFile.cpp` (the `bhkNiTriStripsShape` scale, from NifSkope's
`src/gl/glnode.cpp` `drawHvkShape`). Source: https://github.com/niftools/nifskope

```
Copyright (c) 2005-2014, NIF File Format Library and Tools.
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:
1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the distribution.
3. The name of the NIF File Format Library and Tools project may not be
   used to endorse or promote products derived from this software
   without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

### xEdit / TES5Edit record definitions (MPL-2.0)

Record field names and layouts in `Source/Nukacola/GameFiles.cpp` and `Source/Nukacola/GameFiles.h` (the
core from DovahKin) follow xEdit's `Core/wbDefinitionsTES5.pas`; the New Vegas record readers (`NvForms*`,
`NvConditions*`, `NvDialogue`, `NvSound`, `NvEffects` and others) follow `Core/wbDefinitionsFNV.pas`. They
are written fresh in C++. Two enum name tables are taken as is from `wbDefinitionsTES5.pas`: the LIGH flag
names (`GameFiles::LightFlags`) and the WTHR colour names (`GameFiles::WeatherColors`) in
`Source/Nukacola/GameFiles.cpp`. The lines marked "xEdit wbDefinitionsTES5.pas ..., used and edited" in
`GameFiles.cpp` and `GameFiles.h` (REFR, REGN RDMO / RDSA, texture swaps, destruction, furniture, cell
extras) follow that file's layouts. No xEdit file is in this repo. Licence text:
https://www.mozilla.org/MPL/2.0/ . Source: https://github.com/TES5Edit/TES5Edit
