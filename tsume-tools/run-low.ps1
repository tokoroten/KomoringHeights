# Run the engine at BELOW_NORMAL with the given arguments (no stdin). Usage:
#   powershell -File tsume-tools/run-low.ps1 <exe> "<command>" [env KEY=VALUE ...]
param([string]$Exe, [string]$Command, [string[]]$Env = @())
foreach ($kv in $Env) { $k, $v = $kv.Split('=', 2); Set-Item -Path "Env:$k" -Value $v }
$p = Start-Process -FilePath $Exe -ArgumentList "`"$Command`"", ",", "quit" -PassThru -NoNewWindow -RedirectStandardOutput "$env:TEMP\kh-run.out" -RedirectStandardError "$env:TEMP\kh-run.err"
$p.PriorityClass = 'BelowNormal'
$p.WaitForExit()
Get-Content "$env:TEMP\kh-run.out","$env:TEMP\kh-run.err" | Select-Object -Last 20
