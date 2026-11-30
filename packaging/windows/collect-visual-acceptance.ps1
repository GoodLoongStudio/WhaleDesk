param(
    [string]$OutputDirectory = "",
    [switch]$OpenResult
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if ($env:OS -ne 'Windows_NT') {
    throw 'This visual-acceptance collector must run on Windows.'
}

if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    $stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
    $OutputDirectory = Join-Path ([Environment]::GetFolderPath('Desktop')) "WhaleDesK-Acceptance-$stamp"
}

New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing

$nativeSource = @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class WhaleDesKAcceptanceNative
{
    public delegate bool EnumWindowProc(IntPtr hwnd, IntPtr lParam);

    [StructLayout(LayoutKind.Sequential)]
    public struct RECT
    {
        public int Left;
        public int Top;
        public int Right;
        public int Bottom;
    }

    [DllImport("user32.dll")]
    public static extern bool EnumWindows(EnumWindowProc callback, IntPtr lParam);

    [DllImport("user32.dll")]
    public static extern bool EnumChildWindows(IntPtr parent, EnumWindowProc callback, IntPtr lParam);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetClassName(IntPtr hwnd, StringBuilder className, int maxCount);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetWindowText(IntPtr hwnd, StringBuilder text, int maxCount);

    [DllImport("user32.dll")]
    public static extern bool GetWindowRect(IntPtr hwnd, out RECT rect);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr GetProp(IntPtr hwnd, string name);

    [DllImport("user32.dll")]
    public static extern bool IsWindowVisible(IntPtr hwnd);

    [DllImport("user32.dll")]
    public static extern IntPtr GetParent(IntPtr hwnd);

    [DllImport("user32.dll")]
    public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint processId);

    [DllImport("user32.dll")]
    public static extern uint GetDpiForWindow(IntPtr hwnd);

    [DllImport("user32.dll")]
    public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr dpiContext);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr CreateWindowEx(
        uint exStyle, string className, string windowName, uint style,
        int x, int y, int width, int height,
        IntPtr parent, IntPtr menu, IntPtr instance, IntPtr param);

    [DllImport("user32.dll")]
    public static extern bool DestroyWindow(IntPtr hwnd);

    public static uint MonitorDpi(int x, int y)
    {
        var previous = SetThreadDpiAwarenessContext(new IntPtr(-4)); // PER_MONITOR_AWARE_V2
        IntPtr hwnd = IntPtr.Zero;
        try
        {
            hwnd = CreateWindowEx(
                0, "STATIC", "", 0x80000000u, // WS_POPUP, never shown
                x, y, 1, 1,
                IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero);
            if (hwnd == IntPtr.Zero) return 96;
            var dpi = GetDpiForWindow(hwnd);
            return dpi == 0 ? 96u : dpi;
        }
        finally
        {
            if (hwnd != IntPtr.Zero) DestroyWindow(hwnd);
            if (previous != IntPtr.Zero) SetThreadDpiAwarenessContext(previous);
        }
    }

    public static string ClassName(IntPtr hwnd)
    {
        var buffer = new StringBuilder(512);
        GetClassName(hwnd, buffer, buffer.Capacity);
        return buffer.ToString();
    }

    public static string WindowText(IntPtr hwnd)
    {
        var buffer = new StringBuilder(2048);
        GetWindowText(hwnd, buffer, buffer.Capacity);
        return buffer.ToString();
    }

    public static IntPtr[] AllWindows()
    {
        var values = new HashSet<IntPtr>();
        EnumWindowProc collect = (hwnd, _) =>
        {
            values.Add(hwnd);
            EnumChildWindows(hwnd, (child, __) => { values.Add(child); return true; }, IntPtr.Zero);
            return true;
        };
        EnumWindows(collect, IntPtr.Zero);
        var result = new IntPtr[values.Count];
        values.CopyTo(result);
        return result;
    }
}
'@

Add-Type -TypeDefinition $nativeSource -Language CSharp

function Get-WindowClass([IntPtr]$Hwnd) {
    return [WhaleDesKAcceptanceNative]::ClassName($Hwnd)
}

function Get-WindowTextSafe([IntPtr]$Hwnd) {
    return [WhaleDesKAcceptanceNative]::WindowText($Hwnd)
}

function Get-WindowRectObject([IntPtr]$Hwnd) {
    $rect = New-Object WhaleDesKAcceptanceNative+RECT
    if (-not [WhaleDesKAcceptanceNative]::GetWindowRect($Hwnd, [ref]$rect)) {
        return $null
    }
    return [ordered]@{
        left = $rect.Left
        top = $rect.Top
        right = $rect.Right
        bottom = $rect.Bottom
        width = [Math]::Max(0, $rect.Right - $rect.Left)
        height = [Math]::Max(0, $rect.Bottom - $rect.Top)
    }
}

function Test-WindowProperty([IntPtr]$Hwnd, [string]$Name) {
    return [WhaleDesKAcceptanceNative]::GetProp($Hwnd, $Name) -ne [IntPtr]::Zero
}

function Get-WindowPropertyInt([IntPtr]$Hwnd, [string]$Name) {
    $value = [WhaleDesKAcceptanceNative]::GetProp($Hwnd, $Name)
    if ($value -eq [IntPtr]::Zero) { return 0 }
    return $value.ToInt64()
}

function Get-MonitorSnapshot {
    $result = @()
    foreach ($screen in [System.Windows.Forms.Screen]::AllScreens) {
        $bounds = $screen.Bounds
        $centerX = $bounds.Left + [int]([Math]::Floor($bounds.Width / 2.0))
        $centerY = $bounds.Top + [int]([Math]::Floor($bounds.Height / 2.0))
        $dpi = [uint32][WhaleDesKAcceptanceNative]::MonitorDpi($centerX, $centerY)
        $result += [pscustomobject][ordered]@{
            deviceName = $screen.DeviceName
            primary = $screen.Primary
            left = $bounds.Left
            top = $bounds.Top
            right = $bounds.Right
            bottom = $bounds.Bottom
            width = $bounds.Width
            height = $bounds.Height
            orientation = if ($bounds.Height -gt $bounds.Width) { 'portrait' } else { 'landscape' }
            dpi = $dpi
            scalePercent = [Math]::Round(($dpi / 96.0) * 100.0)
        }
    }
    return @($result | Sort-Object @{Expression='primary';Descending=$true}, left, top)
}

function Test-RectOverlapsMonitor($Rect, $Monitor) {
    if ($null -eq $Rect) { return $false }
    return ($Rect.left -lt $Monitor.right -and
            $Rect.right -gt $Monitor.left -and
            $Rect.top -lt $Monitor.bottom -and
            $Rect.bottom -gt $Monitor.top)
}

function Get-WhaleDesKSurfaceSnapshot {
    $result = @()
    foreach ($hwnd in [WhaleDesKAcceptanceNative]::AllWindows()) {
        $class = Get-WindowClass $hwnd
        if ($class -notin @(
            'WhaleDesK.Native.WidgetSurface',
            'WhaleDesK.Native.WebWallpaperHost'
        )) {
            continue
        }

        [uint32]$windowPid = 0
        [void][WhaleDesKAcceptanceNative]::GetWindowThreadProcessId($hwnd, [ref]$windowPid)
        $parent = [WhaleDesKAcceptanceNative]::GetParent($hwnd)
        $parentClass = if ($parent -ne [IntPtr]::Zero) { Get-WindowClass $parent } else { '' }
        $role = Get-WindowPropertyInt $hwnd 'WhaleDesK.WebSurface.Role'

        $result += [pscustomobject][ordered]@{
            hwnd = ('0x{0:X}' -f $hwnd.ToInt64())
            class = $class
            title = Get-WindowTextSafe $hwnd
            processId = $windowPid
            visible = [WhaleDesKAcceptanceNative]::IsWindowVisible($hwnd)
            dpi = [WhaleDesKAcceptanceNative]::GetDpiForWindow($hwnd)
            rect = Get-WindowRectObject $hwnd
            parentHwnd = if ($parent -eq [IntPtr]::Zero) { $null } else { '0x{0:X}' -f $parent.ToInt64() }
            parentClass = $parentClass
            role = $role
            environmentReady = Test-WindowProperty $hwnd 'WhaleDesK.WebSurface.EnvironmentReady'
            controllerReady = Test-WindowProperty $hwnd 'WhaleDesK.WebSurface.ControllerReady'
            navigationReady = Test-WindowProperty $hwnd 'WhaleDesK.WebSurface.NavigationReady'
            widgetPaintReady = Test-WindowProperty $hwnd 'WhaleDesK.Native.WidgetPaintReady'
        }
    }
    return @($result | Sort-Object class, title, hwnd)
}

function Get-WhaleDesKProcessSnapshot {
    $items = @()
    foreach ($process in @(Get-Process -ErrorAction SilentlyContinue |
                           Where-Object { $_.ProcessName -like 'WhaleDesK*' })) {
        $startTime = $null
        $processPath = $null
        try { $startTime = $process.StartTime.ToString('o') } catch {}
        try { $processPath = $process.Path } catch {}

        $items += [pscustomobject][ordered]@{
            name = $process.ProcessName
            id = $process.Id
            cpuSeconds = [Math]::Round([double]$process.CPU, 3)
            workingSetBytes = [int64]$process.WorkingSet64
            privateMemoryBytes = [int64]$process.PrivateMemorySize64
            handleCount = $process.HandleCount
            startTime = $startTime
            path = $processPath
        }
    }
    return @($items | Sort-Object name, id)
}

function Save-VirtualDesktopScreenshot([string]$Path) {
    $bounds = [System.Windows.Forms.SystemInformation]::VirtualScreen
    if ($bounds.Width -le 0 -or $bounds.Height -le 0) {
        throw 'Windows reported an empty virtual desktop.'
    }

    $bitmap = New-Object System.Drawing.Bitmap $bounds.Width, $bounds.Height
    try {
        $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
        try {
            $graphics.CopyFromScreen(
                $bounds.Left,
                $bounds.Top,
                0,
                0,
                $bounds.Size,
                [System.Drawing.CopyPixelOperation]::SourceCopy)
        }
        finally {
            $graphics.Dispose()
        }
        $bitmap.Save($Path, [System.Drawing.Imaging.ImageFormat]::Png)
    }
    finally {
        $bitmap.Dispose()
    }

    return [ordered]@{
        left = $bounds.Left
        top = $bounds.Top
        width = $bounds.Width
        height = $bounds.Height
    }
}

$monitors = @(Get-MonitorSnapshot)
$surfaceBefore = @(Get-WhaleDesKSurfaceSnapshot)
$processes = @(Get-WhaleDesKProcessSnapshot)

$screenshotPath = Join-Path $OutputDirectory 'desktop.png'
$virtualScreen = Save-VirtualDesktopScreenshot $screenshotPath

$widgetSurfaces = @($surfaceBefore | Where-Object { $_.class -eq 'WhaleDesK.Native.WidgetSurface' })
$wallpaperSurfaces = @($surfaceBefore | Where-Object {
    $_.class -eq 'WhaleDesK.Native.WebWallpaperHost' -and $_.role -eq 1
})

$surfaceWarnings = @()
foreach ($surface in $surfaceBefore) {
    $onMonitor = $false
    foreach ($monitor in $monitors) {
        if (Test-RectOverlapsMonitor $surface.rect $monitor) {
            $onMonitor = $true
            break
        }
    }
    if (-not $onMonitor) {
        $surfaceWarnings += "Surface is outside every monitor: $($surface.class) $($surface.title)"
    }
    if (-not $surface.visible) {
        $surfaceWarnings += "Surface not visible: $($surface.class) $($surface.title)"
    }
    if ($surface.role -eq 2 -and -not $surface.widgetPaintReady) {
        $surfaceWarnings += "Widget PaintReady missing: $($surface.title)"
    }
    if ($surface.class -eq 'WhaleDesK.Native.WebWallpaperHost') {
        if (-not $surface.environmentReady -or
            -not $surface.controllerReady -or
            -not $surface.navigationReady) {
            $surfaceWarnings += "Web surface lifecycle not ready: $($surface.title)"
        }
    }
}

$report = [pscustomobject][ordered]@{
    schema = 1
    generatedAt = (Get-Date).ToString('o')
    machine = $env:COMPUTERNAME
    user = $env:USERNAME
    os = [Environment]::OSVersion.VersionString
    virtualScreen = $virtualScreen
    monitors = $monitors
    screenshot = [IO.Path]::GetFileName($screenshotPath)
    summary = [ordered]@{
        monitorCount = $monitors.Count
        mixedDpi = (@($monitors | Select-Object -ExpandProperty dpi -Unique).Count -gt 1)
        portraitMonitorCount = @($monitors | Where-Object { $_.orientation -eq 'portrait' }).Count
        surfaceCount = $surfaceBefore.Count
        widgetSurfaceCount = $widgetSurfaces.Count
        wallpaperSurfaceCount = $wallpaperSurfaces.Count
        processCount = $processes.Count
        warningCount = $surfaceWarnings.Count
    }
    surfaces = $surfaceBefore
    processes = $processes
    warnings = $surfaceWarnings
    manualChecks = @(
        'Wallpaper composition matches the expected WhaleCloud / NeonCity / MysticMoon visual baseline.',
        'Widgets are above the wallpaper and do not disappear behind desktop icons.',
        'No widget text, border or content is clipped on landscape or portrait monitors.',
        'Drag a widget across monitors with different DPI and confirm its size/text remains readable.',
        'Disable wallpaper and confirm widgets remain visible and interactive.',
        'Restart Explorer, wait for desktop recovery, rerun this collector and compare surfaces/parentClass/rect.',
        'Sleep/resume Windows and rerun this collector to check topology and surface recovery.'
    )
}

$reportPath = Join-Path $OutputDirectory 'acceptance.json'
$report | ConvertTo-Json -Depth 8 | Set-Content -Path $reportPath -Encoding UTF8

$summaryPath = Join-Path $OutputDirectory 'README.txt'
@(
    'WhaleDesK Windows visual acceptance evidence'
    "Generated: $($report.generatedAt)"
    "Screenshot: $screenshotPath"
    "Report: $reportPath"
    ''
    "Monitors: $($report.summary.monitorCount) · mixed DPI=$($report.summary.mixedDpi) · portrait=$($report.summary.portraitMonitorCount)"
    $($monitors | ForEach-Object { "  $($_.deviceName): $($_.width)x$($_.height) @ ($($_.left),$($_.top)) · $($_.dpi) DPI ($($_.scalePercent)%) · $($_.orientation) · primary=$($_.primary)" })
    "Surfaces: $($report.summary.surfaceCount)"
    "Widgets: $($report.summary.widgetSurfaceCount)"
    "Wallpaper surfaces: $($report.summary.wallpaperSurfaceCount)"
    "WhaleDesK processes: $($report.summary.processCount)"
    "Warnings: $($report.summary.warningCount)"
    ''
    'Warnings:'
    $(if ($surfaceWarnings.Count) { $surfaceWarnings | ForEach-Object { "  - $_" } } else { '  (none)' })
    ''
    'Manual checks still required:'
    $($report.manualChecks | ForEach-Object { "  - $_" })
) | Set-Content -Path $summaryPath -Encoding UTF8

Write-Host "WhaleDesK visual acceptance evidence written to:" -ForegroundColor Green
Write-Host "  $OutputDirectory"
Write-Host "  Screenshot: $screenshotPath"
Write-Host "  JSON:       $reportPath"
Write-Host "  Summary:    $summaryPath"
if ($surfaceWarnings.Count -gt 0) {
    Write-Warning "$($surfaceWarnings.Count) runtime warning(s) were recorded."
}

if ($OpenResult) {
    Start-Process explorer.exe -ArgumentList @($OutputDirectory)
}
