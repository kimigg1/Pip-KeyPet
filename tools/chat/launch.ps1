param([switch]$Stop)
$ErrorActionPreference='Stop'
$root = $PSScriptRoot
$python = Join-Path $root '.venv\Scripts\python.exe'
$env:PUGLIK_CHAT_HOME = $root
$path = Join-Path $root 'companion.py'
$active = @(Get-CimInstance Win32_Process -Filter "Name='python.exe'" | Where-Object { $_.CommandLine -like "*$path*" })
if ($Stop) {
    foreach ($process in $active) {
        Stop-Process -Id $process.ProcessId -ErrorAction SilentlyContinue
    }
    return
}
if ($active.Count) {return}
Start-Process -FilePath $python -ArgumentList "-X utf8 -u ""$path""" -WorkingDirectory $root -WindowStyle Hidden -RedirectStandardOutput (Join-Path $root 'status.log') -RedirectStandardError (Join-Path $root 'errors.log')
