#Requires -RunAsAdministrator
$ErrorActionPreference = 'Stop'
$target = Join-Path $env:ProgramFiles 'LightCam Studio'
if (Get-Process lightcam_host -ErrorAction SilentlyContinue) { throw "Close lightcam_host first." }
if (Test-Path "$target\lightcam_vcam.dll") {
    $p = Start-Process regsvr32.exe -ArgumentList '/s', '/u', "`"$target\lightcam_vcam.dll`"" -Wait -PassThru
    if ($p.ExitCode -ne 0) { throw "regsvr32 /u failed with exit code $($p.ExitCode)" }
    Remove-Item "$target\lightcam_vcam.dll", "$target\lightcam_host.exe" -Force -ErrorAction SilentlyContinue
}
Write-Host "Uninstalled. You may delete '$target'."
