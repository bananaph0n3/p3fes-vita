@echo off
rem Gets a Python of its own into make-game (nothing is installed on this PC) and starts make_game.py with it.
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0..\.."
set "WORK=%CD%\make-game"
set "SYS=%SystemRoot%\System32"
set "UV=%WORK%\tools\uv\uv.exe"
set "UV_SHA=acfde570451cfdb8689fa159a138ee805ba4e241c466432750302c86254b0984"
if exist "%UV%" goto start
if not exist "%SYS%\curl.exe" goto old
if not exist "%SYS%\tar.exe" goto old
if not exist "%WORK%\tools\uv" mkdir "%WORK%\tools\uv"
if not exist "%WORK%\tools\uv" goto place
echo Getting Python ready. This happens once.
"%SYS%\curl.exe" --fail --location --retry 3 --progress-bar --output "%WORK%\uv.zip" https://github.com/astral-sh/uv/releases/download/0.11.32/uv-x86_64-pc-windows-msvc.zip
if errorlevel 1 goto net
"%SYS%\certutil.exe" -hashfile "%WORK%\uv.zip" SHA256 | "%SYS%\findstr.exe" /i "%UV_SHA%" >nul
if errorlevel 1 goto net
"%SYS%\tar.exe" -xf "%WORK%\uv.zip" -C "%WORK%\tools\uv"
if errorlevel 1 goto net
del "%WORK%\uv.zip"
if not exist "%UV%" goto net

:start
set "UV_PYTHON_INSTALL_DIR=%WORK%\tools\python"
set "UV_CACHE_DIR=%WORK%\tools\uv-cache"
set "UV_NO_CONFIG=1"
set "UV_LINK_MODE=copy"
set "PYTHONUTF8=1"
set "PYTHONDONTWRITEBYTECODE=1"
set "PYTHONPATH="
set "PYTHONHOME="
"%UV%" run --no-project --python-preference only-managed --python 3.12 --with numpy==2.2.6 --with pillow==11.3.0 --with lz4==4.4.4 --with imageio-ffmpeg==0.6.0 python tools\make_game\make_game.py %1 %2
set "RESULT=%ERRORLEVEL%"
goto end

:old
echo This needs Windows 10 (version 1803) or later, 64 bit.
goto failed
:place
echo Nothing can be written into this folder. Move it to a place such as C:\p3fes and start again.
goto failed
:net
echo The download did not work. Check the internet connection and start again.
:failed
set "RESULT=1"
:end
echo.
if not defined P3FES_NO_PAUSE pause
exit /b %RESULT%
