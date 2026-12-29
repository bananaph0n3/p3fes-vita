@echo off
rem Makes the cutscenes sharper, one after the other. Stop it at any time and start it again later.
if not exist "%~dp0tools\make_game\start.cmd" (
  echo Extract the whole ZIP file into a folder first, then start this file from there.
  pause
  exit /b 1
)
call "%~dp0tools\make_game\start.cmd" cutscenes "%~1"
exit /b %ERRORLEVEL%
