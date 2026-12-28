# Builds objid_test (objid_test.cpp) into .local\objid (ignored by git).
$ErrorActionPreference = 'Stop'; $here = Split-Path -Parent $MyInvocation.MyCommand.Path; $out = Join-Path $here '..\..\..\.local\objid'; New-Item -ItemType Directory -Force $out | Out-Null; $out = (Resolve-Path $out).Path
$dxc = (Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\dxc.exe" | Sort-Object FullName | Select-Object -Last 1).FullName; $src = Join-Path $here 'objid_test.hlsl'
foreach ($s in @(@('vs_6_0','VSMain','vs',0), @('hs_6_0','HSMain','hs',0), @('ds_6_0','DSMain','ds',0), @('ps_6_5','PSNumber','number',0), @('ps_6_5','PSGbuffer','g1',1), @('ps_6_5','PSGbuffer','g2',2), @('ps_6_5','PSGbuffer','g3',3), @('ps_6_5','PSDepth','d2',2), @('ps_6_5','PSDepth','d3',3), @('ps_6_5','PSGbuffer','g4',4), @('ps_6_5','PSDepth','d4',4))) {
    [string[]]$def = @(); if ($s[3]) { $def += "-DCOST=$($s[3])" }; & $dxc -nologo -T $s[0] -E $s[1] -O3 @def -Fo (Join-Path $out ($s[2] + '.dxil')) $src | Out-Null; if ($LASTEXITCODE) { throw "dxc failed on $($s[1]) $($s[3])" } }
Copy-Item $src $out -Force
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
cmd /c ('"' + $vs + '\VC\Auxiliary\Build\vcvars64.bat" >nul && cl /nologo /std:c++17 /O2 /MT /EHsc /W3 "' + $here + '\objid_test.cpp" /Fo"' + $out + '\\" /Fe"' + $out + '\objid_test.exe" /link d3d12.lib dxgi.lib d3dcompiler.lib dxguid.lib'); if ($LASTEXITCODE) { throw 'cl failed' }
