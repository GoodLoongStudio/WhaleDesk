param(
  [string]$RunRoot   = '',   # 留空=脚本所在目录(E:\Games\WhaleDesk 这类实际安装处),不再写死 C:盘的虚构路径
  [string]$Repo      = 'GoodLoongStudio/WhaleDesk',
  [string]$Token     = '',                      # GitHub PAT;留空则读 $env:GH_TOKEN 或 gh auth token
  [int]$Lookback     = 10,                      # 查最近多少个 fast run
  [switch]$NoLaunch,
  [switch]$Force                                # 即使 SHA 相同也重新下载覆盖
)

# RunRoot 解析:脚本所在目录 ≠ 安装目录(脚本常放 E:\...,程序装在 C:\Program Files)。
# 旧版 .cmd 传 "-RunRoot "%~dp0"" 时结尾 \" 还会被当成转义引号,路径带字面引号。
# 所以先剥尾随引号/斜杠,再按优先级探测"真正含 baseline 的安装目录":
#   显式参数 > 脚本所在目录 > 注册表卸载项(InstallLocation) > 常见 Program Files 目录
# 第一个同时含 node.exe 和 goz.exe 的候选胜出。
function Test-RuntimeBaseline([string]$dir) {
  if ([string]::IsNullOrWhiteSpace($dir)) { return $false }
  return ((Test-Path (Join-Path $dir 'Runtime\Node\node.exe') -PathType Leaf) -and
          (Test-Path (Join-Path $dir 'Goz\goz.exe') -PathType Leaf))
}
function Test-DirectoryWritable([string]$dir) {
  if ([string]::IsNullOrWhiteSpace($dir) -or -not (Test-Path $dir -PathType Container)) { return $false }
  $probe = Join-Path $dir ('.fastdev-write-' + [Guid]::NewGuid().ToString('N'))
  try {
    [System.IO.File]::WriteAllText($probe, '')
    Remove-Item $probe -Force -ErrorAction SilentlyContinue
    return $true
  } catch {
    return $false
  }
}
function Clean-Dir([string]$d) {
  if ([string]::IsNullOrWhiteSpace($d)) { return '' }
  return $d.Trim().Trim([char]'"').TrimEnd([char]'\', [char]'/')
}
$RunRoot = Clean-Dir $RunRoot
$scriptDir = Clean-Dir $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($scriptDir)) { $scriptDir = Clean-Dir (Get-Location).Path }

$isAdmin = ([Security.Principal.WindowsPrincipal] [Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
$explicitBaseline = ($RunRoot -and (Test-RuntimeBaseline $RunRoot))

$userCandidates = @()
if ($RunRoot) { $userCandidates += $RunRoot }
if ($scriptDir) { $userCandidates += $scriptDir }
if ($env:LOCALAPPDATA) {
  $userCandidates += (Clean-Dir (Join-Path $env:LOCALAPPDATA 'WhaleDeskDev'))
  $userCandidates += (Clean-Dir (Join-Path $env:LOCALAPPDATA 'Programs\WhaleDesK'))
}

$regUserCandidates = @()
$regMachineCandidates = @()
# NSIS 安装会写卸载注册表项,InstallLocation 是最准的安装目录来源。
foreach ($hive in @('HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall')) {
  try {
    Get-ChildItem $hive -ErrorAction SilentlyContinue | ForEach-Object {
      $props = Get-ItemProperty $_.PSPath -ErrorAction SilentlyContinue
      if ($props -and (($_.PSChildName -like '*WhaleDesK*') -or ($props.DisplayName -like '*WhaleDesK*'))) {
        if ($props.InstallLocation) { $regUserCandidates += (Clean-Dir $props.InstallLocation) }
      }
    }
  } catch {}
}
foreach ($hive in @(
  'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall',
  'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall')) {
  try {
    Get-ChildItem $hive -ErrorAction SilentlyContinue | ForEach-Object {
      $props = Get-ItemProperty $_.PSPath -ErrorAction SilentlyContinue
      if ($props -and (($_.PSChildName -like '*WhaleDesK*') -or ($props.DisplayName -like '*WhaleDesK*'))) {
        if ($props.InstallLocation) { $regMachineCandidates += (Clean-Dir $props.InstallLocation) }
      }
    }
  } catch {}
}
$programFilesCandidates = @()
foreach ($pf in @($env:ProgramFiles, ${env:ProgramFiles(x86)}, "$env:SystemDrive\Program Files")) {
  if ($pf) { $programFilesCandidates += (Clean-Dir (Join-Path $pf 'WhaleDesK')) }
}

$candidates = @()
if ($explicitBaseline -or $isAdmin) {
  $candidates += $userCandidates
  $candidates += $regMachineCandidates
  $candidates += $regUserCandidates
  $candidates += $programFilesCandidates
} else {
  # 非管理员优先选择当前用户可直接写入的目录(如 WhaleDeskDev / LocalAppData)，避免无谓触发 UAC。
  $candidates += $userCandidates
  $candidates += $regUserCandidates
  $candidates += $regMachineCandidates
  $candidates += $programFilesCandidates
}

$chosen = ''
$probed = @()
foreach ($c in $candidates) {
  if (-not $c -or ($probed -contains $c)) { continue }
  $probed += $c
  if (Test-RuntimeBaseline $c) { $chosen = $c; break }
}
if ($chosen) {
  if ($chosen -ne $RunRoot) { Write-Host ("[OK] 找到已安装 baseline: " + $chosen) -ForegroundColor Green }
  $RunRoot = $chosen
} elseif (-not $RunRoot) {
  $RunRoot = $scriptDir
}

# WhaleDesK x64 增量拉取(Windows 机器无需 VS/CMake)。
#
# 原理:CI 的 fast-dev-x64 workflow 每次 push 用 sccache 秒级编译,产出一个
# "product overlay"(WhaleDesK-x64-fast-<sha>):3 个 EXE + 内容文件,不含 Runtime。
# Runtime/AI/Goz 只在首次装一次正式包作 baseline,之后本脚本只拉这个小的 overlay
# 覆盖产品文件 —— 几 MB,几秒钟,不再等 15-20 分钟的完整打包。
#
# 前置(只需一次):
#   1) 装一次完整基线:从 Release 下 WhaleDesK-x64-Setup.exe 安装,或把正式
#      package artifact 解压到 $RunRoot(需含 Runtime\Node\node.exe、Goz\goz.exe、AI\)。
#   2) 准备 GitHub token(读公开 artifact 用):设 $env:GH_TOKEN=<PAT>,或 -Token <PAT>,
#      或在这台机器装 gh 并 gh auth login(脚本会自动 gh auth token)。
#      PAT 只需 public_repo 读权限(仓库是公开的,甚至可不传 token 试匿名)。
#
# 之后每次:双击 FastLoop-x64.cmd 即可。
# 中文输出保障:Windows PowerShell 5.1 控制台默认是 OEM/ANSI 代码页,
# 即使 .cmd 已 chcp 65001,Write-Host 的中文仍可能乱码。这里显式把输出编码
# 设为 UTF-8;PowerShell 7 本来就是 UTF-8,这行是空操作。
try {
  [Console]::OutputEncoding = [System.Text.Encoding]::UTF8
  $OutputEncoding = [System.Text.Encoding]::UTF8
} catch {}
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

# 仅当目标目录当前不可写(例如明确指向 Program Files 下的系统安装目录)时才请求提权;
# 用户目录(如 %LOCALAPPDATA%\WhaleDeskDev)可直接无权限更新，无需 UAC。
if ((-not $isAdmin) -and (-not (Test-DirectoryWritable $RunRoot))) {
  Write-Host ("[INFO] 目标目录无直接写入权限 ($RunRoot)，正在请求管理员权限...") -ForegroundColor Yellow
  $fwdArgs = @('-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"")
  if ($RunRoot) { $fwdArgs += @('-RunRoot', "`"$RunRoot`"") }
  if ($Repo -and $Repo -ne 'GoodLoongStudio/WhaleDesk') { $fwdArgs += @('-Repo', "`"$Repo`"") }
  if ($Token) { $fwdArgs += @('-Token', "`"$Token`"") }
  if ($Lookback -ne 10) { $fwdArgs += @('-Lookback', "$Lookback") }
  if ($NoLaunch) { $fwdArgs += '-NoLaunch' }
  if ($Force) { $fwdArgs += '-Force' }
  try {
    $elevated = Start-Process powershell -Verb RunAs -ArgumentList $fwdArgs -Wait -PassThru
    exit $elevated.ExitCode
  } catch {
    Write-Host ("[FAIL] 无法写入目录 $RunRoot 。如需更新 Program Files，请右键 .cmd 选 '以管理员身份运行'，或把 baseline 放到无需管理员权限的目录(如 $env:LOCALAPPDATA\WhaleDeskDev)。") -ForegroundColor Red
    exit 1
  }
}

function Step([string]$m) { Write-Host ''; Write-Host "==> $m" -ForegroundColor Cyan }
function Pass([string]$m) { Write-Host "[PASS] $m" -ForegroundColor Green }
function Fail([string]$m) { throw $m }
function Get-AuthToken([string]$explicit) {
  if (-not [string]::IsNullOrWhiteSpace($explicit)) { return $explicit }
  if (-not [string]::IsNullOrWhiteSpace($env:GH_TOKEN)) { return $env:GH_TOKEN }
  $gh = Get-Command gh.exe -ErrorAction SilentlyContinue
  if ($gh) {
    try { $t = (& $gh.Source auth token 2>$null).Trim(); if ($t) { return $t } } catch {}
  }
  # 持久 token 文件:和脚本同目录的 .fastdev-token.txt(只存 PAT,一行)。
  # 设一次以后双击即可,不用每次配环境变量。
  $tf = Join-Path $PSScriptRoot '.fastdev-token.txt'
  if (Test-Path $tf -PathType Leaf) {
    try { $t = (Get-Content $tf -Raw).Trim(); if ($t) { return $t } } catch {}
  }
  return ''   # 无 token:artifact 下载会 401,下面会给明确提示
}

Step "WhaleDesK x64 FastLoop  (run: $RunRoot)"

# ---- 0. 前置检查 ------------------------------------------------------------
if (-not (Test-Path $RunRoot -PathType Container)) {
  Fail "运行目录不存在: $RunRoot 。先装一次正式包作 baseline(见脚本头注释)。"
}
$nodeExe = Join-Path $RunRoot 'Runtime\Node\node.exe'
$gozExe  = Join-Path $RunRoot 'Goz\goz.exe'
$runtimeReady = (Test-Path $nodeExe -PathType Leaf) -and (Test-Path $gozExe -PathType Leaf)
if (-not $runtimeReady) {
  Write-Host ('  node.exe : ' + $nodeExe + '  -> ' + (Test-Path $nodeExe -PathType Leaf)) -ForegroundColor Yellow
  Write-Host ('  goz.exe  : ' + $gozExe  + '  -> ' + (Test-Path $gozExe  -PathType Leaf)) -ForegroundColor Yellow
  Write-Host ('  已探测的安装目录: ' + ($probed -join ' | ')) -ForegroundColor Yellow
  Fail ("以上目录都没有 Runtime baseline。FastLoop 只覆盖几 MB 的产品文件,不含 Runtime;必须先装一次完整包。下载并安装: https://github.com/GoodLoongStudio/WhaleDesk/releases/download/v0.1.3/WhaleDesK-x64-Setup.exe  然后再双击本脚本(它会自动找到装好的目录)。")
}
Pass 'Runtime baseline 就绪'

$token = Get-AuthToken $Token
$headers = @{ 'Accept' = 'application/vnd.github+json'; 'X-GitHub-Api-Version' = '2022-11-28' }
if ($token) { $headers['Authorization'] = "Bearer $token"; Pass "GitHub token 已就绪(长度 $($token.Length))" }
else { Write-Host '[INFO] 匿名模式:若下载 artifact 失败,请设 $env:GH_TOKEN 或用 -Token' -ForegroundColor Yellow }

$statePath = Join-Path $RunRoot '.fastdev-state.json'
$state = $null
if (Test-Path $statePath -PathType Leaf) {
  try { $state = Get-Content $statePath -Raw | ConvertFrom-Json } catch {}
}

# ---- 1. 找最新成功的 fast run ----------------------------------------------
Step "查询 $Repo 最新的成功 x64 fast-dev run"
$workflow = 'fast-dev-x64.yml'
try {
  $runsJson = Invoke-RestMethod -Headers $headers `
    -Uri "https://api.github.com/repos/$Repo/actions/workflows/$workflow/runs?per_page=$Lookback&status=success" `
    -TimeoutSec 30
} catch {
  Fail "查询 workflow runs 失败: $($_.Exception.Message)  (检查网络/token)"
}
$runs = @($runsJson.workflow_runs | Where-Object { $_.conclusion -eq 'success' } | Sort-Object created_at -Descending)
if ($runs.Count -eq 0) { Fail '没有找到成功的 x64 fast-dev run。先在 GitHub 触发一次该 workflow。' }
$run = $runs[0]
$sha = $run.head_sha
$shortSha = $sha.Substring(0, [Math]::Min(8, $sha.Length))
Pass "最新 fast run: id=$($run.id) sha=$shortSha created=$($run.created_at)"

# 已是当前版本则跳过(除非 -Force)
if (-not $Force -and $state -and $state.installedSha -eq $sha) {
  Write-Host "已是该版本($shortSha),无需更新。加 -Force 可强制重下。" -ForegroundColor Yellow
  if (-not $NoLaunch) {
    Start-Process (Join-Path $RunRoot 'WhaleDesK.exe') -WorkingDirectory $RunRoot
  }
  exit 0
}

# ---- 2. 找 overlay artifact -------------------------------------------------
Step '定位 product overlay artifact'
try {
  $arts = Invoke-RestMethod -Headers $headers `
    -Uri "https://api.github.com/repos/$Repo/actions/runs/$($run.id)/artifacts?per_page=100" `
    -TimeoutSec 30
} catch { Fail "查询 artifacts 失败: $($_.Exception.Message)" }
$artifactName = "WhaleDesK-x64-fast-$sha"
$art = @($arts.artifacts | Where-Object { $_.name -eq $artifactName -and -not $_.expired } | Select-Object -First 1)
if ($art.Count -eq 0) {
  # 兜底:任何未过期的 x64-fast overlay
  $art = @($arts.artifacts | Where-Object { $_.name -like 'WhaleDesK-x64-fast-*' -and -not $_.expired } | Select-Object -First 1)
}
if ($art.Count -eq 0) { Fail "该 run 没有可用的 x64-fast overlay artifact(可能已过期,retention=3天)。" }
Pass "artifact: $($art[0].name)  $([math]::Round($art[0].size_in_bytes/1MB,1)) MB"

# ---- 3. 下载并覆盖 ----------------------------------------------------------
$temp = Join-Path $env:TEMP ("WhaleDesKFast-" + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $temp | Out-Null
try {
  Step '下载 overlay'
  $zipPath = Join-Path $temp 'overlay.zip'
  try {
    Invoke-WebRequest -Headers $headers -Uri $art[0].archive_download_url -OutFile $zipPath -TimeoutSec 180 -UseBasicParsing
  } catch {
    $msg = $_.Exception.Message
    if ($msg -match '401|Requires authentication|未授权') {
      # artifact 下载(即使公开仓库)也必须 token;匿名只能列表不能下载。
      $tf = Join-Path $PSScriptRoot '.fastdev-token.txt'
      Fail ("下载 artifact 需要 GitHub token(HTTP 401)。二选一后重试:`n  1) 在脚本同目录新建 .fastdev-token.txt,把 PAT 一行贴进去(只需 public_repo 读权限);`n  2) 设环境变量 GH_TOKEN=<PAT> 或用 gh auth login。`n  文件位置: " + $tf + "`n  原始错误: " + $msg)
    }
    Fail 'overlay 下载失败: ' + $msg
  }
  if (-not (Test-Path $zipPath -PathType Leaf)) { Fail 'overlay 下载失败。' }

  Step '解压并覆盖产品文件(不动 Runtime baseline)'
  # 覆盖前必须先停掉常驻进程,否则 Wallpaper.exe 正在运行时文件被占用,
  # ExtractToFile 会抛 IOException 让整个 FastLoop 失败。
  # 最后第 5 步会统一重启;即使 -NoLaunch 也保持停止状态,避免半新半旧。
  foreach ($name in @('WhaleDesK','WhaleDesKWallpaper','WhaleDesKHarness')) {
    $procs = @(Get-Process $name -ErrorAction SilentlyContinue)
    if ($procs.Count -gt 0) {
      $procs | Stop-Process -Force -ErrorAction SilentlyContinue
      Start-Sleep -Milliseconds 300
      Pass "已停止 $name ($($procs.Count) 个进程) 以便覆盖文件"
    }
  }
  # 只覆盖产品文件,绝不删 Runtime/AI/Goz —— 那是 baseline。
  Add-Type -AssemblyName System.IO.Compression.FileSystem
  $zip = [System.IO.Compression.ZipFile]::OpenRead($zipPath)
  try {
    $productRoots = @('WhaleDesK.exe','WhaleDesKWallpaper.exe','WhaleDesKHarness.exe',
                      'Assets','Config','Wallpapers','Widgets','skills','LICENSE','THIRD-PARTY-NOTICES.md')
    foreach ($entry in $zip.Entries) {
      $top = ($entry.FullName -split '/')[0]
      if ($productRoots -notcontains $top) { continue }
      if ([string]::IsNullOrEmpty($entry.Name)) { continue }  # 目录项
      $dest = Join-Path $RunRoot ($entry.FullName -replace '/', '\')
      $parent = Split-Path $dest -Parent
      if (-not (Test-Path $parent -PathType Container)) { New-Item -ItemType Directory -Force -Path $parent | Out-Null }
      [System.IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $dest, $true)
    }
  } finally { $zip.Dispose() }
  Pass '产品文件已覆盖'

  # ---- 4. 自检 --------------------------------------------------------------
  Step '产品自检'
  foreach ($exe in @('WhaleDesK.exe','WhaleDesKWallpaper.exe','WhaleDesKHarness.exe')) {
    $p = Start-Process (Join-Path $RunRoot $exe) -ArgumentList '--self-test' -WorkingDirectory $RunRoot -Wait -PassThru
    if ($p.ExitCode -ne 0) { Fail "$exe --self-test 失败: $($p.ExitCode)" }
    Pass "$exe --self-test"
  }

  # 记 state
  @{ installedSha = $sha; installedAt = (Get-Date).ToUniversalTime().ToString('o'); artifact = $art[0].name } |
    ConvertTo-Json | Set-Content $statePath -Encoding utf8

} finally {
  Remove-Item $temp -Recurse -Force -ErrorAction SilentlyContinue
}

# ---- 5. 启动 ----------------------------------------------------------------
if (-not $NoLaunch) {
  Step '启动'
  foreach ($name in @('WhaleDesK','WhaleDesKWallpaper','WhaleDesKHarness')) {
    Get-Process $name -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  }
  Start-Sleep -Milliseconds 500
  Start-Process (Join-Path $RunRoot 'WhaleDesK.exe') -WorkingDirectory $RunRoot
}

Write-Host ''
Write-Host "========================================" -ForegroundColor Green
Write-Host "  FastLoop READY  (SHA $shortSha)" -ForegroundColor Green
Write-Host "  Run: $RunRoot\WhaleDesK.exe" -ForegroundColor Green
Write-Host "  下次双击 .cmd 即可;已是同版本会自动跳过。" -ForegroundColor Green
Write-Host "========================================" -ForegroundColor Green
