# Puts the download together: one folder with Install.cmd, files\ (what goes beside Fallout4.exe), tools\ (setup.ps1 and what makes the shaders) and LICENCES.txt.
# Everything named here is a file of ours or one its maker allows to be passed on inside a program. Nothing of the game goes in.
#   -Python   the folder of Python's embeddable package for Windows x64 (python.org)     -Dxc   the folder with dxc.exe and dxcompiler.dll (Microsoft's DirectX Shader Compiler)
#   -Dlss     the DLSS SDK     -Fsr   folder with the signed amd_fidelityfx_*.dll (optional)     -Xess   folder with libxess.dll (optional)     -Agility   the Agility SDK's folder with D3D12Core.dll for x64 (optional; installed on Windows 10 only)     -Licence   more licence texts, each as 'whose it is=file'
param([Parameter(Mandatory)][string]$Out, [Parameter(Mandatory)][string]$Python, [Parameter(Mandatory)][string]$Dxc, [string]$Dlss = 'C:\F4Toolchain\DLSS', [string]$Fsr = '', [string]$Xess = '', [string]$Agility = '', [string[]]$Licence = @(), [string]$Zip = '')
$ErrorActionPreference = 'Stop'; $rhi = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path); $root = Split-Path -Parent $rhi
if (Test-Path -LiteralPath $Out) { throw "$Out is there already: name a new folder" }
$t = "$Out\tools"; New-Item -ItemType Directory -Force "$Out\files", "$t\python", "$t\dxc", "$t\devtools\shaders", "$t\rhi\fwd" | Out-Null
Copy-Item "$rhi\out\f4rhi.dll", "$rhi\out\loader\X3DAudio1_7.dll" "$Out\files"
Copy-Item "$Dlss\lib\Windows_x86_64\rel\nvngx_dlss.dll", "$Dlss\lib\Windows_x86_64\rel\nvngx_dlssd.dll", "$Dlss\lib\Windows_x86_64\rel\nvngx_dlssg.dll" "$Out\files"
if ($Fsr) { Copy-Item "$Fsr\amd_fidelityfx_loader_dx12.dll", "$Fsr\amd_fidelityfx_upscaler_dx12.dll", "$Fsr\amd_fidelityfx_denoiser_dx12.dll" "$Out\files" }
if ($Xess) { Copy-Item "$Xess\libxess.dll" "$Out\files" }
if ($Agility) { New-Item -ItemType Directory "$Out\files\D3D12" | Out-Null; Copy-Item "$Agility\D3D12Core.dll" "$Out\files\D3D12" }
foreach ($d in Get-ChildItem "$Out\files\nvngx_*.dll", "$Out\files\amd_*.dll", "$Out\files\libxess.dll", "$Out\files\D3D12\D3D12Core.dll" -ErrorAction SilentlyContinue) { $s = Get-AuthenticodeSignature -LiteralPath $d.FullName; if ($s.Status -ne 'Valid') { throw "$($d.Name) is not signed by its maker: $($s.Status)" } }
Copy-Item "$Python\*" "$t\python" -Recurse; Copy-Item "$Dxc\dxc.exe", "$Dxc\dxcompiler.dll" "$t\dxc"   # (not dxil.dll: this compiler checks and signs by itself since 1.8.2505, and the shaders come out the same without it)
foreach ($n in 'extract', 'pipeline', 'decompile', 'dxbc', 'fwd', 'package', 'sdk', 'verify', 'mv', 'named') { Copy-Item "$root\devtools\shaders\$n.py" "$t\devtools\shaders" }
New-Item -ItemType Directory "$t\devtools\psoscan" | Out-Null; Copy-Item "$root\devtools\pso_scan.py" "$t\devtools"; Copy-Item "$root\devtools\psoscan\*.py", "$root\devtools\psoscan\seen.tsv" "$t\devtools\psoscan"
Copy-Item "$root\devtools\shader_inventory.py" "$t\devtools"; Copy-Item "$rhi\fwd\*.hlsli" "$t\rhi\fwd"
Copy-Item "$rhi\setup\setup.ps1" $t; Copy-Item "$rhi\setup\Install.cmd", "$rhi\setup\README.txt" $Out
$version = [regex]::Match([IO.File]::ReadAllText("$rhi\version.h"), '#define F4RHI_VERSION "([^"]+)"').Groups[1].Value; [IO.File]::WriteAllText("$t\version.txt", "$version`r`n")
$names = @{ "$root\LICENSE-f4rhi.md" = 'Fallout 4 RT (f4rhi.dll, X3DAudio1_7.dll, the setup and the shader tools; the code that changes the running game is from Afterglow, https://github.com/local-ai-demon/afterglow)'; "$Dlss\LICENSE.txt" = 'NVIDIA DLSS (nvngx_dlss.dll, nvngx_dlssd.dll, nvngx_dlssg.dll). This software contains source code provided by NVIDIA Corporation' }
foreach ($l in $Licence) { $k, $f = $l.Split('=', 2); $names[$f] = $k }; $texts = @("$root\LICENSE-f4rhi.md", "$Dlss\LICENSE.txt") + @($Licence | ForEach-Object { $_.Split('=', 2)[1] }); [IO.File]::WriteAllText("$Out\LICENCES.txt", (($texts | ForEach-Object { "===== $_ =====`r`n".Replace("$_", $(if ($names[$_]) { $names[$_] } else { Split-Path -Leaf $_ })) + ([IO.File]::ReadAllText($_) -replace "`r?`n", "`r`n") + "`r`n`r`n" }) -join ''))
& "$t\python\python.exe" -I -B -c 'import sys; sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[2]); import extract, pipeline, fwd, package, psoscan.auto' "$t\devtools\shaders" "$t\devtools"; if ($LASTEXITCODE) { throw 'the shader tools do not load from the folder: is one missing from the list?' }
foreach ($n in 'f4rhi.dll', 'X3DAudio1_7.dll') { $b = [IO.File]::ReadAllBytes("$Out\files\$n"); foreach ($e in [Text.Encoding]::ASCII, [Text.Encoding]::Unicode) { if ($e.GetString($b) -match '(?i)[a-z]:\\users\\[^\0]{0,40}') { throw "$n has a private path in it: $($Matches[0])" } } }
if ($Zip) { Compress-Archive -Path $Out -DestinationPath $Zip -CompressionLevel Optimal -Force; '{0}: {1:0} MB, {2}' -f $Zip, ((Get-Item -LiteralPath $Zip).Length / 1MB), (Get-FileHash -LiteralPath $Zip).Hash.ToLowerInvariant() }
$all = Get-ChildItem $Out -Recurse -File; '{0}: {1} files, {2:0} MB' -f $Out, $all.Count, (($all | Measure-Object Length -Sum).Sum / 1MB)
