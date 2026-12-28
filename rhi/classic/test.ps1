# Builds and runs the classic mode's tests that need no game, several side by side. About half a minute.
# -Jobs: how many at once (default: half of the processor's threads). Everything runs below normal priority.
param([string]$Out = "$env:TEMP\f4classic_test", [int]$Jobs = [Math]::Max(1, [int]([Environment]::ProcessorCount / 2)))
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
$env:PATH = "C:\Program Files (x86)\Microsoft Visual Studio\Installer;$env:PATH"
$vs = & vswhere.exe -latest -products * -property installationPath
# The compiler's surroundings once, instead of once for every program.
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { Set-Item -LiteralPath "env:$($Matches[1])" -Value $Matches[2] }
}
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'   # the programs started below inherit it

# One command line per program: build it, and run it if that went well. 90 = not built.
$wait = New-Object System.Collections.Queue
$all = foreach ($t in Get-ChildItem $PSScriptRoot -Filter *_test.cpp) {
    $n = $t.BaseName; $exe = Join-Path $Out "$n.exe"; $cmd = Join-Path $Out "$n.cmd"
    if (Test-Path $exe) { Remove-Item $exe -Confirm:$false }
    @('@echo off',
      "cl /nologo /O2 /W3 /EHsc /std:c++17 /I`"$PSScriptRoot`" `"$($t.FullName)`" /Fe:`"$exe`" /Fo:`"$Out\\`" >`"$Out\$n.build.txt`" 2>&1",
      "if not exist `"$exe`" exit /b 90",
      "`"$exe`" `"$Out`" >`"$Out\$n.run.txt`" 2>&1",
      'exit /b %ERRORLEVEL%') | Set-Content $cmd -Encoding Default
    $o = [pscustomobject]@{ Name = $n; Cmd = $cmd; Exe = $exe; P = $null }
    $wait.Enqueue($o); $o
}
while ($wait.Count) {
    if (@($all | Where-Object { $_.P -and -not $_.P.HasExited }).Count -ge $Jobs) { Start-Sleep -Milliseconds 50; continue }
    $o = $wait.Dequeue()
    $o.P = Start-Process cmd.exe -ArgumentList "/c `"$($o.Cmd)`"" -WindowStyle Hidden -PassThru
    $null = $o.P.Handle   # without it the exit code is lost
}
$fail = 0
foreach ($o in $all) {
    $o.P.WaitForExit()
    Get-Content "$Out\$($o.Name).build.txt" -EA SilentlyContinue | Where-Object { $_ -match 'error|warning' }
    if (-not (Test-Path $o.Exe)) { "$($o.Name): NOT BUILT"; $fail++; continue }
    "== $($o.Name)"; Get-Content "$Out\$($o.Name).run.txt"
    if ($o.P.ExitCode) { "$($o.Name): exit code $($o.P.ExitCode)"; $fail++ }
}
exit $fail
