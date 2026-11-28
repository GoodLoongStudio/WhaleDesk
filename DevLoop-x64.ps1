param(
  [string]$RepoRoot   = 'C:\dev\WhaleDesk',       # 仓库 clone 位置(只需 clone 一次)
  [string]$BuildRoot  = 'C:\b\WhaleDesK\x64-fast',  # 持久 build 目录:保留 CMake 缓存和 .obj 实现增量
  [string]$RunRoot    = 'C:\WhaleDesKDevX64',        # 持久运行目录:保留 Runtime/AI/Goz baseline
  [switch]$NoPull,
  [switch]$NoLaunch,
  [switch]$FullStage                                 # 强制重做一次完整 stage(首次或 Runtime 坏了时用)
)

# WhaleDesK x64 增量开发循环。
#
# 解决"每次打包 15-20 分钟太慢":发布包(full package)跑完整链 —— configure、
# 全量 build、stage Runtime/AI/Goz、自检、NSIS、MSIX。开发迭代根本不需要这些,
# 只要把变化的几个 .cpp 重新编译、把新 EXE 覆盖到运行目录即可。
#
# 加速点:
#   1) BuildRoot 持久存在。CMake 缓存 + .obj 不删 —— 第二次起 cmake --build 只编
#      变化的目标,通常几秒到几十秒。
#   2) RunRoot 持久存在。Runtime/AI/Goz/内容包是"baseline",只在首次(或 -FullStage)
#      用 stage.ps1 拉一次;之后只把新 EXE 覆盖进去。
#   3) 装了 sccache 就自动用作编译器 launcher,跨仓库/跨机器复用编译缓存。
#
# 前置:Windows + VS 2022(C++ 桌面工作负载)+ CMake + Git。sccache 可选。
# 中文输出保障:见 FastLoop-x64.ps1 的同名段落。
try {
  [Console]::OutputEncoding = [System.Text.Encoding]::UTF8
  $OutputEncoding = [System.Text.Encoding]::UTF8
} catch {}
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Step([string]$m) { Write-Host ''; Write-Host "==> $m" -ForegroundColor Cyan }
function Pass([string]$m) { Write-Host "[PASS] $m" -ForegroundColor Green }
function Fail([string]$m) { throw $m }

# 仓库根目录:脚本就在仓库里时,优先用脚本所在目录 —— 这样无论 clone 到哪个
# 盘/路径都不用改。仅当脚本所在目录不是仓库时才回退到 -RepoRoot 参数。
$here = (Resolve-Path (Join-Path $PSScriptRoot '.')).Path
if (Test-Path (Join-Path $here '.git') -PathType Container) {
  $RepoRoot = $here
}
if (-not (Test-Path (Join-Path $RepoRoot '.git') -PathType Container)) {
  Fail "RepoRoot 不是 git 仓库: $RepoRoot  (把本脚本放进仓库,或用 -RepoRoot 指向 clone 位置)"
}
Set-Location $RepoRoot

Step "WhaleDesK x64 DevLoop  (repo: $RepoRoot)"

# ---- 0. preflight -----------------------------------------------------------
foreach ($n in @('git','cmake')) {
  if (-not (Get-Command "$n.exe" -ErrorAction SilentlyContinue)) {
    Fail "Missing tool: $n.exe  (安装 VS 2022 C++ 工作负载 + CMake + Git)"
  }
}
$sccache = Get-Command sccache.exe -ErrorAction SilentlyContinue
if ($sccache) { Pass "sccache 可用: $($sccache.Source)" }
else { Write-Host "[INFO] 未装 sccache —— 用本地 .obj 增量也够快(不做跨机器缓存)" -ForegroundColor Yellow }
Pass 'Core tools present'

if (-not $NoPull) {
  Step 'git pull --ff-only'
  & git pull --ff-only
  if ($LASTEXITCODE -ne 0) { Fail 'git pull 失败。先处理本地改动(git stash / commit)再重跑。' }
}
$sha = (& git rev-parse --short HEAD).Trim()
$fullSha = (& git rev-parse HEAD).Trim()
Pass "源码: main @ $sha ($fullSha)"

# ---- 1. configure(仅首次;之后 CMake 缓存已在,秒过)-------------------------
$cacheFile = Join-Path $BuildRoot 'CMakeCache.txt'
if (-not (Test-Path $cacheFile -PathType Leaf)) {
  Step "首次 configure -> $BuildRoot"
  New-Item -ItemType Directory -Force -Path $BuildRoot | Out-Null
  $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
  $vsRoot = ''
  if (Test-Path $vswhere -PathType Leaf) {
    $vsRoot = (& $vswhere -latest -products * -property installationPath | Select-Object -First 1).Trim()
  }
  $ninja = Get-Command ninja.exe -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty Source
  if (-not $ninja -and $vsRoot) {
    $candidate = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
    if (Test-Path $candidate -PathType Leaf) { $ninja = $candidate }
  }
  if ($ninja) {
    $genArgs = @('-S', $RepoRoot, '-B', $BuildRoot, '-G', 'Ninja',
                 '-DCMAKE_BUILD_TYPE=Release', "-DCMAKE_MAKE_PROGRAM=$ninja")
    if ($sccache) { $genArgs += '-DCMAKE_CXX_COMPILER_LAUNCHER=sccache' }
    Write-Host '  使用 Ninja 生成器(快)'
    & cmake @genArgs
  } else {
    # Ninja 不在 PATH 时用 VS generator,走 cmake --preset x64 的等价配置。
    Write-Host '  未找到 Ninja,用 Visual Studio 17 2022 生成器'
    $genArgs = @('-S', $RepoRoot, '-B', $BuildRoot, '-G', 'Visual Studio 17 2022', '-A', 'x64',
                 "-DCMAKE_INSTALL_PREFIX=$RunRoot")
    & cmake @genArgs
  }
  if ($LASTEXITCODE -ne 0) { Fail 'CMake configure 失败。' }
  Pass '首次 configure 完成'
} else {
  Pass "复用已有 CMake 缓存: $BuildRoot (增量)"
}

# ---- 2. build(增量:只编变化的目标)-----------------------------------------
Step '增量编译 3 个 EXE'
& cmake --build $BuildRoot --config Release --target WhaleDesK WhaleDesKWallpaper WhaleDesKHarness --parallel
if ($LASTEXITCODE -ne 0) { Fail '编译失败。' }
Pass '编译 OK'

# ---- 3. 定位产物并把产品文件覆盖到 RunRoot ---------------------------------
# CMake 产物位置:Ninja 在 $BuildRoot 根,VS generator 在 $BuildRoot\Release。
$exeSource = $BuildRoot
if (Test-Path (Join-Path $BuildRoot 'Release\WhaleDesK.exe') -PathType Leaf) {
  $exeSource = Join-Path $BuildRoot 'Release'
}
$needFullStage = $FullStage
foreach ($exe in @('WhaleDesK.exe','WhaleDesKWallpaper.exe','WhaleDesKHarness.exe')) {
  if (-not (Test-Path (Join-Path $exeSource $exe) -PathType Leaf)) {
    Fail "找不到编译产物: $(Join-Path $exeSource $exe)"
  }
}
$runtimeReady = (Test-Path (Join-Path $RunRoot 'Runtime\Node\node.exe') -PathType Leaf) -and
                (Test-Path (Join-Path $RunRoot 'Goz\goz.exe') -PathType Leaf)
if (-not $runtimeReady -or $needFullStage) {
  Step '首次/强制:完整 stage(Runtime/AI/Goz + 内容包),只做这一次'
  & cmake --install $BuildRoot --config Release --prefix $RunRoot
  if ($LASTEXITCODE -ne 0) { Fail 'cmake --install 失败。' }
  & (Join-Path $RepoRoot 'packaging\windows\stage.ps1') -Destination $RunRoot -Architecture x64
  if ($LASTEXITCODE -ne 0) { Fail 'stage.ps1 失败。' }
  Pass 'Runtime baseline 就绪'
} else {
  Pass '复用已有 Runtime/AI/Goz baseline'
}

# 增量:把新编译的 EXE 覆盖进去(产品文件随源码变化,每次都覆盖)。
Step '覆盖产品 EXE 到运行目录'
foreach ($exe in @('WhaleDesK.exe','WhaleDesKWallpaper.exe','WhaleDesKHarness.exe')) {
  Copy-Item (Join-Path $exeSource $exe) (Join-Path $RunRoot $exe) -Force
}
Pass 'EXE 已覆盖'

# 内容/配置/skills 也可能变 —— 用 diff 只覆盖变化的(增量)。
Step '同步变化的内容文件(assets/config/skills)'
if (Test-Path (Join-Path $BuildRoot '.devloop-last-sha') -PathType Leaf) {
  $lastSha = (Get-Content (Join-Path $BuildRoot '.devloop-last-sha') -Raw).Trim()
  & git diff --name-only "$lastSha..HEAD" -- assets/ config/ skills/ 2>$null | ForEach-Object {
    $rel = $_
    $src = Join-Path $RepoRoot $rel
    if (Test-Path $src -PathType Leaf) {
      # install 规则里 assets/app -> Assets, wallpapers -> Wallpapers, ...
      $dest = $rel -replace '^assets/app/', 'Assets/' -replace '^assets/wallpapers/', 'Wallpapers/' `
                   -replace '^assets/widgets/', 'Widgets/' -replace '^config/', 'Config/'
      $destPath = Join-Path $RunRoot $dest
      $parent = Split-Path $destPath -Parent
      if (-not (Test-Path $parent -PathType Container)) { New-Item -ItemType Directory -Force -Path $parent | Out-Null }
      Copy-Item $src $destPath -Force
    }
  }
} else {
  # 首次没有上次 SHA,内容已在完整 stage 里覆盖过。
}
$fullSha | Set-Content (Join-Path $BuildRoot '.devloop-last-sha') -Encoding ascii

# ---- 4. 自检 ----------------------------------------------------------------
Step '产品自检'
foreach ($exe in @('WhaleDesK.exe','WhaleDesKWallpaper.exe','WhaleDesKHarness.exe')) {
  $p = Start-Process (Join-Path $RunRoot $exe) -ArgumentList '--self-test' -WorkingDirectory $RunRoot -Wait -PassThru
  if ($p.ExitCode -ne 0) { Fail "$exe --self-test 失败: $($p.ExitCode)" }
  Pass "$exe --self-test"
}

# ---- 5. 启动 ----------------------------------------------------------------
if ($NoLaunch) {
  Write-Host ''
  Write-Host "READY (未启动): $RunRoot\WhaleDesK.exe" -ForegroundColor Yellow
  exit 0
}
Step '启动'
foreach ($name in @('WhaleDesK','WhaleDesKWallpaper','WhaleDesKHarness')) {
  Get-Process $name -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
}
Start-Sleep -Milliseconds 500
Start-Process (Join-Path $RunRoot 'WhaleDesK.exe') -WorkingDirectory $RunRoot

Write-Host ''
Write-Host "========================================" -ForegroundColor Green
Write-Host "  DevLoop READY  (SHA $sha)" -ForegroundColor Green
Write-Host "  Run: $RunRoot\WhaleDesK.exe" -ForegroundColor Green
Write-Host "  下次只需 git pull + 双击本脚本(增量秒级)" -ForegroundColor Green
Write-Host "========================================" -ForegroundColor Green
