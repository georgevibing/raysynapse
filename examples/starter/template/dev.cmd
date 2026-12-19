@echo off
rem Build, play and package this game. Run dev help for the commands.
rem From PowerShell run ./dev.cmd. Set NODE to use a specific node.exe.
setlocal
if defined NODE (
  set "dev_node=%NODE%"
) else (
  set "dev_node=node"
  where node >nul 2>nul || (
    echo Node.js 24 is required but node was not found on PATH. 1>&2
    echo Install Node.js 24 LTS from https://nodejs.org/ or set NODE to node.exe. 1>&2
    exit /b 1
  )
)
"%dev_node%" "%~dp0dev.mjs" %*
exit /b %ERRORLEVEL%
