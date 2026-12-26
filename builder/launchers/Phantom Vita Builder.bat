@echo off
rem Phantom Vita's builder: opens its page in your browser. Keep this window open while you use it.
title Phantom Vita builder
cd /d "%~dp0"
"python\python.exe" -B -m phantom_builder
if errorlevel 1 pause
