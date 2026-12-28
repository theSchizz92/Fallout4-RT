# Shader pipeline: package to HLSL to fxc / dxc, with verification

Tools for checks S1 to S3 of `BASELINE_CHECKS.md`. They take the game's compiled shaders (shader model 5.0
DXBC, no reflection data, no source), recover HLSL that compiles, rebuild it with fxc (5.0) and dxc (6.5, DXIL),
and compare each rebuild with the original: statically (signatures, bindings) and by running both.

Everything the tools write is game data (bytecode, decompiled HLSL, rebuilt bytecode). It goes to `.local\shaders\`,
which `.gitignore` covers, and must never be committed or uploaded. `extract.py` refuses an output folder inside
the repository that git does not ignore.

## The package, in one go

The renderer can use the game's shaders rebuilt as DXIL: `f4rhi_shaders.bin`, a file you make yourself from your own copy
of the game. It is optional: without it the game's own shaders are used, and the water keeps the game's look ("Water
waves" in Settings > Display does nothing then).

Needs:

- Fallout 4, version 1.10.163. Only `Data\Fallout4 - Shaders.ba2` is read; nothing in the game's folder is changed. The
  script stops if the archive is not the one of that version.
- Python 3.10 or newer on the path; no packages.
- The Windows 10/11 SDK with `fxc.exe`, `dxc.exe` and `dxil.dll` (it comes with Visual Studio 2022's C++ tools). The newest
  one installed is used; it must know shader model 6.5, which the script checks.
- Not needed: a C++ compiler, Git, a download, a graphics card. The game need not run.

From the root of the repository:

    powershell -ExecutionPolicy Bypass -File devtools\shaders\build_package.ps1 -Game "<your Fallout 4 folder>" -Work "<a new folder outside the repository>"

At the end it says where the package is (`f4rhi_shaders.bin` in the work folder; `-Out <file>` puts it elsewhere). **Copy it
beside `Fallout4.exe`, under that name.** Nothing has to be switched on. When it is in use, `f4rhi.log` has the line
`native: shader package <path>: 2013 entries, ...`. To go back, delete the file.

- Time: about one minute (measured: 0.9 minutes with `-Jobs 4` at idle priority on a processor with 16 threads).
- Size: the package 17.7 MB; the work folder about 210 MB, which can be deleted afterwards.
- What comes out: 2,013 shaders (512 vertex, 1,406 pixel, 95 compute), 6 of them water shaders with our edits. The 14 hull
  and domain shaders stay the game's own.
- The same SDK gives the same file, byte for byte. With dxc 1.9.2602.17 (SDK 10.0.26100) the line of `package.py` says
  `content 85eba709be41f5cc`, and that is the package version 1.2 was tested with. Another dxc may give other bytes; that has
  not been tried.
- The package and the work folder are made from the game's data. Do not commit, upload or share them.

What it runs, for doing it by hand (set `$env:F4SHADER_WORK` to the work folder first; without it the tools use
`.local\shaders`): `extract.py --game <folder>`, `pipeline.py decompile`, `pipeline.py compile`, `fwd.py write --families Water`,
`fwd.py compile`, `fwd.py static`, `package.py build --fwd fwd/dxil`. `--families Water` matters: `fwd.py` alone edits the effect
shaders too (`docs\port\rt_forward.md`), and they are not in the package of version 1.2. `named.py` and `mv.py` have no part in it.

Fallout Classic needs a second package: `docs\classic\BUILDING.md`.

## Run

The single steps, and the comparison of the rebuilt shaders with the originals (the package does not need it):

    python -I devtools\shaders\extract.py --game "<your Fallout 4 folder>"   # blobs\, manifest.json, unique.json
    python -I devtools\shaders\pipeline.py decompile         # hlsl\, meta\
    python -I devtools\shaders\pipeline.py compile           # fxc\, dxil\ (dxc -Od; + listing .txt)
    python -I devtools\shaders\pipeline.py failures          # classes of decompile / compile failures
    python -I devtools\shaders\verify.py static              # signatures and bindings, hull/domain pairs
    powershell -File devtools\shaders\harness\build.ps1      # .local\shaders\harness\f4shadertest.exe
    python -I devtools\shaders\verify.py cases --seeds 1-10                   # cases_main.txt, feeder\
    python -I devtools\shaders\verify.py tess --seeds 1-10                    # cases_tess.txt: hull + domain pairs
    python -I devtools\shaders\verify.py cases --seeds 1000-1004 --name special   # zeros, infinities, NaN, denormals
    python -I devtools\shaders\verify.py run --adapter WARP --timeout 30
    python -I devtools\shaders\verify.py run --adapter WARP --name tess --timeout 30
    python -I devtools\shaders\verify.py run --adapter WARP --name special --timeout 30
    python -I devtools\shaders\verify.py cases --seeds 2000-2019 --name weak --weak-only   # see below
    python -I devtools\shaders\verify.py run --adapter WARP --name weak --timeout 30
    python -I devtools\shaders\verify.py run --adapter NVIDIA --skip-lost-on WARP           # and --name tess / special / weak
    python -I devtools\shaders\verify.py run --adapter NVIDIA --label NVIDIA-bits --skip-lost-on WARP --abs 0 --rel 0
    python -I devtools\shaders\verify.py report              # the table and every failure class, per label

WARP goes first on purpose: a shader that never ends only costs a timeout there. On a hardware adapter it would
cause a driver reset that other programs using the GPU would feel. `--skip-lost-on WARP` leaves such cases out.
The whole sequence takes about three quarters of an hour (compiles under a minute with 24 jobs; 20,130 cases
about 5 minutes on either adapter).

Seeds choose the input strategy: below 1000, `seed % 5` (two with mixed-sign values, two in 0..1, one in
0.05..0.95); from 1000, one value in six is a special one; from 2000, values lie around the float constants
written in the shader itself (comparison and discard thresholds among them), for shaders whose output hardly
varied otherwise (`--weak-only` takes those with fewer than 10 distinct output values so far). Words `run` does
not know go to the harness: `--abs 0 --rel 0` makes the comparison bit for bit; give such a run its own
`--label`. Results of one label are merged over all its case sets.

A second dxc build with other flags, kept beside the first:

    $env:F4SHADER_DXC_FLAGS='-O3 -Gis'; $env:F4SHADER_DXIL_DIR='dxil_gis'
    python -I devtools\shaders\pipeline.py compile
    python -I devtools\shaders\verify.py cases --seeds 1-10 --name gis
    python -I devtools\shaders\verify.py run --adapter WARP --label WARP-gis --name gis --timeout 30
    python -I devtools\shaders\verify.py run --adapter NVIDIA --label NVIDIA-gis --name gis --skip-lost-on WARP-gis

Finding where a rebuild first differs from the original (one shader, one seed): `probe.py <name> s<seed>` returns
the intermediate registers of the original bytecode and of the rebuild and prints the first instructions whose
values differ bit for bit.

Named sources for the families later work edits: `named.py write`, `named.py check`, `named.py cases` (tables in
`names\`, their sources in `docs\port\shader_names.md`).

Needs: Python 3.10+, the Windows SDK (fxc.exe, dxc.exe with dxil.dll, d3dcompiler_47.dll), Visual Studio 2022
build tools for the harness. Nothing is downloaded and no third-party code is used.

## Files

| File | What |
| --- | --- |
| `build_package.ps1` | The package, in one go (above) |
| `extract.py` | Reads `Data\Fallout4 - Shaders.ba2` (BTDX GNRL archive, one file), walks `ShadersFX\Shaders011.fxp` with `devtools\shader_inventory.py` and writes one `.dxbc` per distinct blob plus the manifest. The package format and the loader functions it follows (0x142891450, 0x141d10580 ...) are in `docs\shader_inventory.md` |
| `dxbc.py` | DXBC container, signature chunks (also the DXIL container's ISG1 / OSG1 / PSG1) and the shader-model-5 token stream. As a script: opcode histogram over a folder |
| `decompile.py` | DXBC to HLSL |
| `pipeline.py` | Decompile and compile every blob; `state.json` keeps each step's result per blob |
| `verify.py` | Static comparison, harness cases, runs, report |
| `probe.py` | Cuts the original bytecode and the recovered HLSL after the same instruction and compares the register it wrote; also `checksum()` / `rebuild()` for DXBC containers |
| `names\` | Per family: the engine's names for constant-buffer parameters, textures and samplers (`*.json`), and `check_names.py`, which validates them against every shader |
| `named.py` | Applies the names to the recovered HLSL and checks that the result builds to the same code |
| `harness\` | `f4shadertest`: Direct3D 12 program that runs several builds of one shader on the same inputs and compares the outputs. Its own README has the case format |

Stable id of a record: `<family>_<stage>_<id as 8 hex digits>` (family = block name of the inventory; the id is
the key the game looks the shader up by). Distinct blobs are named by the MD5 of the bytecode; `unique.json`
lists the records that use each.

## What the decompiler produces

Instruction-level HLSL. The bytecode's registers are kept, so nothing the engine relies on moves:

- constant buffers: `cbuffer cbN : register(bN) { float4 cbN[rows]; }`, read as `cbN[row].xyz`;
- textures `tN`, samplers `sN` (comparison samplers as `SamplerComparisonState`), unordered-access views `uN`,
  structured buffers as `struct { uint w[stride / 4]; }`, raw buffers, thread-group shared memory `gN`;
- inputs and outputs: one struct field per signature element with the original semantic and index, in
  signature order; runs of small elements that fxc would otherwise have packed are declared as arrays again;
- one statement per instruction; `if` / `else`, `loop`, `switch`, `discard`, early `ret` map one to one;
- hull shaders: one function per phase, a patch-constant function that runs the fork and join phases, the
  tessellation attributes from the declarations; a hull shader without a control-point phase passes its
  control points through.

Types. Registers are untyped in the bytecode. Each component of each temporary is classified over the whole
shader: if an integer instruction ever writes or reads it, or a typeless `mov` / `movc` connects it to such a
component, it lives in `uint4 rNu`, otherwise in `float4 rN`. Float values in a `uint` variable go through
`asuint` / `asfloat` (bit casts). Integers are never kept in a float variable, for two reasons found the hard
way:

- fxc folds `asfloat(x & 1)` to zero (it treats the denormal as 0.0), which silently removed buffer loads and
  whole branches when temporaries were `float4` (51 rebuilt shaders had lost a binding that way);
- fxc's "race condition writing to shared resource" and "infinite loop" checks do not see through a bit cast to
  float and back (27 compute shaders did not compile).

Known limits of the output:

- It is not the original source: no names, no structure beyond the bytecode's, constants as numbers.
  Components reused for both floats and integers stay `uint` for their whole life (no live-range splitting),
  so `asfloat` / `asuint` noise remains.
- `pow(x, y)` appears as `exp2(log2(x) * y)`, `1 / sqrt(x)` as `rsqrt`, and so on: what fxc emitted.
- Instructions never seen in the shipped package are not implemented and stop the decompile with
  "unsupported": `sample_b`, `sample_c`, `ld_ms`, `umul` / `imul` high results, `bufinfo`, `sample_pos`,
  `sample_info`, `eval_*`, the double-precision set, geometry-shader instructions, interfaces, most atomics.
  `python -I devtools\shaders\dxbc.py .local\shaders\blobs` prints what the package uses.

## What is compared

Static (`verify.py static`), original against each rebuild:

- signatures: semantic name (case-insensitive), index, register, mask, component type, system value, in order,
  for input, output and patch-constant signatures; the "used" masks separately;
- bindings: constant buffers (register, rows), samplers (register, comparison or not), textures and
  unordered-access views (register, dimension, component type); structure strides for the fxc build only;
- hull / domain pairs with the same id: the hull shader's control-point output and patch-constant signature
  against the domain shader's inputs, within each build.

Execution (`verify.py cases` / `run`): see the docstring of `verify.py` and `harness\README.md`. A shader passes
when every seed matches the original within the tolerance (absolute 1e-4, relative 1e-3; NaN equals NaN;
integer outputs bit-exact). The report also says how many distinct values the original produced, because a
pixel shader that discards every pixel "matches" trivially.

Results: `docs\port\shaders_dxc.md`, last section.
