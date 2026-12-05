#Requires -RunAsAdministrator
$ErrorActionPreference = 'Stop'
if ([Environment]::OSVersion.Version.Build -lt 18362) { throw "Windows 10 version 1903 (build 18362) or newer is required." }
$source = $PSScriptRoot
if (-not (Test-Path "$source\lightcam_vcam.dll")) { $source = Join-Path (Split-Path $PSScriptRoot -Parent) 'dist' }
if (-not (Test-Path "$source\lightcam_vcam.dll")) {
    throw "lightcam_vcam.dll not found. This is the source folder: download the built 'lightcam' artifact from GitHub Actions and run INSTALL.bat from there."
}
$target = Join-Path $env:ProgramFiles 'LightCam Studio'
New-Item -ItemType Directory -Force $target | Out-Null
try {
    Copy-Item "$source\lightcam_vcam.dll", "$source\lightcam_host.exe", "$source\uninstall.ps1" $target -Force
} catch {
    throw "Cannot replace files in $target. Close TikTok LIVE Studio and LightCam, then try again. $_"
}
$p = Start-Process regsvr32.exe -ArgumentList '/s', "`"$target\lightcam_vcam.dll`"" -Wait -PassThru
if ($p.ExitCode -ne 0) { throw "regsvr32 failed with exit code $($p.ExitCode)" }
Write-Host "Installed. Test with:  & '$target\lightcam_host.exe' selftest"
