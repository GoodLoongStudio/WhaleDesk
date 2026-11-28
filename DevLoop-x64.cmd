@echo off
setlocal
chcp 65001 >nul 2>nul
title WhaleDesK x64 DevLoop
cd /d "%~dp0"

echo.
echo ========================================
echo   WhaleDesK x64 增量开发循环
echo   git pull + 增量编译 + 覆盖 + 启动
echo   首次会做一次完整 Runtime stage
echo ========================================
echo.

where powershell.exe >nul 2>nul
if errorlevel 1 (
  echo [FAIL] 找不到 powershell.exe
  pause
  exit /b 1
)

powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0DevLoop-x64.ps1" %*
set "RC=%ERRORLEVEL%"

echo.
if not "%RC%"=="0" (
  echo [FAIL] DevLoop 失败,退出码: %RC%
) else (
  echo [OK] DevLoop 完成。
)
echo.
pause
exit /b %RC%
