[CmdletBinding()]
param(
    [Parameter(Mandatory)][int]$ProcessId,
    [Parameter(Mandatory)]
    [ValidateSet('Capture','ObserveKeys','Minimize','Restore','Activate','IsMinimized','LeaseHold')]
    [string]$Action,
    [string]$OutputPath
)

$ErrorActionPreference = 'Stop'
$target = Get-Process -Id $ProcessId
if ($target.ProcessName -ne 'redclaw_desktop') { throw 'The target is not the owned desktop GUI.' }
$window = $target.MainWindowHandle
if ($window -eq [IntPtr]::Zero) { throw 'The desktop GUI has no main window.' }
Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.Threading;

public static class RedClawCloudTestWindow {
    [StructLayout(LayoutKind.Sequential)]
    private struct Rect { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)]
    private struct Point { public int X, Y; }
    [DllImport("user32.dll")] private static extern bool GetClientRect(IntPtr window, out Rect area);
    [DllImport("user32.dll")] private static extern bool ClientToScreen(IntPtr window, ref Point origin);
    [DllImport("user32.dll")] public static extern bool ShowWindowAsync(IntPtr window, int command);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr window);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr window);
    [DllImport("kernel32.dll")] private static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
    [DllImport("kernel32.dll")] private static extern bool CloseHandle(IntPtr process);
    [DllImport("ntdll.dll")] private static extern int NtSuspendProcess(IntPtr process);
    [DllImport("ntdll.dll")] private static extern int NtResumeProcess(IntPtr process);

    private sealed class Marker {
        public int Left = int.MaxValue, Top = int.MaxValue, Right, Bottom;
        public int Count;
        public int X { get { return (Left + Right) / 2; } }
        public int Y { get { return (Top + Bottom) / 2; } }
        public bool Valid {
            get { return Count >= 18 && Right - Left <= 70 && Bottom - Top <= 70; }
        }
        public void Add(int x, int y) {
            Left = Math.Min(Left, x);
            Top = Math.Min(Top, y);
            Right = Math.Max(Right, x);
            Bottom = Math.Max(Bottom, y);
            Count++;
        }
    }

    public static void StopGuiRenewals(int pid) {
        var process = OpenProcess(0x0800, false, pid);
        if (process == IntPtr.Zero) throw new InvalidOperationException("Could not open owned Controller GUI.");
        try {
            if (NtSuspendProcess(process) != 0)
                throw new InvalidOperationException("Could not suspend owned Controller GUI.");
            try { Thread.Sleep(4250); }
            finally {
                if (NtResumeProcess(process) != 0)
                    throw new InvalidOperationException("Could not resume owned Controller GUI.");
            }
        } finally { CloseHandle(process); }
    }

    private static Rectangle strip;

    public static bool CaptureBoard(IntPtr window, string output) {
        Rect client;
        var origin = new Point();
        if (!GetClientRect(window, out client) || !ClientToScreen(window, ref origin))
            return false;
        var width = client.Right - client.Left;
        var height = client.Bottom - client.Top;
        if (width < 200 || height < 120) return false;
        using (var screen = new Bitmap(width, height, PixelFormat.Format24bppRgb))
        using (var graphics = Graphics.FromImage(screen)) {
            graphics.CopyFromScreen(origin.X, origin.Y, 0, 0, screen.Size);
            var magenta = new Marker();
            var cyan = new Marker();
            var yellow = new Marker();
            var green = new Marker();
            for (var y = 0; y < height; y += 2) {
                for (var x = 0; x < width; x += 2) {
                    var p = screen.GetPixel(x, y);
                    if (p.R > 170 && p.B > 170 && p.G < 100) magenta.Add(x, y);
                    else if (p.G > 170 && p.B > 170 && p.R < 100) cyan.Add(x, y);
                    else if (p.R > 170 && p.G > 170 && p.B < 100) yellow.Add(x, y);
                    else if (p.G > 175 && p.R < 100 && p.B < 100) green.Add(x, y);
                }
            }
            if (!magenta.Valid || !cyan.Valid || !yellow.Valid || !green.Valid ||
                Math.Abs(magenta.X - yellow.X) > 22 || Math.Abs(cyan.X - green.X) > 22 ||
                Math.Abs(magenta.Y - cyan.Y) > 22 || Math.Abs(yellow.Y - green.Y) > 22 ||
                cyan.X - magenta.X < 230 || yellow.Y - magenta.Y < 105)
                return false;
            if (output == null) {
                // Convert the test board's registration markers to screen pixels.
                double dx = (cyan.X - magenta.X) / 605.0;
                double dy = (yellow.Y - magenta.Y) / 290.0;
                strip = new Rectangle(origin.X + magenta.X + (int)Math.Round(82 * dx),
                    origin.Y + magenta.Y + (int)Math.Round(258 * dy),
                    (int)Math.Round(440 * dx), 1);
                return true;
            }
            var board = Rectangle.FromLTRB(
                Math.Max(magenta.Right, yellow.Right) + 4, Math.Max(magenta.Y, cyan.Y),
                Math.Min(cyan.Left, green.Left) - 4, Math.Min(yellow.Y, green.Y));
            using (var cropped = screen.Clone(board, screen.PixelFormat)) {
                cropped.Save(output, ImageFormat.Png);
            }
            return true;
        }
    }

    // Export only validated counter transitions, never desktop pixels.
    public static void ObserveKeys(IntPtr window, string output) {
        for (int retry = 0; !CaptureBoard(window, null); retry++) {
            if (retry == 8) throw new InvalidOperationException("Missing board markers");
            Thread.Sleep(250);
        }
        var clock = System.Diagnostics.Stopwatch.StartNew();
        long frequency = System.Diagnostics.Stopwatch.Frequency;
        using (var records = new System.IO.StreamWriter(output))
        using (var bitmap = new Bitmap(strip.Width, 1, PixelFormat.Format24bppRgb))
        using (var graphics = Graphics.FromImage(bitmap)) {
            int last = -1;
            while (clock.ElapsedMilliseconds < 94000) {
                graphics.CopyFromScreen(strip.X, strip.Y, 0, 0, strip.Size);
                long stamp = (long)(System.Diagnostics.Stopwatch.GetTimestamp() * 1000000.0 / frequency);
                int bits = 0;
                bool valid = true;
                for (int i = 0; i < 22; ++i) {
                    int value = bitmap.GetPixel((2*i+1)*strip.Width/44, 0).G;
                    if (value > 80 && value < 175) valid = false;
                    if (value >= 175) bits |= 1 << i;
                }
                int count = bits & 2047;
                if (valid && count > last && (count ^ (bits >> 11)) == 2047) {
                    records.WriteLine("{0} {1}", count, stamp);
                    last = count;
                }
                Thread.Sleep(15);
            }
        }
    }
}
'@ -ReferencedAssemblies System.Drawing

switch ($Action) {
    'ObserveKeys' {
        if ($env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or -not $OutputPath) {
            throw 'The counter reader requires a disposable cloud runner.'
        }
        [RedClawCloudTestWindow]::ObserveKeys($window, $OutputPath)
    }
    'Capture' {
        if (-not $OutputPath) { throw 'Capture needs an output path.' }
        [RedClawCloudTestWindow]::CaptureBoard($window, $OutputPath)
    }
    'Minimize' { [RedClawCloudTestWindow]::ShowWindowAsync($window, 6) }
    'Restore' {
        $restored = [RedClawCloudTestWindow]::ShowWindowAsync($window, 9)
        $null = [RedClawCloudTestWindow]::SetForegroundWindow($window)
        $restored
    }
    'Activate' { [RedClawCloudTestWindow]::SetForegroundWindow($window) }
    'IsMinimized' { [RedClawCloudTestWindow]::IsIconic($window) }
    'LeaseHold' { [RedClawCloudTestWindow]::StopGuiRenewals($ProcessId) }
}
