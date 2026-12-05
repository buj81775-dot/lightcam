$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
function Check { if ($LASTEXITCODE -ne 0) { throw "Command failed with exit code $LASTEXITCODE" } }
if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
    throw "cmake not found. Run this from 'Developer PowerShell for VS 2022'."
}
cmake -S $root -B "$root\build" -A x64; Check
cmake --build "$root\build" --config Release; Check
ctest --test-dir "$root\build" -C Release --output-on-failure; Check
New-Item -ItemType Directory -Force "$root\dist" | Out-Null
Copy-Item "$root\build\Release\lightcam_vcam.dll", "$root\build\Release\lightcam_host.exe", `
    "$root\scripts\install.ps1", "$root\scripts\uninstall.ps1", "$root\scripts\*.bat", "$root\README.md" "$root\dist" -Force
Write-Host "Done: $root\dist"
