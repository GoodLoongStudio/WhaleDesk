param(
    [Parameter(Mandatory = $true)]
    [string]$ProductRoot
)

$ErrorActionPreference = 'Stop'
$exe = Join-Path $ProductRoot 'WhaleDesK.exe'
if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) {
    throw "Creator window smoke cannot find WhaleDesK.exe at '$exe'."
}

Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;
using System.Collections.Generic;

public sealed class WhaleDesKCreatorWindowInfo {
    public IntPtr Handle;
    public string ClassName;
    public string Title;
    public bool Visible;
    public IntPtr Owner;
}

public static class WhaleDesKCreatorWindowProbe {
    public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    static extern bool EnumWindows(EnumWindowsProc callback, IntPtr lParam);

    [DllImport("user32.dll")]
    static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint processId);

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    static extern bool IsWindowVisible(IntPtr hWnd);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern int GetClassName(IntPtr hWnd, StringBuilder className, int maxCount);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern int GetWindowText(IntPtr hWnd, StringBuilder text, int maxCount);

    [DllImport("user32.dll")]
    static extern IntPtr GetWindow(IntPtr hWnd, uint command);

    const uint GW_OWNER = 4;

    public static WhaleDesKCreatorWindowInfo[] Find(uint processId) {
        var result = new List<WhaleDesKCreatorWindowInfo>();
        EnumWindows((hWnd, lParam) => {
            uint ownerPid;
            GetWindowThreadProcessId(hWnd, out ownerPid);
            if (ownerPid != processId) return true;

            var className = new StringBuilder(256);
            GetClassName(hWnd, className, className.Capacity);
            if (!String.Equals(className.ToString(), "WhaleDesK.Native.ContentCreatorDialog",
                               StringComparison.Ordinal)) return true;

            var title = new StringBuilder(512);
            GetWindowText(hWnd, title, title.Capacity);
            result.Add(new WhaleDesKCreatorWindowInfo {
                Handle = hWnd,
                ClassName = className.ToString(),
                Title = title.ToString(),
                Visible = IsWindowVisible(hWnd),
                Owner = GetWindow(hWnd, GW_OWNER)
            });
            return true;
        }, IntPtr.Zero);
        return result.ToArray();
    }
}
'@

function Wait-CreatorWindows {
    param(
        [Parameter(Mandatory = $true)][uint32]$ProcessId,
        [Parameter(Mandatory = $true)][int]$ExpectedCount,
        [int]$TimeoutSeconds = 12
    )
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    do {
        $windows = @([WhaleDesKCreatorWindowProbe]::Find($ProcessId))
        if ($windows.Count -ge $ExpectedCount) { return $windows }
        Start-Sleep -Milliseconds 200
    } while ([DateTime]::UtcNow -lt $deadline)
    return @([WhaleDesKCreatorWindowProbe]::Find($ProcessId))
}

function Invoke-CreatorRequest {
    param([Parameter(Mandatory = $true)][string]$Kind)
    $sender = Start-Process -FilePath $exe -ArgumentList "--content-creator=$Kind" -WorkingDirectory $ProductRoot -PassThru -Wait
    if ($sender.ExitCode -ne 0) {
        throw "Creator hand-off process for '$Kind' failed: exit=$($sender.ExitCode)"
    }
}

$previousLocalAppData = $env:LOCALAPPDATA
$stateBase = Join-Path $env:RUNNER_TEMP 'WhaleDesK-creator-window-smoke'
$env:LOCALAPPDATA = Join-Path $stateBase 'LocalAppData'

try {
    Get-Process WhaleDesK -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 400
    Remove-Item $stateBase -Recurse -Force -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force -Path $env:LOCALAPPDATA | Out-Null

    $appProcess = Start-Process -FilePath $exe -ArgumentList '--startup' -WorkingDirectory $ProductRoot -PassThru
    Start-Sleep -Milliseconds 800
    if ($appProcess.HasExited) {
        throw "WhaleDesK creator host exited during startup: $($appProcess.ExitCode)"
    }

    Invoke-CreatorRequest -Kind 'wallpaper'
    $windows = @(Wait-CreatorWindows -ProcessId ([uint32]$appProcess.Id) -ExpectedCount 1)
    if ($windows.Count -ne 1) {
        throw "Expected exactly one creator after wallpaper request; found $($windows.Count)."
    }
    $wallpaper = $windows[0]
    if (-not $wallpaper.Visible) {
        throw 'Wallpaper creator exists but is not visible.'
    }
    if ($wallpaper.Owner -ne [IntPtr]::Zero) {
        throw "Wallpaper creator is still an owned window (owner=0x$($wallpaper.Owner.ToInt64().ToString('X')))."
    }
    if ($wallpaper.Title -notmatch 'AI 创作') {
        throw "Unexpected wallpaper creator title: '$($wallpaper.Title)'."
    }

    $firstHandle = $wallpaper.Handle
    Invoke-CreatorRequest -Kind 'wallpaper'
    $windows = @(Wait-CreatorWindows -ProcessId ([uint32]$appProcess.Id) -ExpectedCount 1)
    if ($windows.Count -ne 1 -or $windows[0].Handle -ne $firstHandle) {
        throw 'Repeated wallpaper creator request did not reuse the existing window.'
    }

    Invoke-CreatorRequest -Kind 'widget'
    $windows = @(Wait-CreatorWindows -ProcessId ([uint32]$appProcess.Id) -ExpectedCount 1)
    if ($windows.Count -ne 1 -or -not $windows[0].Visible) {
        throw "Expected unified creator window to remain open and visible; found $($windows.Count)."
    }
    if ($windows[0].Handle -ne $firstHandle) {
        throw 'Widget creator request did not reuse the unified AI creator window.'
    }
    if ($windows[0].Title -notmatch 'AI 创作') {
        throw "Unexpected unified creator title after widget request: '$($windows[0].Title)'."
    }
    if ($windows[0].Owner -ne [IntPtr]::Zero) {
        throw "Unified creator is still an owned window (owner=0x$($windows[0].Owner.ToInt64().ToString('X')))."
    }

    Write-Host 'AI creator cross-process window smoke passed: unified window visible/reused for wallpaper & widget; independent top-level window.' -ForegroundColor Cyan
}
catch {
    $details = ($_ | Out-String).Trim()
    $details = $details.Replace('%','%25').Replace("`r",'%0D').Replace("`n",'%0A')
    Write-Host "::error title=AI creator window smoke failed::$details"
    throw
}
finally {
    Get-Process WhaleDesK,WhaleDesKWallpaper,WhaleDesKHarness -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    $env:LOCALAPPDATA = $previousLocalAppData
    Remove-Item $stateBase -Recurse -Force -ErrorAction SilentlyContinue
}
