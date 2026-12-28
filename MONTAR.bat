@echo off
rem Arraste a imagem (.iso) do SEU disco para cima deste arquivo, ou rode: MONTAR.bat "C:\pasta\jogo.iso"
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\Montar-Scarface.ps1" -Iso "%~1"
pause
