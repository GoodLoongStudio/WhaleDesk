@echo off
setlocal
chcp 65001 >nul 2>nul
title WhaleDesK x64 FastLoop
cd /d "%~dp0"

echo.
echo ========================================
echo   WhaleDesK x64 FastLoop (incremental)
echo   Pull product overlay from CI, overwrite in seconds.
echo   First run needs a full install as Runtime baseline.
echo ========================================
echo.

where powershell.exe >nul 2>nul
if errorlevel 1 (
  echo [FAIL] powershell.exe not found.
  pause
  exit /b 1
)

REM --- Self-heal: always refresh the .ps1 from the repo before running. ---
REM This fixes the old/no-BOM local copy that causes garbled Chinese and
REM "TerminatorExpectedAtEndOfString" on Windows PowerShell 5.1.
REM If the download fails, fall back to the local copy with a warning.
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -Command ^
  "$ErrorActionPreference='Stop'; $u='https://raw.githubusercontent.com/GoodLoongStudio/WhaleDesk/main/FastLoop-x64.ps1'; $p='%~dp0FastLoop-x64.ps1'; $ok=$false; try { $tmp=$p+'.dl'; Invoke-WebRequest -Uri $u -OutFile $tmp -TimeoutSec 20 -UseBasicParsing; $b=[IO.File]::ReadAllBytes($tmp); if($b.Length -lt 1000){throw 'downloaded file too small'}; if(-not($b[0] -eq 0xEF -and $b[1] -eq 0xBB -and $b[2] -eq 0xBF)){throw 'downloaded file has no UTF-8 BOM'}; Move-Item -Force $tmp $p; $ok=$true; Write-Host '[OK] FastLoop-x64.ps1 refreshed from repo (UTF-8 BOM).' -ForegroundColor Green } catch { Remove-Item ($p+'.dl') -Force -ErrorAction SilentlyContinue; Write-Host ('[WARN] Could not refresh ps1 from repo: '+$_.Exception.Message) -ForegroundColor Yellow }; if(-not $ok){ $lb=[IO.File]::ReadAllBytes($p); if($lb.Length -ge 3 -and $lb[0] -eq 0xEF -and $lb[1] -eq 0xBB -and $lb[2] -eq 0xBF){ Write-Host '[OK] Local ps1 already has UTF-8 BOM.' -ForegroundColor Green } else { try { $txt=[Text.Encoding]::UTF8.GetString($lb); $bom=[Text.Encoding]::UTF8.GetPreamble(); [IO.File]::WriteAllBytes($p, ($bom + [Text.Encoding]::UTF8.GetBytes($txt))); Write-Host '[OK] Added UTF-8 BOM to local ps1 (was missing - this caused the parse error).' -ForegroundColor Green } catch { Write-Host ('[WARN] Could not add BOM to local ps1: '+$_.Exception.Message) -ForegroundColor Yellow } } }"
if errorlevel 1 (
  echo [WARN] self-heal step returned non-zero; continuing with local copy.
)

echo.
REM Pass -RunRoot explicitly so the install folder is used even if the ps1
REM fetched above is an older revision that still hardcodes a C: drive path.
REM Strip the trailing backslash of %~dp0 first: "C:\dir\" ends with \" which
REM Windows parses as an escaped quote, leaving a literal " in the argument.
set "WD=%~dp0"
if "%WD:~-1%"=="\" set "WD=%WD:~0,-1%"
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0FastLoop-x64.ps1" -RunRoot "%WD%" %*
set "RC=%ERRORLEVEL%"

echo.
if not "%RC%"=="0" (
  echo [FAIL] FastLoop failed, exit code: %RC%
) else (
  echo [OK] FastLoop done.
)
echo.
pause
exit /b %RC%
