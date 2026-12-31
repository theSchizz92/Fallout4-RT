#!/usr/bin/env python3
"""Cross-build the ray tracing tests (rt_test, lights_test, refl_test) on Linux into rhi/out/rt.
Needs clang-cl, lld-link, dxc and an `xwin splat` folder (XWIN_DIR; default: cargo-xwin's cache).
The shader lists are read from rhi/rt/test/build.ps1 and build_refl.ps1, so they stay in one place."""
import os, re, shutil
from common import *
RT = ROOT + '/rhi/rt'; TEST = RT + '/test'; OUT = ROOT + '/rhi/out/rt'
os.makedirs(OUT, exist_ok=True)

seen = {}
for f in ('build.ps1', 'build_refl.ps1'):
    t = open(f'{TEST}/{f}', encoding='utf-8-sig').read()
    for m in re.finditer(r"@\('([^']+\.hlsl)', '(\w+)', '(\w+)', '(\w+\.h)'(?:, '(\w+)')?\)", t):
        s, e, v, h, p = m.groups(); seen[h] = dxc(f"{RT}/{s.replace(chr(92), '/')}", e, v, f'{OUT}/{h}', p or 'cs_6_5')
game = ''
for v in range(8):   # the variants of build.ps1's lights_test loop
    d = ['-D', 'DF_MODEL=0', '-D', 'DF_POINT'] + (['-D', 'DF_SPOT'] if v & 1 else []) + (['-D', 'DF_SPECULAR'] if v >> 1 else [])
    d += {2: ['-D', 'DF_IGNORE_ROUGHNESS'], 3: ['-D', 'DF_IGNORE_RIM']}.get(v >> 1, [])
    h = f'lights_test_game_ps_{v}.h'; seen[h] = dxc(ROOT + '/rhi/lighting/df_light.hlsl', 'main', f'kDfGame{v}', f'{OUT}/{h}', 'ps_6_0', d); game += f'#include "{h}"\n'
open(OUT + '/lights_test_game_ps.h', 'w').write(game)
batch(list(seen.values()), 'shaders')

CF = CL + ['/I' + OUT, *INC]
progs = {'rt_test': [TEST + '/rt_test.cpp', RT + '/rt_passes.cpp', RT + '/rt_restir_gi.cpp', RT + '/rt_cache.cpp', RT + '/rt_nrd.cpp'],
         'lights_test': [TEST + '/lights_test.cpp', RT + '/rt_passes.cpp', RT + '/rt_nrd.cpp'],
         'refl_test': [TEST + '/refl_test.cpp', RT + '/rt_reflect.cpp', RT + '/rt_rayregen.cpp', RT + '/rt_passes.cpp', RT + '/rt_nrd.cpp']}
obj = lambda s: f'{OUT}/{os.path.basename(s)[:-4]}.obj'
batch([CF + ['/Fo' + obj(s), '--', s] for s in sorted({s for v in progs.values() for s in v})], 'C++')
batch([['lld-link', '/nologo', '/subsystem:console', f'/out:{OUT}/{n}.exe', *map(obj, s), *LIBPATHS, 'd3d12.lib', 'dxgi.lib', 'dxguid.lib', 'd3dcompiler.lib'] for n, s in progs.items()], 'link')
