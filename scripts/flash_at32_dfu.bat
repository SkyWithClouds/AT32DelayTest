@echo off
setlocal
set "BIN=%~1"
if not defined BIN set "BIN=%~dp0..\build\at32\delay.bin"
if not exist "%BIN%" (echo Usage: flash_at32_dfu.bat "path\delay.bin" & exit /b 1)
for %%F in ("%BIN%") do (
  if %%~zF GTR 262144 exit /b 2
  if %%~zF LSS 8 exit /b 2
)
where dfu-util >nul 2>&1 || (echo Install dfu-util and WinUSB first. & exit /b 3)
echo J2 USB-A to PC. Hold SW2 BOOT0, tap SW1 RESET, release SW2.
dfu-util -d ,2e3c:df11 -l
if errorlevel 1 exit /b 4
dfu-util -d ,2e3c:df11 -a 0 -s 0x08000000:leave -D "%BIN%"
if errorlevel 1 (echo Check DFU mode, driver and DfuSe compatibility. Use Artery ISP Programmer if needed. & exit /b 5)
echo Download complete. Release BOOT0 and tap SW1 if needed.
