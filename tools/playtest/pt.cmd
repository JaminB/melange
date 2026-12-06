@echo off
rem Playtest harness entry point. Uses the portable Node next to tools\ (no npm), else the WUMFix copy.
setlocal
set "PT_NODE=%~dp0..\node\node.exe"
if not exist "%PT_NODE%" set "PT_NODE=C:\Users\Jamin\Desktop\WUMFix\tools\node\node.exe"
"%PT_NODE%" "%~dp0pt.mjs" %*
exit /b %ERRORLEVEL%
