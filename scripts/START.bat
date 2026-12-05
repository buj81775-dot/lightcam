@echo off
setlocal
set "HOST=%ProgramFiles%\LightCam Studio\lightcam_host.exe"
"%HOST%" list
echo.
set "M=1"
set /p "M=Nomor monitor yang ditangkap (Enter = 1): "
set "C="
set /p "C=Nomor webcam (Enter = tanpa webcam): "
if not defined C goto noweb
set "P=br"
set /p "P=Posisi webcam br/bl/tr/tl (Enter = br, kanan bawah): "
"%HOST%" start --monitor %M% --webcam %C% --cam-pos %P%
goto end
:noweb
"%HOST%" start --monitor %M%
:end
pause
