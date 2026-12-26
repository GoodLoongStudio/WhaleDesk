param(
    [Parameter(Mandatory = $true)][string]$Destination,
    [Parameter(Mandatory = $true)][ValidateSet('x64','arm64')][string]$Architecture
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Assert-File([string]$Relative) {
    $path = Join-Path $Destination $Relative
    if (-not (Test-Path $path -PathType Leaf)) { throw "Package staging is missing: $Relative" }
}

foreach ($relative in @(
    'WhaleDesK.exe',
    'WhaleDesKWallpaper.exe',
    'WhaleDesKHarness.exe',
    'Assets\WhaleWhale.ico',
    'Assets\WhaleWhale.png',
    'UI\index.html',
    'UI\styles.css',
    'UI\app.js'
)) { Assert-File $relative }

& (Join-Path $PSScriptRoot 'prepare-runtime-base.ps1') -DeployDir $Destination -Architecture $Architecture
if ($LASTEXITCODE -ne 0) { throw "Base Runtime staging failed with exit code $LASTEXITCODE" }

& (Join-Path $PSScriptRoot 'build-agent-runtime.ps1') -Root $Destination -Architecture $Architecture
if ($LASTEXITCODE -ne 0) { throw "Agent Runtime staging failed with exit code $LASTEXITCODE" }

& (Join-Path $PSScriptRoot 'verify-no-bundled-local-models.ps1') -Root $Destination
if ($LASTEXITCODE -ne 0) { throw "Local model exclusion gate failed with exit code $LASTEXITCODE" }

foreach ($relative in @(
    'Runtime\Node\node.exe',
    'AI\package.json',
    'AI\package-lock.json',
    'AI\node_modules\@deepseek-ai\dsh\lib\bin.js',
    'AI\node_modules\pi\dist\cli.js',
    'Index\WhaleDesKIndex.exe',
    'Index\WhaleDesKIndexd.exe',
    'skills\README.md',
    'skills\whaledesk-creator\SKILL.md',
    'skills\whaledesk-creator\references\recipes-and-craft.md',
    'skills\whaledesk-creator\references\web-wallpapers.md',
    'skills\whaledesk-creator\scripts\validate_package.py',
    'skills\whaledesk-creator\scripts\pack_package.py',
    'skills\whaledesk-creator\scripts\scaffold_package.py',
    'skills\whaledesk-creator\scripts\install_package.py',
    'skills\whaledesk-creator\templates\wallpaper-webgl-shader\manifest.json',
    'skills\whaledesk-creator\templates\wallpaper-webgl-shader\index.html',
    'skills\whaledesk-creator\templates\wallpaper-webgl-shader\parameters.json',
    'skills\content-package-basics\SKILL.md',
    'skills\wallpaper-content\SKILL.md',
    'skills\widget-content\SKILL.md',
    'skills\content-review\SKILL.md'
)) { Assert-File $relative }

# The staged skill set must match the closed allowlist in
# src/ai/tools/NativeTools.cpp (kContentSkills). A skill that exists in the repo but
# is neither staged nor allowlisted is unreachable at runtime; one that is staged but
# not allowlisted is dead weight. Both directions fail the build.
$expectedSkills = @('whaledesk-creator', 'content-package-basics', 'wallpaper-content', 'widget-content', 'content-review')
$stagedSkills = @(Get-ChildItem (Join-Path $Destination 'skills') -Directory | Select-Object -ExpandProperty Name)
$missing = @($expectedSkills | Where-Object { $stagedSkills -notcontains $_ })
if ($missing.Count -gt 0) { throw "Staged skills are missing: $($missing -join ', ')" }
$unexpected = @($stagedSkills | Where-Object { $expectedSkills -notcontains $_ })
if ($unexpected.Count -gt 0) { throw "Staged skill is absent from the kContentSkills allowlist: $($unexpected -join ', ')" }
foreach ($skill in $expectedSkills) {
    # Get-Content -TotalCount 返回的是字符串数组,而 `$array -notmatch 're'` 在
    # PowerShell 里是「过滤」不是「布尔判断」—— 它返回不匹配的元素。前 6 行里只有
    # 一行是 name:,于是结果是非空数组、恒为真值,这里必然 throw。先 join 成单个
    # 字符串,并用 (?m) 让 ^/$ 按行锚定。
    $head = (Get-Content (Join-Path $Destination "skills\$skill\SKILL.md") -TotalCount 6) -join "`n"
    if ($head -notmatch ('(?m)^name:\s*' + [regex]::Escape($skill) + '\s*$')) {
        throw "SKILL.md frontmatter name does not match its directory: skills\$skill"
    }
}
Write-Host "Content skills staged and allowlist-consistent: $($expectedSkills -join ', ')" -ForegroundColor Cyan

# Every staged wallpaper image must be real image data, not a Git LFS pointer
# stub. These assets are LFS-tracked (see .gitattributes), so on a machine where
# `git lfs pull` never ran, a ~130-byte pointer would be staged and installed
# as-is. A pointer installs without error — it just paints nothing, which is the
# hardest kind of wallpaper bug to report.
#
# Enumerated from what is actually in the destination rather than a hand-written
# list. The previous version named 4 of the 15 wallpaper images, so a botched LFS
# pull in the other 11 was invisible; a list that has to be updated by hand every
# time a package gains a layer is a list that will not be.
$wallpapersDir = Join-Path $Destination 'Wallpapers'
if (Test-Path $wallpapersDir -PathType Container) {
    $wallpaperImages = @(Get-ChildItem $wallpapersDir -Recurse -File |
        Where-Object { $_.Extension -in '.png', '.jpg', '.jpeg', '.webp', '.gif' })
    foreach ($image in $wallpaperImages) {
        if ($image.Length -lt 1024) {
            throw "Wallpaper image still looks like an LFS pointer: $($image.FullName)"
        }
    }
    Write-Host "Wallpaper images all real, not LFS pointers: $($wallpaperImages.Count)" -ForegroundColor Cyan
} else {
    Write-Host 'No built-in Wallpapers directory staged.' -ForegroundColor Cyan
}

if (Test-Path (Join-Path $Destination 'node_modules')) {
    throw 'Install-root node_modules must not exist.'
}

Write-Host "Windows $Architecture package staging ready: $Destination" -ForegroundColor Green
