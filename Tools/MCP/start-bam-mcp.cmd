@echo off
powershell -NoExit -ExecutionPolicy Bypass -File "%~dp0start-remote-mcp.ps1" -StartTunnel
