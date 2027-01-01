#!/usr/bin/env python3
"""Cross-build rhi/out/f4rhi.dll on Linux: rhi/build.ps1 without Visual Studio. Shader lists are read from that script.
FFX_SDK: AMD's FidelityFX SDK (default ~/src/FidelityFX-SDK; without it the DLL has no FSR). DLSS_SDK: folder with the NGX headers and library (default ~/src/DLSS-sdk). NRD, NvAPI and XeSS are left out. The GGX lighting
table goes in when .local/ggx/table/ggx_table.h exists."""
import os, re, shutil, subprocess
from common import *
R = ROOT + '/rhi'; OUT = R + '/out'; FFX = os.environ.get('FFX_SDK', os.path.expanduser('~/src/FidelityFX-SDK')) + '/Kits/FidelityFX'; SDK = os.environ.get('DLSS_SDK', os.path.expanduser('~/src/DLSS-sdk'))
for d in ('', '/rt', '/dlss', '/cull', '/upscale', '/obj'): os.makedirs(OUT + d, exist_ok=True)
ps = open(R + '/build.ps1', encoding='utf-8-sig').read(); fwd = lambda s: s.replace('\\', '/'); cmds = []
for m in re.finditer(r"-T (\w+) -E (\w+) -O3(?: -D(\w+))? -Vn (\w+) -Fh \(Join-Path \$(out|dlssOut|upOut) '([^']+)'\) \(Join-Path \$here '([^']+)'\)", ps):
    prof, entry, define, var, d, hdr, src = m.groups(); cmds.append(dxc(f'{R}/{fwd(src)}', entry, var, OUT + {'out': '/', 'dlssOut': '/dlss/', 'upOut': '/upscale/'}[d] + hdr, prof, ['-D', define] if define else []))
for m in re.finditer(r"@\('(rt_\w+\.hlsl)', '(\w+)', '(\w+)', '(\w+\.h)'\)", ps):
    s, e, v, h = m.groups(); cmds.append(dxc(f'{R}/rt/{s}', e, v, f'{OUT}/rt/{h}', 'cs_6_5'))
for m in re.finditer(r"@\('(cull_\w+\.hlsl)', '(\w+)', '(\w+\.h)', '(\w+)'\)", ps):
    s, v, h, d = m.groups(); cmds.append(dxc(f'{R}/cull/{s}', 'main', v, f'{OUT}/cull/{h}', 'cs_6_0', ['-D', d]))
batch(cmds, 'shaders')
open(OUT + '/build_id.h', 'w').write('#define F4RHI_COMMIT "%s"\n' % re.sub('^(?=.)', 'commit ', subprocess.run(['git', '-C', ROOT, 'rev-parse', '--short=8', 'HEAD'], capture_output=True, text=True).stdout.strip()))   # named in f4rhi.log, as rhi/build.ps1 does
open(OUT + '/godrays_hlsli.h', 'w').write('static const char kGodraysHlsli[] = R"f4rhi(\n' + open(R + '/rt/rt_godrays.hlsli').read() + ')f4rhi";\n')
open(OUT + '/fog_hlsli.h', 'w').write('static const char kFogHlsli[] = R"f4rhi(\n' + open(R + '/rt/rt_fog.hlsli').read() + ')f4rhi";\n')
ggx = ROOT + '/.local/ggx/table'; print('GGX lighting table:', 'built in' if os.path.exists(ggx + '/ggx_table.h') else 'NOT built in')
src = re.findall(r'\$here \+ \'\\([\w\\]+\.cpp)"', ps[ps.index('$dll ='):ps.index('cmd /c $dll')]) or []
src = [f'{R}/{fwd(s)}' for s in src]; assert len(src) > 8, src
inc = ['/I' + p for p in (SDK + '/include', FFX, ggx, OUT + '/rt', OUT + '/cull', OUT + '/dlss', OUT + '/upscale')]
if os.path.exists(FFX + '/upscalers/include/ffx_upscale.h'): inc.append('/DF4UP_FSR')
obj = lambda s: f'{OUT}/obj/{os.path.basename(s)[:-4]}.obj'
# /EHa, not /EHsc: the module's __try blocks guard plain memory reads, and clang-cl only catches those faults with /EHa (tested:
# with /EHsc, and with -fasync-exceptions alone, the process dies). -msse4.1: hitch/fast_inflate.h and native/n11_draw.h use
# such instructions unguarded.
CF = [f for f in CL if f != '/EHsc'] + ['/EHa', '-msse4.1']
batch([CF + inc + INC + ['/Fo' + obj(s), '--', s] for s in src], 'C++')
for d in LIBPATHS:   # "#pragma comment(lib, "Synchronization.lib")": the file's name is in lower case, which matters here
    f = d[9:] + '/synchronization.lib'; link = OUT + '/obj/Synchronization.lib'
    if os.path.exists(f) and not os.path.lexists(link): os.symlink(f, link)
batch([['lld-link', '/nologo', '/dll', f'/libpath:{OUT}/obj', f'/map:{OUT}/f4rhi.map', f'/out:{OUT}/f4rhi.dll', *map(obj, src), *LIBPATHS, 'd3d11.lib', 'd3d12.lib', 'dxgi.lib', 'dxguid.lib', 'user32.lib',
        'advapi32.lib', 'd3dcompiler.lib', SDK + '/lib/Windows_x86_64/x64/nvsdk_ngx_s.lib']], 'link')
print(f'{OUT}/f4rhi.dll', os.path.getsize(OUT + '/f4rhi.dll'), 'bytes')
batch([CL + INC + [f'/Fo{OUT}/obj/test_harness.obj', '--', R + '/test_harness.cpp']], 'test harness')
batch([['lld-link', '/nologo', '/subsystem:console', f'/out:{OUT}/f4rhi_test.exe', f'{OUT}/obj/test_harness.obj', *LIBPATHS, 'd3d11.lib', 'dxgi.lib', 'dxguid.lib', 'user32.lib', 'gdi32.lib']], 'test harness link')
batch([CF + INC + [f'/Fo{OUT}/obj/native_test.obj', '--', R + '/native_test.cpp']], 'native test')   # the Direct3D 11 layer's suite: no window
batch([['lld-link', '/nologo', '/subsystem:console', f'/out:{OUT}/native_test.exe', f'{OUT}/obj/native_test.obj', *LIBPATHS, 'd3d12.lib', 'dxgi.lib', 'dxguid.lib', 'd3d11.lib', 'd3dcompiler.lib', 'dbghelp.lib', 'user32.lib']], 'native test link')
if os.path.isdir(FFX + '/signedbin'):   # what FSR needs beside the program (rhi/out is ignored by git)
    for d in ('loader', 'upscaler'): shutil.copyfile(f'{FFX}/signedbin/amd_fidelityfx_{d}_dx12.dll', f'{OUT}/amd_fidelityfx_{d}_dx12.dll')
