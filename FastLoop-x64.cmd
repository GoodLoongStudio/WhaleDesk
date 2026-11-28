@echo off
setlocal
chcp 65001 >nul 2>nul
title WhaleDesK x64 FastLoop
cd /d "%~dp0"

echo.
echo ========================================
echo   WhaleDesK x64 增量拉取
echo   从 CI 拉最新 product overlay,几秒覆盖
echo   首次需先装一次正式包作 Runtime baseline
echo ========================================
echo.

where powershell.exe >nul 2>nul
if errorlevel 1 (
  echo [FAIL] 找不到 powershell.exe
  pause
  exit /b 1
)

powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0FastLoop-x64.ps1" %*
set "RC=%ERRORLEVEL%"

echo.
if not "%RC%"=="0" (
  echo [FAIL] FastLoop 失败,退出码: %RC%
) else (
  echo [OK] FastLoop 完成。
)
echo.
pause
exit /b %RC%
