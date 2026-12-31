# Builds the ray tracing passes' shaders (rhi\rt\*.hlsl, dxc, cs_6_5) into headers and the standalone test program
# into rhi\out\rt\. Toolchain as rhi\build.ps1: Visual Studio 2022 x64, dxc from the Windows SDK.
# -Run also runs the test from the repository root (pictures go to .local\rt_test\). Everything is at 3840 x 2160, the
# project's baseline (rt_test.exe [folder] [-size W H] [-render RW RH] [-jitter] [-time] [-scale] [-transmit] [-nrd] [-combined]).
# -Nrd builds NVIDIA's NRD in (rhi\rt\rt_nrd.cpp; docs\port\rt_nrd.md): the SDK's sources at -NrdSdk, the library
# rhi\rt\nrd\build_nrd.ps1 made at -NrdLib\NRD.lib, or, when that is not there, the stand-in rhi\rt\test\nrd_mock.cpp
# (which tests the wrapper, not denoising). With -Run the comparison rt_test.exe -nrd is run too, at 3840 x 2160 and
# at 2560 x 1440 drawn into the corner of 3840 x 2160 textures with a jittered G-buffer (the game under DLSS quality).
param([switch]$Run, [switch]$Nrd, [string]$NrdSdk = 'C:\F4Toolchain\nrd', [string]$NrdLib = 'C:\F4Toolchain\nrd_build')
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$rt = Split-Path -Parent $here
$root = Split-Path -Parent (Split-Path -Parent $rt)
$out = Join-Path $root 'rhi\out\rt'; New-Item -ItemType Directory -Force $out | Out-Null
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
if (-not $vs) { throw 'Visual Studio C++ tools not found' }
. (Join-Path $here '..\..\..\devtools\find_sdk.ps1')
$dxc = Find-SdkTool 'dxc.exe'
if (-not $dxc) { throw 'dxc.exe not found in the Windows SDK' }
. (Join-Path $rt 'one_query.ps1')

# file, entry point, name of the array and of the header
$shaders = @(
    @('rt_prep.hlsl', 'main', 'kRtPrepCs', 'rt_prep_cs.h'),
    @('rt_shadow.hlsl', 'main', 'kRtShadowCs', 'rt_shadow_cs.h'),
    @('rt_gi.hlsl', 'trace', 'kRtGiTraceCs', 'rt_gi_trace_cs.h'),
    @('rt_gi.hlsl', 'upsample', 'kRtGiUpsampleCs', 'rt_gi_upsample_cs.h'),
    @('rt_gi.hlsl', 'downsample', 'kRtGiDownsampleCs', 'rt_gi_downsample_cs.h'),
    @('rt_denoise.hlsl', 'temporal', 'kRtTemporalCs', 'rt_temporal_cs.h'), @('rt_denoise.hlsl', 'spots_give', 'kRtSpotsGiveCs', 'rt_spots_give_cs.h'), @('rt_denoise.hlsl', 'spots_take', 'kRtSpotsTakeCs', 'rt_spots_take_cs.h'),
    @('rt_denoise.hlsl', 'atrous', 'kRtAtrousCs', 'rt_atrous_cs.h'), @('rt_denoise.hlsl', 'change', 'kRtChangeCs', 'rt_change_cs.h'), @('rt_denoise.hlsl', 'level_blocks', 'kRtLevelBlocksCs', 'rt_level_blocks_cs.h'), @('rt_denoise.hlsl', 'level', 'kRtLevelCs', 'rt_level_cs.h'), @('rt_denoise.hlsl', 'level_steady', 'kRtSteadyCs', 'rt_steady_cs.h'),
    @('rt_lights.hlsl', 'trace', 'kRtLightsTraceCs', 'rt_lights_trace_cs.h'),
    @('rt_lights.hlsl', 'accumulate', 'kRtLightsAccumulateCs', 'rt_lights_accumulate_cs.h'),
    @('rt_lights.hlsl', 'resolve', 'kRtLightsResolveCs', 'rt_lights_resolve_cs.h'),
    @('rt_lights.hlsl', 'down', 'kRtLightsDownCs', 'rt_lights_down_cs.h'),
    @('rt_restir_gi.hlsl', 'rg_prep', 'kRtRestirPrepCs', 'rt_restir_prep_cs.h'), @('rt_restir_gi.hlsl', 'rg_sample', 'kRtRestirSampleCs', 'rt_restir_sample_cs.h'),
    @('rt_restir_gi.hlsl', 'rg_spatial', 'kRtRestirSpatialCs', 'rt_restir_spatial_cs.h'), @('rt_restir_gi.hlsl', 'rg_upsample', 'kRtRestirUpsampleCs', 'rt_restir_upsample_cs.h'),
    @('rt_cache.hlsl', 'cache_update', 'kRtCacheUpdateCs', 'rt_cache_update_cs.h'),
    @('test\bounce_test.hlsl', 'pathref', 'kBounceTestPathrefCs', 'bounce_test_pathref_cs.h'),
    @('test\restir_test.hlsl', 'gbuffer_jitter', 'kRestirTestGbufferCs', 'restir_test_gbuffer_cs.h'),
    @('rt_lights.hlsl', 'census', 'kRtLightsCensusCs', 'rt_lights_census_cs.h'),
    @('test\rt_test.hlsl', 'gbuffer', 'kRtTestGbufferCs', 'rt_test_gbuffer_cs.h'),
    @('test\rt_test.hlsl', 'composite', 'kRtTestCompositeCs', 'rt_test_composite_cs.h'),
    @('test\rt_test.hlsl', 'godrays', 'kRtTestGodraysCs', 'rt_test_godrays_cs.h'),
    @('test\rt_test.hlsl', 'godrays_apply', 'kRtTestGodraysApplyCs', 'rt_test_godrays_apply_cs.h'),
    @('test\lights_test.hlsl', 'gbuffer', 'kLtGbufferCs', 'lights_test_gbuffer_cs.h'),
    @('test\lights_test.hlsl', 'gbuffer2', 'kLtGbuffer2Cs', 'lights_test_gbuffer2_cs.h'),
    @('test\lights_test.hlsl', 'reference', 'kLtReferenceCs', 'lights_test_reference_cs.h'),
    @('test\lights_test.hlsl', 'garbage', 'kLtGarbageCs', 'lights_test_garbage_cs.h'),
    @('test\lights_test.hlsl', 'fullscreen', 'kLtFullscreenVs', 'lights_test_fullscreen_vs.h', 'vs_6_5'))
foreach ($s in $shaders) {
    $profile = if ($s.Count -gt 4) { $s[4] } else { 'cs_6_5' }
    $one = @(OneQuery $s[3])
    & $dxc.FullName -nologo -T $profile -E $s[1] -O3 @one -Vn $s[2] -Fh (Join-Path $out $s[3]) (Join-Path $rt $s[0]) | Out-Null
    if ($LASTEXITCODE) { throw "dxc failed on $($s[0]) $($s[1]) ($LASTEXITCODE)" }
}

# lights_test: the game's own lamp pixel shader (rhi\lighting\df_light.hlsl, the parity build DF_MODEL 0) in the 8 variants
# the test draws: bit 0 spot; bits 1..2: 0 no specular, 1 specular, 2 + ignore roughness, 3 + ignore rim. One header.
$game = ''
for ($v = 0; $v -lt 8; $v++) {
    $defs = @('-D', 'DF_MODEL=0', '-D', 'DF_POINT'); if ($v -band 1) { $defs += @('-D', 'DF_SPOT') }
    if ($v -shr 1) { $defs += @('-D', 'DF_SPECULAR') }; if (($v -shr 1) -eq 2) { $defs += @('-D', 'DF_IGNORE_ROUGHNESS') }; if (($v -shr 1) -eq 3) { $defs += @('-D', 'DF_IGNORE_RIM') }
    $h = Join-Path $out "lights_test_game_ps_$v.h"
    & $dxc.FullName -nologo -T ps_6_0 -E main -O3 @defs -Vn "kDfGame$v" -Fh $h (Join-Path $root 'rhi\lighting\df_light.hlsl') | Out-Null
    if ($LASTEXITCODE) { throw "dxc failed on df_light.hlsl variant $v ($LASTEXITCODE)" }
    $game += "#include `"lights_test_game_ps_$v.h`"`n"
}
[IO.File]::WriteAllText((Join-Path $out 'lights_test_game_ps.h'), $game)

$vars = '"' + $vs + '\VC\Auxiliary\Build\vcvars64.bat" >nul'
$nrdArgs = ''; $nrdLink = ''; $nrdSrc = ''
if ($Nrd) {
    $cfgDir = & (Join-Path $rt 'nrd\prepare.ps1') -Out $out -Sdk $NrdSdk -Lib $NrdLib
    $nrdArgs = ' /DF4RHI_NRD /I"' + $NrdSdk + '\Include"'
    $lib = Join-Path $NrdLib 'NRD.lib'
    if (Test-Path $lib) { $nrdLink = ' "' + $lib + '"'; Write-Host "NRD: the library at $lib" }
    else {
        Write-Host "NRD: no library at $lib; building the stand-in (rhi\rt\test\nrd_mock.cpp): the wrapper is tested, denoising is not"
        foreach ($s in @(@('temporal', '0', 'kMockTemporal0Cs', 'nrd_mock_temporal0_cs.h'), @('temporal', '1', 'kMockTemporal1Cs', 'nrd_mock_temporal1_cs.h'), @('temporal', '2', 'kMockTemporal2Cs', 'nrd_mock_temporal2_cs.h'),
                             @('blur', '0', 'kMockBlur0Cs', 'nrd_mock_blur0_cs.h'), @('blur', '1', 'kMockBlur1Cs', 'nrd_mock_blur1_cs.h'), @('blur', '2', 'kMockBlur2Cs', 'nrd_mock_blur2_cs.h'), @('tiles', '0', 'kMockTilesCs', 'nrd_mock_tiles_cs.h'))) {
            & $dxc.FullName -nologo -T cs_6_5 -E $s[0] -O3 -D "KIND=$($s[1])" -I (Join-Path $NrdSdk 'Shaders') -I $cfgDir -Vn $s[2] -Fh (Join-Path $out $s[3]) (Join-Path $here 'nrd_mock.hlsl') | Out-Null
            if ($LASTEXITCODE) { throw "dxc failed on nrd_mock.hlsl $($s[0]) KIND=$($s[1]) ($LASTEXITCODE)" }
        }
        $nrdArgs += ' /DRTNRD_MOCK'; $nrdSrc = ' "' + $here + '\nrd_mock.cpp"'
    }
}
$cl = $vars + ' && cl /nologo /std:c++17 /O2 /MT /EHsc /W4 /D_CRT_SECURE_NO_WARNINGS /I"' + $out + '"' + $nrdArgs + ' "' + $here + '\rt_test.cpp" "' + $rt + '\rt_passes.cpp" "' + $rt + '\rt_restir_gi.cpp" "' + $rt + '\rt_cache.cpp" "' + $rt + '\rt_nrd.cpp"' + $nrdSrc + ' /Fo"' + $out + '\\" /Fe"' + $out +
      '\rt_test.exe" /link /DEBUG:NONE d3d12.lib dxgi.lib' + $nrdLink
cmd /c $cl
if ($LASTEXITCODE) { throw "build failed ($LASTEXITCODE)" }
$cl = $vars + ' && cl /nologo /std:c++17 /O2 /MT /EHsc /W4 /wd4505 /D_CRT_SECURE_NO_WARNINGS /I"' + $out + '" "' + $here + '\lights_test.cpp" "' + $rt + '\rt_passes.cpp" "' + $rt + '\rt_nrd.cpp" /Fo"' + $out + '\\" /Fe"' + $out +
      '\lights_test.exe" /link /DEBUG:NONE d3d12.lib dxgi.lib d3dcompiler.lib'
cmd /c $cl
if ($LASTEXITCODE) { throw "build of lights_test failed ($LASTEXITCODE)" }
if (Test-Path (Join-Path $root 'rhi\out\godrays_cs.h')) {   # (rhi\build.ps1 has made the DLL's own shaders)
    $cl = $vars + ' && cl /nologo /std:c++17 /O2 /MT /EHsc /W4 /D_CRT_SECURE_NO_WARNINGS "' + $here + '\shafts_test.cpp" /Fo"' + $out + '\\" /Fe"' + $out + '\shafts_test.exe" /link /DEBUG:NONE d3d12.lib dxgi.lib user32.lib'
    cmd /c $cl
    if ($LASTEXITCODE) { throw "build of shafts_test failed ($LASTEXITCODE)" }
}
if ($Run) { Push-Location $root; try { & (Join-Path $out 'rt_test.exe'); if ($LASTEXITCODE) { throw "rt_test failed ($LASTEXITCODE)" }
    & (Join-Path $out 'rt_test.exe') -scale; if ($LASTEXITCODE) { throw "rt_test -scale failed ($LASTEXITCODE)" }   # render scale and jitter (rt_test_scale.inl; docs\port\rt_scale.md)
    & (Join-Path $out 'rt_test.exe') .local\rt_test_transmit -transmit; if ($LASTEXITCODE) { throw "rt_test -transmit failed ($LASTEXITCODE)" }   # light through thin surfaces (rt_test_transmit.inl; docs\port\rt_transmission.md)
    & (Join-Path $out 'rt_test.exe') .local\rt_test_transmit_dlss -transmit -render 2561 1440; if ($LASTEXITCODE) { throw "rt_test -transmit (2561 x 1440 inside 3840 x 2160) failed ($LASTEXITCODE)" }
    & (Join-Path $out 'rt_test.exe') .local\rt_test_contact -contact; if ($LASTEXITCODE) { throw "rt_test -contact failed ($LASTEXITCODE)" }   # F4RHI_CONTACTSHADOWS (rt_test_contact.inl)
    & (Join-Path $out 'rt_test.exe') .local\rt_test_contact_dlss -contact -render 2561 1440; if ($LASTEXITCODE) { throw "rt_test -contact (2561 x 1440 inside 3840 x 2160) failed ($LASTEXITCODE)" }
    & (Join-Path $out 'rt_test.exe') -time; if ($LASTEXITCODE) { throw "rt_test -time failed ($LASTEXITCODE)" }
    & (Join-Path $out 'rt_test.exe') -render 2560 1440 -time; if ($LASTEXITCODE) { throw "rt_test -time failed ($LASTEXITCODE)" }
    & (Join-Path $out 'lights_test.exe'); if ($LASTEXITCODE) { throw "lights_test failed ($LASTEXITCODE)" }   # the 3840 x 2160 picture at DLSS quality: the top-left 2560 x 1440 of 3840 x 2160 targets
    & (Join-Path $out 'lights_test.exe') .local\lights_test_4k -size 3840 2160 -target 3840 2160; if ($LASTEXITCODE) { throw "lights_test at 3840 x 2160 failed ($LASTEXITCODE)" }
    if ($Nrd) { & (Join-Path $out 'rt_test.exe') -nrd; if ($LASTEXITCODE) { throw "rt_test -nrd failed ($LASTEXITCODE)" }
        & (Join-Path $out 'rt_test.exe') .local\rt_test_dlss -render 2560 1440 -jitter -nrd; if ($LASTEXITCODE) { throw "rt_test -nrd (2560 x 1440 inside 3840 x 2160) failed ($LASTEXITCODE)" } } } finally { Pop-Location } }
# (the table of docs\port\integration_w3.md, own denoiser against NRD under jitter and bump-mapped normals, is rt_test.exe -combined: a measurement of some minutes, run by hand)
