# Licence of the f4rhi work

This file covers the work this project added to the f4_decomp source tree:

- `rhi\` (the renderer module `f4rhi.dll` and its tests),
- the files of `devtools\`,
- `docs\`,
- `include\f4rhi_*.h`,
- the edits this project made to files under `src\` and `build\units\` (the lines it added, not the files they are in).

`rhi\hooks\` comes from Afterglow (<https://github.com/local-ai-demon/afterglow>), which has the same licence and builds on this work.
So does the support for Fallout 4 1.11.240: the table of addresses `rhi\game_table.inc` with `rhi\game.h`, the places of the
hooks in `rhi\hooks\sites_240.*`, and the layout of the lighting constants in `rhi\lighting` (the parts marked `DF_AE`).

## MIT License

Copyright (c) 2026 the f4rhi contributors

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

## NOTICE

Read this before relying on the licence above. It says what that licence does not and cannot cover.

1. **Upstream's licence stays as it is.** The file `LICENSE` is the CC0 1.0 dedication of the f4_decomp project and
   covers f4_decomp's own files, on the terms and with the limits its README states. Nothing here changes it.
   `third_party\zlib-1.2.7` is under the zlib licence in its own folder.

2. **`src\` is decompiled from the game's executable.** The C++ under `src\`, `include\` (other than
   `include\f4rhi_*.h`) and the recipe in `build\units\` were rebuilt function by function from the executable of
   Fallout 4 (PC, version 1.10.163) so as to compile to the same machine code. Fallout 4 belongs to its owners. **No
   rights in the game, its code, its data, its assets, the libraries linked into it, or any trademark are granted by
   anyone here**: not by the MIT licence above, and not by upstream's CC0, which says of itself that it covers only
   what its contributors could give. The lines this project added inside those files are under the MIT licence; the
   files around them are not ours to license.

3. **The replacement shaders stand on the same footing.** `rhi\lighting\df_light.hlsl`, `df_composite.hlsl`,
   `df_shadow.hlsl`, `df_tiled.hlsl` and the tone-map shaders in `rhi\hdr\hdr_shaders.h` were written by hand from the
   arithmetic of specific shaders of the game, so that they can take those shaders' places and give the same picture
   where they are meant to. The tables `rhi\lighting\ggx_originals.tsv`, `variants.tsv`, `composite_variants.tsv` and
   `devtools\shaders\names\*.json` hold identifiers, hashes, sizes and constant names of the game's shaders;
   `devtools\psoscan\seen.tsv` holds hashes of them with the drawing states they were used in, and `rhi\hooks\sites.*`
   addresses, lengths and checksums of places in the executable. None of
   these files contains the game's shader bytecode or decompiler output. To the extent they describe the game's
   shaders, paragraph 2 applies to them as it does to `src\`.

4. **Nothing of the game is included, and nothing third-party.** This tree holds no game file, no executable, no
   shader bytecode, and no file of any SDK. To build or run anything, the reader must obtain under their own
   licences: a legally owned copy of Fallout 4; Microsoft's compilers and Windows SDK; NVIDIA's DLSS SDK (including
   `nvngx_dlss.dll` and `nvngx_dlssd.dll`) and, optionally, NvAPI, NRD and MathLib. The executable a builder makes
   contains the game's code and must never be shared. The f4_decomp_exe tools are a separate project under their own
   terms and are not part of this tree. The download on the releases page is made by `rhi\setup\package.ps1`: it adds
   files of NVIDIA, AMD, Intel, Microsoft and the Python Software Foundation, each under its owner's licence
   (`LICENCES.txt` in the download), and nothing of the game.

5. **No affiliation.** Fallout, Fallout 4, Bethesda and ZeniMax are trademarks of ZeniMax Media Inc.; NVIDIA, DLSS
   and Reflex are trademarks of NVIDIA Corporation; DirectX is a trademark of Microsoft Corporation. This project is
   not affiliated with or endorsed by any of them.
