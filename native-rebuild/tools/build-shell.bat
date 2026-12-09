@echo off
chcp 65001 >nul
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
cd /d E:\ceshi\source\build-artifacts\native-rebuild\release
ninja LumeShell
exit /b %ERRORLEVEL%
