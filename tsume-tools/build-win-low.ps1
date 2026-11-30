# Build the Windows binary at BELOW_NORMAL. Usage: powershell -File tsume-tools/build-win-low.ps1 <name>
param([string]$Name = 'dev')
$p = Start-Process -FilePath "C:\Program Files\Git\bin\bash.exe" -ArgumentList "-c","'/e/GitHub/KomoringHeights/tsume-tools/build.sh win $Name'" -PassThru -NoNewWindow -RedirectStandardOutput "$env:TEMP\khb-$Name.out" -RedirectStandardError "$env:TEMP\khb-$Name.err"
$p.PriorityClass = 'BelowNormal'
$p.WaitForExit()
Get-Content "$env:TEMP\khb-$Name.out","$env:TEMP\khb-$Name.err" | Select-Object -Last 30
