@echo off
rem Usage: build.bat [output.exe] [extra cl flags]
setlocal
set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not defined VSCMD_VER call "%VCVARS%" >nul 2>nul
set "OUT=%~1"
if "%OUT%"=="" set "OUT=%~dp0Bonk7.exe"
set "OBJ=%TEMP%\bonk7_%RANDOM%%RANDOM%.obj"
cl /nologo /std:clatest /O1 /W3 /GS- /Gs999999 /utf-8 %~2 %~3 /Fo"%OBJ%" "%~dp0src\bonk7.c" /Fe"%OUT%" /link ^
  /NODEFAULTLIB /ENTRY:Entry /SUBSYSTEM:WINDOWS,6.01 /STACK:0x100000,0x100000 /MANIFEST:EMBED /MANIFESTUAC:NO "/MANIFESTINPUT:%~dp0src\bonk7.manifest" ^
  kernel32.lib user32.lib gdi32.lib shell32.lib advapi32.lib ole32.lib comdlg32.lib
set "ERR=%ERRORLEVEL%"
del "%OBJ%" 2>nul
exit /b %ERR%
