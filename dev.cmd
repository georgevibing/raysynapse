@echo off
rem Build and launch RaySynapse players from the repository root.
rem Usage dev.cmd PLAYER [options] [-- player arguments]. See docs\dev.md.
rem From PowerShell run ./dev.cmd. Set NODE to use a specific node.exe.
setlocal
set "RAYSYNAPSE_DEV=./dev.cmd"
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
"%dev_node%" "%~dp0tools\dev.mjs" %*
exit /b %ERRORLEVEL%
