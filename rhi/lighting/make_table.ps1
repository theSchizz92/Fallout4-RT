# Compiles the GGX replacement shaders (variants.tsv, composite_variants.tsv) with fxc and packs them for
# rhi\lighting\ggx_hook.cpp. Needs no game files: the hashes of the game's shaders come from ggx_originals.tsv.
# Everything it writes goes under .local\ggx\table\ (ignored by git).
#
#   powershell -File rhi\lighting\make_table.ps1                      the default set -> ggx_default.pack and ggx_table.h
#                                                                     (ggx_table.h is what the DLL build includes)
#   powershell -File rhi\lighting\make_table.ps1 -Tag oren -Defines GGX_DIFFUSE_MODEL=2
#                                                                     another set -> ggx_oren.pack, for F4RHI_GGX_PACKS
#   powershell -File rhi\lighting\make_table.ps1 -Presets             the default set and every preset below
#   powershell -File rhi\lighting\make_table.ps1 -Refresh             rewrite ggx_originals.tsv from the manifest of
#                                                                     the extracted game shaders (.local\ggx\sh)
#
# A pack: "GGXPACK1", uint32 count, count rows { uint64 hash of the original, uint32 size of the original,
# uint32 compute, uint32 offset, uint32 size, char name[40] }, then the replacement bytecode. Hashes of the game's
# shaders and our own bytecode only.
param([string]$Tag = 'default', [string[]]$Defines = @(), [switch]$Presets, [switch]$Refresh, [switch]$NoHeader)
$ErrorActionPreference = 'Stop'
$lighting = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo = Split-Path -Parent (Split-Path -Parent $lighting)
$root = Join-Path $repo '.local\ggx\table'
$originalsFile = Join-Path $lighting 'ggx_originals.tsv'

function Read-Variants {
    $all = @()
    foreach ($file in 'variants.tsv', 'composite_variants.tsv') {
        $all += Get-Content (Join-Path $lighting $file) | Where-Object { $_ -and -not $_.StartsWith('#') } | ForEach-Object {
            $f = $_ -split "`t"
            [pscustomobject]@{ Name = $f[0]; Stage = $f[1]; Family = $f[2]; Ids = $f[3] -split ','; Source = $f[4]; Defines = @(($f[5] -split ';') | Where-Object { $_ }) }
        }
    }
    $all
}

if ($Refresh) {
    $manifest = @{}
    foreach ($line in Get-Content (Join-Path $repo '.local\ggx\sh\manifest.tsv')) { $f = $line -split "`t"; $manifest["$($f[0])|$($f[1])|$($f[2])"] = $f }
    $lines = @('# The game shaders the GGX replacement builds stand in for: build name, stage, family, first technique id,',
               '# 64-bit FNV-1a hash of the game''s bytecode, its size in bytes. Written by make_table.ps1 -Refresh.')
    foreach ($v in Read-Variants) {
        $key = "$($v.Family)|$($v.Stage)|$($v.Ids[0])"
        if (-not $manifest.ContainsKey($key)) { throw "no original for $key" }
        $lines += "$($v.Name)`t$($v.Stage)`t$($v.Family)`t$($v.Ids[0])`t$($manifest[$key][5])`t$($manifest[$key][3])"
    }
    [IO.File]::WriteAllText($originalsFile, ($lines -join "`n") + "`n")
    "$($lines.Count - 2) rows -> $originalsFile"
    return
}

. (Join-Path $repo 'devtools\find_sdk.ps1')
$fxc = Find-SdkTool 'fxc.exe'
if (-not $fxc) { throw 'fxc.exe not found in the Windows SDK' }
$originals = @{}
foreach ($line in Get-Content $originalsFile) { if ($line -and -not $line.StartsWith('#')) { $f = $line -split "`t"; $originals[$f[0]] = $f } }
$variants = Read-Variants

function Build-Set([string]$tag, [string[]]$more) {
    $dir = Join-Path $root $tag
    New-Item -ItemType Directory -Force $dir | Out-Null
    $rows = New-Object System.Collections.Generic.List[object]
    $blob = New-Object System.IO.MemoryStream
    foreach ($v in $variants) {
        if (-not $originals.ContainsKey($v.Name)) { throw "$($v.Name) is not in ggx_originals.tsv (run make_table.ps1 -Refresh)" }
        $o = $originals[$v.Name]
        # 1.11.240 lays out the constants of the pixel shaders differently (DF_AE); a shader both games share needs one build
        foreach ($ae in @(0, 1)) {
        if ($ae -and ($o.Count -lt 8 -or $o[6] -eq $o[4])) { continue }
        $d = @('/DDF_MODEL=1'); if ($ae -and $v.Stage -eq 'ps') { $d += '/DDF_AE=1' }
        foreach ($define in @($v.Defines) + @($more)) { if ($define) { $d += if ($define.Contains('=')) { "/D$define" } else { "/D$define=1" } } }
        $cso = Join-Path $dir "$($v.Name)$(if ($ae) { '_ae' }).cso"
        & $fxc.FullName /nologo /T "$($v.Stage)_5_0" /E main /O3 @d /Fo $cso (Join-Path $lighting $v.Source) | Out-Null
        if ($LASTEXITCODE) { throw "fxc failed: $($v.Name) [$tag]" }
        $bytes = [IO.File]::ReadAllBytes($cso)
        $rows.Add([pscustomobject]@{ Hash = [Convert]::ToUInt64($o[4 + 2 * $ae], 16); OriginalSize = [uint32]$o[5 + 2 * $ae]; Compute = [uint32]($v.Stage -eq 'cs'); Offset = [uint32]$blob.Length; Size = [uint32]$bytes.Length; Name = $v.Name })
        $blob.Write($bytes, 0, $bytes.Length)
        }
    }
    $head = 12 + 64 * $rows.Count
    $pack = New-Object System.IO.MemoryStream
    $w = New-Object System.IO.BinaryWriter($pack)
    $w.Write([Text.Encoding]::ASCII.GetBytes('GGXPACK1')); $w.Write([uint32]$rows.Count)
    foreach ($r in $rows) {
        $w.Write([uint64]$r.Hash); $w.Write([uint32]$r.OriginalSize); $w.Write([uint32]$r.Compute); $w.Write([uint32]($r.Offset + $head)); $w.Write([uint32]$r.Size)
        $name = New-Object byte[] 40; $n = [Text.Encoding]::ASCII.GetBytes($r.Name); [Array]::Copy($n, $name, [Math]::Min($n.Length, 39)); $w.Write($name)
    }
    $w.Write($blob.ToArray()); $w.Flush()
    $file = Join-Path $root "ggx_$tag.pack"
    [IO.File]::WriteAllBytes($file, $pack.ToArray())
    "$($rows.Count) shaders [$tag$(if ($more) { ': ' + ($more -join ' ') })] -> $file ($($pack.Length) bytes)"
    $file
}

function Write-Header([string]$packFile) {
    $bytes = [IO.File]::ReadAllBytes($packFile)
    $sb = New-Object System.Text.StringBuilder
    [void]$sb.AppendLine('// Generated by rhi/lighting/make_table.ps1: the GGX replacement shaders built into the DLL (a pack, see')
    [void]$sb.AppendLine('// ggx_hook.cpp). Hashes of the game''s shaders and our own compiled bytecode.')
    [void]$sb.AppendLine('#pragma once')
    [void]$sb.AppendLine('static const unsigned char kGgxEmbeddedPack[] = {')
    for ($i = 0; $i -lt $bytes.Length; $i += 4096) {
        $n = [Math]::Min(4096, $bytes.Length - $i)
        [void]$sb.AppendLine('0x' + [BitConverter]::ToString($bytes, $i, $n).Replace('-', ',0x') + ',')
    }
    [void]$sb.AppendLine('};')
    $h = Join-Path $root 'ggx_table.h'
    [IO.File]::WriteAllText($h, $sb.ToString())
    "built-in table -> $h"
}

$made = Build-Set $Tag $Defines
$made[0]
if (-not $NoHeader -and $Tag -eq 'default') { Write-Header $made[1] }
if ($Presets) {
    # the open choices, to be judged in game (docs/port/lighting_ggx.md, section 9)
    $sets = [ordered]@{
        'oren'      = @('GGX_DIFFUSE_MODEL=2')                    # rough surfaces keep the game's diffuse brightness
        'burley'    = @('GGX_DIFFUSE_MODEL=1')
        'multi'     = @('GGX_MULTISCATTER=1')
        'env_game'  = @('GGX_ENV_MODEL=0')                        # the composite's cube-map weight as the game has it
        'env_mean'  = @('GGX_ENV_MODEL=2', 'GGX_ENV_UNCOUPLE=0')  # the game's weight on average, GGX's angular shape
    }
    foreach ($k in $sets.Keys) { (Build-Set $k $sets[$k])[0] }
}
