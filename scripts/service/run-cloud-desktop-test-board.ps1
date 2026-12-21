[CmdletBinding()]
param([Parameter(Mandatory)][string]$Directory, [switch]$WeakKeys)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Windows.Forms,System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.IO;
using System.Windows.Forms;

public sealed class RedClawCloudBoard : Form {
    private readonly int display;
    private readonly string events;
    private readonly Font heading = new Font("Consolas", 28, FontStyle.Bold, GraphicsUnit.Pixel);
    private readonly Font normal = new Font("Consolas", 16, FontStyle.Regular, GraphicsUnit.Pixel);
    private readonly Font small = new Font("Consolas", 12, FontStyle.Regular, GraphicsUnit.Pixel);
    private readonly Font tiny = new Font("Consolas", 10, FontStyle.Regular, GraphicsUnit.Pixel);
    private string mode = "motion";
    private int frame;
    private Keys lastReleased;
    public int StaticPaints { get; private set; }

    public bool WeakKeys { get; set; }
    private int releases;

    private bool Counted(Keys key) {
        return WeakKeys && (int)key >= (int)Keys.F13 && (int)key <= (int)Keys.F22;
    }

    public RedClawCloudBoard(Screen screen, int display, string events) {
        this.display = display;
        this.events = events;
        Text = "RedClaw Test Board " + display;
        FormBorderStyle = FormBorderStyle.None;
        StartPosition = FormStartPosition.Manual;
        Bounds = screen.Bounds;
        AutoScaleMode = AutoScaleMode.None;
        TopMost = true;
        ShowInTaskbar = false;
        KeyPreview = true;
        DoubleBuffered = true;

        KeyDown += (sender, args) => {
            if (args.KeyCode == Keys.F23 || args.KeyCode == Keys.F24 || Counted(args.KeyCode)) {
                Record(args.KeyCode.ToString() + "_down", Point.Empty);
                args.Handled = true;
            }
        };
        KeyUp += (sender, args) => {
            if (args.KeyCode == Keys.F23 || args.KeyCode == Keys.F24 || Counted(args.KeyCode)) {
                Record(args.KeyCode.ToString() + "_up", Point.Empty);
                if (Counted(args.KeyCode)) releases++;
                lastReleased = args.KeyCode;
                Invalidate();
                args.Handled = true;
            }
        };
        MouseDown += (sender, args) => {
            Activate();
            Focus();
            Record("click", args.Location);
        };
    }

    private void Record(string kind, Point point) {
        long ticks = System.Diagnostics.Stopwatch.GetTimestamp();
        long us = (long)(ticks * 1000000.0 / System.Diagnostics.Stopwatch.Frequency);
        File.AppendAllText(events, DateTimeOffset.UtcNow.ToString("o") + " " + kind + " display=" + display
            + " steady_us=" + us + " x=" + point.X + " y=" + point.Y + Environment.NewLine);
    }

    public void Tick(string nextMode) {
        if (nextMode == "motion" || nextMode != mode) {
            if (nextMode == "static" && mode != nextMode && display == 1) {
                // The Host GUI starts after the board. Restore its z-order
                // before the remote focus click, without generating input.
                TopMost = false;
                TopMost = true;
                Activate();
            }
            mode = nextMode;
            frame++;
            Invalidate();
        }
    }

    protected override void OnPaint(PaintEventArgs args) {
        var g = args.Graphics;
        var width = ClientSize.Width;
        var height = ClientSize.Height;
        var left = Math.Max(15, (width - 640) / 2);
        var right = Math.Min(width - 40, left + 605);
        var top = Math.Max(15, (height - 430) / 2);
        var bottom = Math.Min(height - 40, top + 290);
        g.Clear(Color.FromArgb(236, 238, 242));
        g.FillRectangle(Brushes.Magenta, left, top, 28, 28);
        g.FillRectangle(Brushes.Cyan, right, top, 28, 28);
        g.FillRectangle(Brushes.Yellow, left, bottom, 28, 28);
        g.FillRectangle(Brushes.Lime, right, bottom, 28, 28);
        g.DrawString("FIELD-STATIC-78251  DISPLAY " + display, heading, Brushes.Black, left + 46, top + 49);
        g.DrawString("16 px  Pack my box with five dozen liquor jugs.  01852963",
            normal, Brushes.Black, left + 49, top + 102);
        g.DrawString("12 px  Pack my box with five dozen liquor jugs.  mW8K 4G7Q9",
            small, Brushes.Black, left + 49, top + 137);
        g.DrawString("10 px  Pack my box with five dozen liquor jugs.  mW8K 4G7Q9",
            tiny, Brushes.Black, left + 49, top + 172);
        for (var x = left + 52; x < right - 52; x += 3)
            g.DrawLine(Pens.Black, x, top + 206, x, top + 246);

        // This tile changes only on actual delivery of the remote key-up to
        // the form. The controller checks the decoded pixels, never the ACK.
        if (lastReleased == Keys.F23 || lastReleased == Keys.F24) {
            g.FillRectangle(lastReleased == Keys.F23 ? Brushes.Blue : Brushes.Red,
                (left + right) / 2 - 20, top + 15, 68, 30);
        }
        if (WeakKeys) {
            // The complementary half detects unreadable or partially updated strips.
            for (int i = 0; i < 22; ++i) {
                bool white = ((releases >> (i % 11)) & 1) != 0;
                g.FillRectangle(white != (i >= 11) ? Brushes.White : Brushes.Black,
                    left + 96 + i * 20, top + 262, 20, 20);
            }
        }
        if (mode != "motion") {
            StaticPaints++;
            return;
        }

        var motionTop = bottom + 35;
        var availableHeight = Math.Max(1, height - motionTop);
        for (var i = 0; i < 72; i++) {
            var x = (i * 1153 + frame * (11 + i % 23)) % Math.Max(1, width);
            var y = motionTop + (i * 651 + frame * (7 + i % 9)) % availableHeight;
            using (var brush = new SolidBrush(Color.FromArgb(64 + i % 7 * 24, 92 + i % 6 * 12, 112 + i % 5 * 26))) {
                g.FillEllipse(brush, x, y, 75 + i % 54, 20 + i % 65);
            }
        }
    }
}
'@

$modePath = Join-Path $Directory 'mode.txt'
$eventsPath = Join-Path $Directory 'fixture-input.log'
$statePath = Join-Path $Directory 'fixture-state.json'
$mode = 'motion'
$forms = @()
$primary = $null
foreach ($screen in ([Windows.Forms.Screen]::AllScreens | Sort-Object Primary -Descending)) {
    $form = [RedClawCloudBoard]::new($screen, $forms.Count + 1, $eventsPath)
    $form.WeakKeys = [bool]$WeakKeys
    $form.Show()
    $forms += $form
    if ($screen.Primary) { $primary = $form }
}
if ($primary) { $primary.Activate() }

$timer = [Windows.Forms.Timer]::new()
$timer.Interval = 20
$deadline = [DateTimeOffset]::UtcNow.AddMinutes(12)
$lastModeWrite = [datetime]::MinValue
$nextState = [DateTimeOffset]::MinValue
$timer.Add_Tick({
    $now = [DateTimeOffset]::UtcNow
    if ($now -ge $deadline) {
        $timer.Stop()
        foreach ($form in $forms) { $form.Close() }
        [Windows.Forms.Application]::ExitThread()
        return
    }
    if (Test-Path -LiteralPath $modePath) {
        $time = (Get-Item -LiteralPath $modePath).LastWriteTimeUtc
        if ($time -ne $script:lastModeWrite) {
            $script:lastModeWrite = $time
            $script:mode = (Get-Content -LiteralPath $modePath -Raw).Trim()
        }
    }
    foreach ($form in $forms) { $form.Tick($script:mode) }
    if ($now -ge $script:nextState) {
        $script:nextState = $now.AddSeconds(1)
        [ordered]@{
            mode = $script:mode
            displays = $forms.Count
            static_paints = $primary.StaticPaints
        } | ConvertTo-Json -Compress | Set-Content -LiteralPath $statePath -Encoding UTF8
    }
})
$timer.Start()
[Windows.Forms.Application]::Run()
$timer.Dispose()
