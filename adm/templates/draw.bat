@echo off

rem Setup environment and launch DRAWEXE
set "DRAW_BAT_DIR=%~dp0"
set "ENV_ARGS="
set "EXE_ARGS="

rem Collect arguments for env.bat
:parseEnvArgs
if ["%~1"] == [""] goto :parseArgsDone
set "ARG_KNOWN=0"
call :parseArgument "%~1"
if not ["%ARG_KNOWN%"] == ["1"] goto :parseExeArgs
set "ENV_ARGS=%ENV_ARGS% %1"
shift
goto :parseEnvArgs

rem Collect arguments for DRAWEXE
:parseExeArgs
if ["%~1"] == [""] goto :parseArgsDone
set "EXE_ARGS=%EXE_ARGS% %1"
shift
goto :parseExeArgs

rem Setup environment via env.bat
:parseArgsDone
call "%DRAW_BAT_DIR%env.bat" %ENV_ARGS%
if errorLevel 1 exit /B 1

rem Launch DRAWEXE itself
echo Hint: use "pload ALL" command to load standard commands
DRAWEXE.exe %EXE_ARGS%

goto :eof

rem Process a single argument, skip empty and put unrecongnized value into %UNKNOWN_ARG%.
:parseArgument
if ["%~1"] == [""] goto :eof
set "anArg=%~1"
if /I ["%anArg:~0,2%"] == ["vc"] (
  set "ARG_KNOWN=1"
) else if /I ["%anArg%"] == ["gcc"] (
  set "ARG_KNOWN=1"
) else if /I ["%anArg%"] == ["win32"] (
  set "ARG_KNOWN=1"
) else if /I ["%anArg%"] == ["32"] (
  set "ARG_KNOWN=1"
) else if /I ["%anArg%"] == ["win64"] (
  set "ARG_KNOWN=1"
) else if /I ["%anArg%"] == ["64"] (
  set "ARG_KNOWN=1"
) else if /I ["%anArg%"] == ["release"] (
  set "ARG_KNOWN=1"
) else if /I ["%anArg%"] == ["r"] (
  set "ARG_KNOWN=1"
) else if /I ["%anArg%"] == ["debug"] (
  set "ARG_KNOWN=1"
) else if /I ["%anArg%"] == ["d"] (
  set "ARG_KNOWN=1"
) else if /I ["%anArg%"] == ["relwithdeb"] (
  set "ARG_KNOWN=1"
) else if /I ["%anArg%"] == ["i"] (
  set "ARG_KNOWN=1"
) else (
  set "ARG_UNKNOWN=%anArg%"
)
goto :eof
