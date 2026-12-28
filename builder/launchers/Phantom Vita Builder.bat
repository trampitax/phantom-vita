@echo off
rem Phantom Vita's builder: opens its page in your browser. Keep this window open while you use it.
title Phantom Vita builder
cd /d "%~dp0"
rem (run from inside the .zip, or from the temp folder, Windows may delete its files: it has to be extracted first)
set "HERE=%~dp0"
call set "REST=%%HERE:%TEMP%=%%"
if /i not "%REST%"=="%HERE%" goto temp
call set "REST=%%HERE:%LOCALAPPDATA%\Temp=%%"
if /i not "%REST%"=="%HERE%" goto temp
if not exist "python\python.exe" goto temp
"python\python.exe" -B -m phantom_builder
if errorlevel 1 pause
goto :eof
:temp
echo.
echo   Extract the whole .zip to a folder first (for example your Desktop), then open this file from there.
echo   Extrae primero el .zip entero a una carpeta (por ejemplo el Escritorio) y abre este archivo desde ahi.
echo.
pause
