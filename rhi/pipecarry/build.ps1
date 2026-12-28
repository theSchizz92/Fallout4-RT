# Builds pipecarry.exe (pipecarry.cpp says what it does). Output: .local\pipecarry of the tree, or -Out
param([string]$Out = (Join-Path (Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))) '.local\pipecarry'))
$ErrorActionPreference = 'Stop'; $here = Split-Path -Parent $MyInvocation.MyCommand.Path; New-Item -ItemType Directory -Force $Out | Out-Null
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1; if (-not $vs) { throw 'Visual Studio C++ tools not found' }
cmd /c ('"' + $vs + '\VC\Auxiliary\Build\vcvars64.bat" >nul && cl /nologo /std:c++17 /O2 /MT /EHsc /W3 "' + $here + '\pipecarry.cpp" /Fo"' + $Out + '\\" /Fe"' + $Out + '\pipecarry.exe" /link d3d12.lib dxgi.lib d3d11.lib d3dcompiler.lib user32.lib') | Where-Object { $_ -match 'error|warning C4(1|2)44' }
if ($LASTEXITCODE -or -not (Test-Path (Join-Path $Out 'pipecarry.exe'))) { throw 'build failed' }; Get-Item (Join-Path $Out 'pipecarry.exe') | ForEach-Object { "$($_.FullName) $($_.Length)" }
