# ondesk.ps1 -cmd COMMAND -log FILE [-seconds N]: runs a command in the session of who sits at the screen, waits for it and prints what it said.
# A window that ssh starts is in a session nobody sees. The task it makes for that is gone at the end.
param([string]$cmd, [string]$log, [int]$seconds = 200)
$ErrorActionPreference = 'Stop'; $ProgressPreference = 'SilentlyContinue'
$name = 'zrowui-dev-' + [guid]::NewGuid().ToString('N').Substring(0, 8)
$a = New-ScheduledTaskAction -Execute 'cmd.exe' -Argument "/c `"$cmd > `"$log`" 2>&1`"" -WorkingDirectory (Get-Location).Path
$p = New-ScheduledTaskPrincipal -UserId ([Security.Principal.WindowsIdentity]::GetCurrent().Name) -LogonType Interactive
Register-ScheduledTask -TaskName $name -Action $a -Principal $p | Out-Null
try {
    Start-ScheduledTask -TaskName $name; Start-Sleep 1
    $until = (Get-Date).AddSeconds($seconds)
    while ((Get-ScheduledTask -TaskName $name).State -eq 'Running' -and (Get-Date) -lt $until) { Start-Sleep -Milliseconds 300 }
    if ((Get-ScheduledTask -TaskName $name).State -eq 'Running') { Stop-ScheduledTask -TaskName $name; 'out of time, stopped' }
} finally { Unregister-ScheduledTask -TaskName $name -Confirm:$false }
Get-Content $log
