@echo off
rem Drop your Persona 3 FES .iso on this file, or start it and choose the .iso.
if not exist "%~dp0tools\make_game\start.cmd" (
  echo Extract the whole ZIP file into a folder first, then start this file from there.
  pause
  exit /b 1
)
if /i "%~1"=="--hd-art" (
  call "%~dp0tools\make_game\start.cmd" art "%~2"
) else (
  call "%~dp0tools\make_game\start.cmd" game "%~1"
)
exit /b %ERRORLEVEL%
