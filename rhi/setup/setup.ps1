# Fallout 4 RT: puts the renderer into your game folder, or takes it out again.
#
#   Without parameters it opens a window. Without the window:
#   powershell -ExecutionPolicy Bypass -File setup.ps1 -Do install|remove -Game "D:\Games\Fallout 4"
#
# What it does: checks the game's version; makes f4rhi_shaders.bin out of your own game's shaders (about half a minute to two
# minutes, no internet); copies the files of the folder "files" beside Fallout4.exe. Fallout4.exe and your settings are not changed.
# It also lists which shader combinations your game and mods can ask for (f4rhi_pso_plan.bin), so that the first start prepares them behind a bar
# instead of stuttering later. If one step fails, everything is put back as it was. "Remove" deletes only what this setup copied and has not been changed since.
param([ValidateSet('', 'install', 'remove')][string]$Do = '', [string]$Game = '', [string]$Records = "$env:LOCALAPPDATA\Fallout4-RT", [string]$Talk = '', [switch]$Look)
$ErrorActionPreference = 'Stop'
$tools = Split-Path -Parent $MyInvocation.MyCommand.Path; $files = Join-Path (Split-Path -Parent $tools) 'files'
# The versions of the game the renderer runs in: how many shaders each has and the checksum of its shader package. Stamp: the exe's own time stamp, where the renderer knows that one exe only (rhi\game.h)
$known = [ordered]@{ '1.10.163.0' = @{ Count = 2013; Package = 'b8ddf1ce40d90636104f5b54f2f0b307'; Stamp = 0 }; '1.11.240.0' = @{ Count = 2016; Package = '83c71550525a5ca952ba711c06f48679'; Stamp = 0x6a727fcc } }
$runs = 'The renderer runs in version 1.10.163 and in version 1.11.240.'; $shaders = 'f4rhi_shaders.bin'; $plan = 'f4rhi_pso_plan.bin'; $loader = 'X3DAudio1_7.dll'; $other = 'X3DAudio1_7_mod.dll'; $core = 'D3D12\D3D12Core.dll'
$release = if (Test-Path "$tools\version.txt") { (Get-Content "$tools\version.txt" -TotalCount 1).Trim() } else { 'test' }

function Tell([int]$Percent, [string]$Text) { $line = "$Percent|$Text"; if ($Talk) { [IO.File]::AppendAllText($Talk, "$line`n") } else { $line } }
function Get-Hash([string]$Path) { (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash }
function Get-Version([string]$Folder) { $exe = [IO.Path]::Combine($Folder, 'Fallout4.exe'); if (Test-Path -LiteralPath $exe) { $v = (Get-Item -LiteralPath $exe).VersionInfo; '{0}.{1}.{2}.{3}' -f $v.FileMajorPart, $v.FileMinorPart, $v.FileBuildPart, $v.FilePrivatePart } }
function Get-Stamp([string]$Folder) { $f = [IO.File]::Open([IO.Path]::Combine($Folder, 'Fallout4.exe'), 'Open', 'Read', 'ReadWrite'); try { $h = New-Object byte[] 4096; [void]$f.Read($h, 0, 4096); [BitConverter]::ToUInt32($h, [BitConverter]::ToInt32($h, 60) + 8) } finally { $f.Dispose() } }
function Get-Record([string]$Folder) {   # one record for each game folder
    $sha = [Security.Cryptography.SHA256]::Create(); $id = [BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($Folder.ToUpperInvariant()))).Replace('-', '').Substring(0, 16)
    Join-Path $Records "installed_$id.txt"
}
function Read-Record([string]$Path) { $r = @{}; if (Test-Path -LiteralPath $Path) { foreach ($l in [IO.File]::ReadAllLines($Path)) { $p = $l.Split('|'); if ($p.Count -eq 2) { $r[$p[1]] = $p[0] } } }; $r }
function Find-Games {   # Steam, GOG and the old disc version, the supported versions first
    $found = @(); $steam = (Get-ItemProperty 'HKCU:\Software\Valve\Steam' -ErrorAction SilentlyContinue).SteamPath
    if ($steam) { $libs = @($steam); $list = [IO.Path]::Combine($steam, 'steamapps\libraryfolders.vdf')   # (not Join-Path here: it fails for a drive that is gone, and Steam goes on listing those)
        if (Test-Path -LiteralPath $list) { $libs += [regex]::Matches([IO.File]::ReadAllText($list), '"path"\s+"([^"]+)"') | ForEach-Object { $_.Groups[1].Value.Replace('\\', '\') } }
        $found += $libs | ForEach-Object { [IO.Path]::Combine($_, 'steamapps\common\Fallout 4') } }
    foreach ($k in 'HKLM:\SOFTWARE\WOW6432Node\GOG.com\Games\1998527297', 'HKLM:\SOFTWARE\WOW6432Node\Bethesda Softworks\Fallout4') {
        $p = Get-ItemProperty $k -ErrorAction SilentlyContinue; foreach ($n in 'path', 'installed path') { if ($p.$n) { $found += $p.$n } } }
    $found = @($found | ForEach-Object { $_.Replace('/', '\').TrimEnd('\') } | Where-Object { try { Get-Version $_ } catch {} } | Select-Object -Unique)
    @($found | Where-Object { $known.Contains((Get-Version $_)) }) + @($found | Where-Object { -not $known.Contains((Get-Version $_)) })
}
function Test-Folder([string]$Folder) {   # throws a sentence for the player
    if (-not $Folder -or -not (Test-Path -LiteralPath ([IO.Path]::Combine($Folder, 'Fallout4.exe')))) { throw 'There is no Fallout4.exe in this folder. Choose the folder that has Fallout4.exe in it.' }
    if (Get-Process Fallout4, Fallout4Launcher -ErrorAction SilentlyContinue) { throw 'Fallout 4 or its launcher is running. Close it, then try again.' }
    try { $probe = Join-Path $Folder ('f4rt_' + [guid]::NewGuid().ToString('N')); [IO.File]::WriteAllText($probe, ''); [IO.File]::Delete($probe) }
    catch { throw 'Windows does not let this setup write into the game folder. Close this window, right-click Install.cmd and choose "Run as administrator".' }
}
function Invoke-Shaders([string]$Work, [string]$Version) {   # your game's shaders for Direct3D 12: the same tools and the same file as in a build from the source
    $of = $known[$Version]; $python = Join-Path $tools 'python\python.exe'; $scripts = Join-Path $tools 'devtools\shaders'
    foreach ($n in @(Get-ChildItem Env: | Where-Object { $_.Name -like 'F4SHADER_*' -or $_.Name -like 'PYTHON*' })) { Remove-Item "env:$($n.Name)" }
    $env:F4SHADER_WORK = $Work; $env:F4_DXC = Join-Path $tools 'dxc\dxc.exe'; $jobs = [Math]::Max(1, [Environment]::ProcessorCount - 2)
    $steps = @(
        @(8, 'Reading the shaders of your game', 'extract.py', '--game', $Game, '--out', $Work), @(12, 'Translating the shaders', 'pipeline.py', 'decompile'),
        @(35, ('Building {0:N0} shaders for Direct3D 12' -f $of.Count), 'pipeline.py', 'compile', '--dxc-only', '--jobs', "$jobs"), @(78, 'Building the water shaders', 'fwd.py', 'write', '--families', 'Water'),
        @(80, 'Building the water shaders', 'fwd.py', 'compile', '--jobs', "$jobs"), @(82, 'Checking the water shaders', 'fwd.py', 'static'),
        @(84, 'Packing and checking the shaders', 'package.py', 'build', '--work', $Work, '--fwd', 'fwd/dxil', '--out', "$Work\$shaders"))
    # (never "Verify integrity of game files" as advice: Steam then puts in the newest version of the game, which the renderer may not run in)
    $again = if ($Version -ne '1.10.163.0') { "Put the one of version $($Version -replace '\.0$') back, then try again." } else { 'Put the one of version 1.10.163 back, then try again: the guide on our front page shows how to get it from Steam. Do not use Steam''s "Verify": it installs the newest version.' }
    foreach ($s in $steps) {
        Tell $s[0] $s[1]; $log = & { $ErrorActionPreference = 'Continue'; & $python -I -B (Join-Path $scripts $s[2]) @($s | Select-Object -Skip 3) 2>&1 | ForEach-Object { "$_" } }; $code = $LASTEXITCODE
        [IO.File]::AppendAllText("$Records\setup.log", "== $($s[2..9] -join ' ')`r`n$($log -join "`r`n")`r`n")
        if ($code -eq 3 -and $s[2] -eq 'extract.py') { throw "Data\Fallout4 - Shaders.ba2 is missing or damaged. $again" }
        if ($code -eq 4 -and $s[2] -eq 'extract.py') { throw "Data\Fallout4 - Shaders.ba2 is from another version of the game than Fallout4.exe. $again" }
        if ($code) { throw "The shaders could not be prepared ($($s[2]), code $code). The details are in $Records\setup.log" }
        if ($s[2] -eq 'extract.py' -and ([IO.File]::ReadAllText("$Work\manifest.json") -notmatch $of.Package)) { throw "Data\Fallout4 - Shaders.ba2 is from another version of the game than Fallout4.exe. $again" }
    }
    $f = [IO.File]::OpenRead("$Work\$shaders"); try { $h = New-Object byte[] 16; [void]$f.Read($h, 0, 16) } finally { $f.Dispose() }
    if ([BitConverter]::ToUInt32($h, 12) -ne $of.Count) { throw "The shader file is not complete. The details are in $Records\setup.log" }
}
function Invoke-Plan([string]$Work) {   # what the first start prepares; without it the game runs too, with stutters in new places, so a failure here stops nothing
    Tell 87 'Listing what your graphics card has to prepare'; $log = & { $ErrorActionPreference = 'Continue'; & (Join-Path $tools 'python\python.exe') -I -B (Join-Path $tools 'devtools\pso_scan.py') auto (Join-Path $Game 'Data') "$Work\$plan" 2>&1 | ForEach-Object { "$_" } }
    $good = -not $LASTEXITCODE -and (Test-Path -LiteralPath "$Work\$plan") -and (Get-Item -LiteralPath "$Work\$plan").Length -gt 1MB
    [IO.File]::AppendAllText("$Records\setup.log", "== pso_scan.py auto$(if (-not $good) { ' (FAILED: left out)' })`r`n$($log -join "`r`n")`r`n"); if (-not $good) { Remove-Item -LiteralPath "$Work\$plan" -ErrorAction SilentlyContinue }
}
function Install-All {
    Tell 2 'Checking the game'; Test-Folder $Game; $v = Get-Version $Game
    if (-not $known.Contains($v)) { throw "This is Fallout 4 $v. $runs Nothing was changed." }
    if ($known[$v].Stamp -and (Get-Stamp $Game) -ne $known[$v].Stamp) { throw "This Fallout4.exe says that it is version $($v -replace '\.0$'), but it is not the one Steam installs. The renderer knows only that one. Nothing was changed." }
    if (-not (Test-Path -LiteralPath (Join-Path $Game 'Data\Fallout4 - Shaders.ba2'))) { throw 'The file Data\Fallout4 - Shaders.ba2 is not in this folder. Choose the folder that holds Fallout4.exe and the whole "Data" folder. If you downloaded the parts of an older version one by one, copy them together into one folder first.' }
    $path = Get-Record $Game; $was = Read-Record $path; $mine = @(Get-ChildItem -LiteralPath $files -File | ForEach-Object Name | Where-Object { $_ -ne $loader })
    if ([Environment]::OSVersion.Version.Build -lt 20348 -and (Test-Path -LiteralPath (Join-Path $files $core)) -and ($was.ContainsKey($core) -or -not (Test-Path -LiteralPath (Join-Path $Game $core)))) { $mine += $core }   # Windows 10: FSR 4 needs a newer Direct3D 12 than Windows has (rhi\loader\runtime12.inl); one that is there already stays
    if ([Text.Encoding]::GetEncoding(28591).GetString([IO.File]::ReadAllBytes((Join-Path $Game 'Fallout4.exe'))).Contains('f4rhi.dll')) { throw 'Fallout4.exe here is one you built yourself for an earlier version of the renderer. Put the original Fallout4.exe back and delete f4rhi.dll, then try again.' }
    foreach ($n in $mine + $shaders + $plan) { $at = Join-Path $Game $n
        if ((Test-Path -LiteralPath $at) -and -not $was.ContainsKey($n) -and $n -eq 'f4rhi.dll') { throw 'f4rhi.dll is here already and this setup did not put it there. Delete it (and keep your f4rhi.ini, if you want your settings), then try again.' } }
    New-Item -ItemType Directory -Force $Records | Out-Null; [IO.File]::WriteAllText("$Records\setup.log", "Fallout 4 RT $release, $(Get-Date)`r`n")
    $work = Join-Path ([IO.Path]::GetTempPath()) ('f4rt_' + [guid]::NewGuid().ToString('N')); New-Item -ItemType Directory $work | Out-Null
    $back = Join-Path $work 'back'; New-Item -ItemType Directory $back | Out-Null; $done = @(); $moved = $false
    try {
        Invoke-Shaders $work $v; Invoke-Plan $work; Tell 95 'Copying the files'; Test-Folder $Game; $now = @{}; $made = @($shaders) + @($plan | Where-Object { Test-Path -LiteralPath "$work\$_" })
        if ($core -in $mine) { foreach ($d in $Game, $back) { New-Item -ItemType Directory -Force (Split-Path -Parent (Join-Path $d $core)) | Out-Null } }
        # the loader comes last: without it the game is the one it was
        foreach ($n in $mine + $made + $loader) {
            $from = if ($n -in $made) { "$work\$n" } else { Join-Path $files $n }; $at = Join-Path $Game $n; $hash = Get-Hash $from
            if (Test-Path -LiteralPath $at) {
                if ($n -eq $loader -and -not $was.ContainsKey($n) -and (Get-Hash $at) -ne $hash) {   # another mod's file of this name: it stays, under another name, and our loader calls it
                    if (Test-Path -LiteralPath (Join-Path $Game $other)) { throw "$loader and $other are both here and neither is ours. Remove one of them first." }
                    Move-Item -LiteralPath $at (Join-Path $Game $other); $moved = $true
                } else { Copy-Item -LiteralPath $at (Join-Path $back $n) }
            }
            $done += $n; Copy-Item -LiteralPath $from $at -Force; if ((Get-Hash $at) -ne $hash) { throw "$n was not copied correctly." }; $now[$n] = $hash
        }
        if ($moved -or $was.ContainsKey($other)) { $now[$other] = 'another mod' }; if ($plan -notin $made -and $was.ContainsKey($plan)) { $now[$plan] = $was[$plan] }
        [IO.File]::WriteAllLines($path, [string[]]@("Fallout 4 RT $release", $Game) + @($now.Keys | Sort-Object | ForEach-Object { "$($now[$_])|$_" }))
    } catch {
        $why = $_
        foreach ($n in $done) { $at = Join-Path $Game $n; $old = Join-Path $back $n; if (Test-Path -LiteralPath $old) { Copy-Item -LiteralPath $old $at -Force } elseif (Test-Path -LiteralPath $at) { Remove-Item -LiteralPath $at -Force } }
        if ($moved) { Move-Item -LiteralPath (Join-Path $Game $other) (Join-Path $Game $loader) -Force }
        Remove-Empty (Join-Path $Game $core)
        throw $why
    } finally { Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue }
    Tell 100 ('Installed. Start the game as you always do. ' + $(if ($plan -in $made) { 'The first start shows a bar for up to a minute while your graphics card prepares.' } else { 'The first minutes can stutter while your graphics card prepares.' }) + ' In the game, F10 opens the options.')
}
function Remove-Empty([string]$File) { $d = Split-Path -Parent $File; if ((Test-Path -LiteralPath $d) -and -not (Get-ChildItem -LiteralPath $d -Force)) { Remove-Item -LiteralPath $d -Force } }   # the folder of a file that is gone, if nothing else is in it
function Remove-All {
    Tell 5 'Checking the files'; Test-Folder $Game; $path = Get-Record $Game; $was = Read-Record $path
    if (-not $was.Count) { throw 'This setup has not installed anything in this folder.' }
    $kept = @(); $names = @($loader) + @($was.Keys | Where-Object { $_ -notin $loader, $other })   # the loader goes first
    foreach ($n in $names) { $at = Join-Path $Game $n; if (Test-Path -LiteralPath $at) { if ((Get-Hash $at) -eq $was[$n]) { Remove-Item -LiteralPath $at -Force } else { $kept += $n } } }
    if ($was.ContainsKey($other) -and (Test-Path -LiteralPath (Join-Path $Game $other)) -and -not (Test-Path -LiteralPath (Join-Path $Game $loader))) { Move-Item -LiteralPath (Join-Path $Game $other) (Join-Path $Game $loader) }
    $own = foreach ($c in 'f4rhi_pipelines.bin', 'f4rhi_pipelines.bin.dxil', 'f4rhi_pipelines.bin.dxil.rt') { foreach ($e in '', '.plan', '.plan.idx', '.plan.miss', '.plan.now') { "$c$e" } }
    foreach ($n in @($own) + 'f4rhi_jobs.bin' + 'f4rhi.log') { $at = Join-Path $Game $n; if (Test-Path -LiteralPath $at) { Remove-Item -LiteralPath $at -Force } }   # what the renderer wrote for itself
    Remove-Item -LiteralPath $path; Remove-Empty (Join-Path $Game $core)
    Tell 100 ('Removed. The game is as it was. Your settings (f4rhi.ini) are kept.' + $(if ($kept) { " Not deleted, because changed since: $($kept -join ', ')." }))
}

if ($Do) {
    try { if ($Game) { $Game = [IO.Path]::GetFullPath($Game).TrimEnd('\') }; if ($Do -eq 'install') { Install-All } else { Remove-All }; exit 0 } catch { Tell -1 "$($_.Exception.Message)"; exit 1 }
}

# The window. The work is done by a second copy of this script; the window only shows what it says.
Add-Type -AssemblyName System.Windows.Forms, System.Drawing; [Windows.Forms.Application]::EnableVisualStyles()
$w = New-Object Windows.Forms.Form -Property @{ Text = "Fallout 4 RT $release"; ClientSize = '560,268'; FormBorderStyle = 'FixedDialog'; MaximizeBox = $false; StartPosition = 'CenterScreen'; Font = (New-Object Drawing.Font('Segoe UI', 10)); AutoScaleMode = 'Font' }
function Add-Part([string]$Kind, [string]$Text, [int]$X, [int]$Y, [int]$Wide, [int]$High) { $c = New-Object "Windows.Forms.$Kind" -Property @{ Text = $Text; Location = "$X,$Y"; Size = "$Wide,$High" }; $w.Controls.Add($c); $c }
[void](Add-Part Label 'Folder of the game (the one with Fallout4.exe in it):' 16 14 520 22)
$box = Add-Part TextBox '' 16 40 420 26; $pick = Add-Part Button 'Browse...' 446 38 98 29
$state = Add-Part Label '' 16 74 528 44; $bar = Add-Part ProgressBar '' 16 122 528 18; $say = Add-Part Label '' 16 148 528 64
$go = Add-Part Button 'Install' 16 220 150 34; $off = Add-Part Button 'Remove' 176 220 150 34; $lic = Add-Part Button 'Licences' 446 220 98 34
$script:run = $null; $script:said = ''
function Show-State {
    $g = $box.Text.Trim().TrimEnd('\'); $v = if ($g) { try { Get-Version $g } catch {} }; $in = $v -and (Read-Record (Get-Record $g)).Count
    $state.Text = if (-not $v) { 'No Fallout4.exe in this folder.' } elseif (-not $known.Contains($v)) { "This is version $v. $runs" } elseif ($in) { "Version $v. The renderer is installed here. Install again puts in this version ($release)." } else { "Version $v, the right one. The renderer is not installed here yet." }
    $go.Enabled = $v -and $known.Contains($v) -and -not $script:run; $off.Enabled = [bool]$in -and -not $script:run; $pick.Enabled = $box.Enabled = -not $script:run
}
function Start-Work([string]$What) {
    $script:said = [IO.Path]::GetTempFileName(); $say.Text = ''; $bar.Value = 0
    $script:run = Start-Process powershell -WindowStyle Hidden -PassThru -ArgumentList ('-NoProfile -ExecutionPolicy Bypass -File "{0}" -Do {1} -Game "{2}" -Records "{3}" -Talk "{4}"' -f "$tools\setup.ps1", $What, $box.Text.Trim().TrimEnd('\'), $Records, $script:said)
    [void]$script:run.Handle; Show-State; $clock.Start()
}
$clock = New-Object Windows.Forms.Timer -Property @{ Interval = 250 }
$clock.Add_Tick({
    $over = $script:run.HasExited; $last = @([IO.File]::ReadAllLines($script:said) | Where-Object { $_ })[-1]
    if ($last) { $n, $t = $last.Split('|', 2); if ([int]$n -ge 0) { $bar.Value = [int]$n }; $say.Text = $t }
    if ($over) { $clock.Stop(); $failed = $script:run.ExitCode; $script:run = $null; Remove-Item -LiteralPath $script:said -ErrorAction SilentlyContinue; if ($failed) { $bar.Value = 0; if (-not $last) { $say.Text = 'The setup stopped without a message. Nothing should have changed; try again.' } }; Show-State }
})
$pick.Add_Click({ $d = New-Object Windows.Forms.FolderBrowserDialog -Property @{ Description = 'The folder that has Fallout4.exe in it'; SelectedPath = $box.Text }; if ($d.ShowDialog($w) -eq 'OK') { $box.Text = $d.SelectedPath } })
$box.Add_TextChanged({ Show-State }); $go.Add_Click({ Start-Work install }); $off.Add_Click({ Start-Work remove })
$lic.Add_Click({ Start-Process notepad.exe -ArgumentList ('"{0}"' -f (Join-Path (Split-Path -Parent $tools) 'LICENCES.txt')) })
$w.Add_FormClosing({ if ($script:run) { $_.Cancel = $true; $say.Text = 'Please wait until this is finished.' } })
$box.Text = if ($Game) { $Game } else { "$(try { @(Find-Games)[0] } catch {})" }; Show-State   # (whatever the search trips over, the window opens and the player can choose the folder)
if ($Look) {   # (test) a picture of the window: shown beside the screen, never activated
    Add-Type -Namespace F4 -Name Win -MemberDefinition '[DllImport("user32.dll")] public static extern bool ShowWindow(System.IntPtr h, int how);'
    $w.StartPosition = 'Manual'; $w.Location = '-4000,-4000'; $w.ShowInTaskbar = $false; [void][F4.Win]::ShowWindow($w.Handle, 4); $say.Text = $Talk; $bar.Value = 35; [Windows.Forms.Application]::DoEvents()
    $b = New-Object Drawing.Bitmap($w.Width, $w.Height); $w.DrawToBitmap($b, (New-Object Drawing.Rectangle(0, 0, $w.Width, $w.Height))); $b.Save("$Records\window.png"); $w.Dispose()
} else { [void]$w.ShowDialog() }
