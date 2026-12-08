<#
.SYNOPSIS
  Compares two benchmark runs: frame times (avg / 1% low / 0.1% low) and the screenshots taken at fixed times.

.DESCRIPTION
  Offline only: reads what a benchmark run wrote, the game is not started.
  A run is a folder written by the benchmark with screenshots on (logs\bench\<game>_bench_<date>\: frames.csv plus
  shot_<seconds>s.png), or just the frame-time .csv of a run without screenshots.

  Frame times: the first -WarmupSec seconds (default 5: streaming and frame-generation history settling after the
  checkpoint load) are dropped before the statistics. Lows are CapFrameX style: the fps of the average of the slowest
  1% / 0.1% of frame times.

  Screenshots (same file name in both runs): plain RMS of the RGB difference (0-255 scale), plus a noise-tolerant
  score: the image is cut into 16 x 16 tiles and the MEDIAN tile RMS is reported. Particles, muzzle flashes and AI
  that differ between runs change a few tiles, so they move the plain RMS but hardly the median; a real rendering
  change (lighting, a broken shader, a different colour grade) moves most tiles. A shot is flagged when the median
  tile RMS is above -Threshold, or when more than -TileFrac of the tiles are above -Threshold * 2. The benchmark is
  not fully deterministic (PPU / SPU threads run at host speed), so compare the median, not the plain RMS.

.EXAMPLE
  powershell -File tools\bench_compare.ps1 logs\bench\R2_bench_20261208_120000 logs\bench\R2_bench_20261209_090000
.EXAMPLE
  powershell -File tools\bench_compare.ps1 runA runB -WarmupSec 10 -Threshold 6 -Html compare.html
#>
param(
    [Parameter(Mandatory = $true, Position = 0)][string]$RunA,
    [Parameter(Mandatory = $true, Position = 1)][string]$RunB,
    [double]$WarmupSec = 5,
    [double]$Threshold = 4.0,
    [double]$TileFrac = 0.25,
    [int]$Tiles = 16,
    [string]$Html = ""
)
$ErrorActionPreference = 'Stop'
if ($PSVersionTable.PSEdition -eq 'Core') {   # the image diff uses System.Drawing (GDI+): run in Windows PowerShell
    & "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File $PSCommandPath @PSBoundParameters
    exit $LASTEXITCODE
}
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
public static class BenchImgDiff {
    // returns { plain RMS, median tile RMS, share of tiles above hi } (RGB, 0..255); null if the sizes differ
    public static double[] Diff(string a, string b, int tiles, double hi) {
        using (var ba = new Bitmap(a)) using (var bb = new Bitmap(b)) {
            if (ba.Width != bb.Width || ba.Height != bb.Height) return null;
            int w = ba.Width, h = ba.Height;
            var r = new Rectangle(0, 0, w, h);
            var da = ba.LockBits(r, ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
            var db = bb.LockBits(r, ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
            var pa = new byte[da.Stride * h]; var pb = new byte[db.Stride * h];
            Marshal.Copy(da.Scan0, pa, 0, pa.Length); Marshal.Copy(db.Scan0, pb, 0, pb.Length);
            ba.UnlockBits(da); bb.UnlockBits(db);
            var ts = new double[tiles * tiles]; var tn = new long[tiles * tiles];
            double sum = 0;
            for (int y = 0; y < h; y++) {
                int ty = Math.Min(tiles - 1, y * tiles / h);
                for (int x = 0; x < w; x++) {
                    int i = y * da.Stride + x * 4, j = y * db.Stride + x * 4;
                    double e = 0;
                    for (int c = 0; c < 3; c++) { double d = pa[i + c] - pb[j + c]; e += d * d; }
                    e /= 3.0; sum += e;
                    int t = ty * tiles + Math.Min(tiles - 1, x * tiles / w);
                    ts[t] += e; tn[t]++;
                }
            }
            var tr = new double[ts.Length]; int over = 0;
            for (int t = 0; t < ts.Length; t++) { tr[t] = tn[t] > 0 ? Math.Sqrt(ts[t] / tn[t]) : 0; if (tr[t] > hi) over++; }
            Array.Sort(tr);
            double med = tr.Length % 2 == 1 ? tr[tr.Length / 2] : 0.5 * (tr[tr.Length / 2 - 1] + tr[tr.Length / 2]);
            return new double[] { Math.Sqrt(sum / ((double)w * h)), med, (double)over / tr.Length };
        }
    }
}
'@

function Get-RunFiles([string]$run) {
    if (Test-Path $run -PathType Leaf) { return @{ Csv = (Resolve-Path $run).Path; Dir = $null } }
    if (-not (Test-Path $run -PathType Container)) { throw "Run not found: $run" }
    $csv = Get-ChildItem $run -Filter *.csv | Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if (-not $csv) { throw "No frame-time .csv in $run" }
    return @{ Csv = $csv.FullName; Dir = (Resolve-Path $run).Path }
}
function Get-Stats([string]$csv, [double]$warm) {
    $ft = New-Object System.Collections.Generic.List[double]
    $t = 0.0; $skipped = 0
    foreach ($row in Import-Csv $csv) {
        $ms = [double]$row.frame_ms
        $t += $ms
        if ($t -le $warm * 1000.0) { $skipped++; continue }
        $ft.Add($ms)
    }
    if ($ft.Count -lt 10) { throw "$csv : fewer than 10 frames after a $warm s warm-up" }
    $tot = 0.0; foreach ($v in $ft) { $tot += $v }
    $s = $ft.ToArray(); [Array]::Sort($s); [Array]::Reverse($s)
    $low = { param($frac) $n = [Math]::Max(1, [int][Math]::Floor($s.Length * $frac)); $a = 0.0; for ($i = 0; $i -lt $n; $i++) { $a += $s[$i] }; 1000.0 / ($a / $n) }
    [pscustomobject]@{
        Frames = $ft.Count; Dropped = $skipped; Seconds = $tot / 1000.0
        Avg = 1000.0 * $ft.Count / $tot; Low1 = & $low 0.01; Low01 = & $low 0.001
    }
}

$A = Get-RunFiles $RunA; $B = Get-RunFiles $RunB
$sa = Get-Stats $A.Csv $WarmupSec; $sb = Get-Stats $B.Csv $WarmupSec
$out = New-Object System.Collections.Generic.List[string]
$out.Add(("Warm-up dropped: {0} s (A {1} frames, B {2} frames)" -f $WarmupSec, $sa.Dropped, $sb.Dropped))
$out.Add(("{0,-10} {1,10} {2,10} {3,10} {4,8}" -f "", "A", "B", "B-A", "%"))
foreach ($k in @(@('avg fps', 'Avg'), @('1% low', 'Low1'), @('0.1% low', 'Low01'))) {
    $va = $sa.($k[1]); $vb = $sb.($k[1])
    $out.Add(("{0,-10} {1,10:N2} {2,10:N2} {3,10:N2} {4,7:N1}%" -f $k[0], $va, $vb, ($vb - $va), (100.0 * ($vb - $va) / $va)))
}
$rows = @(); $flagged = 0
if ($A.Dir -and $B.Dir) {
    $shots = Get-ChildItem $A.Dir -Filter *.png | Sort-Object Name
    if ($shots) {
        $out.Add("")
        $out.Add(("{0,-24} {1,9} {2,12} {3,12}  {4}" -f "screenshot", "RMS", "median tile", "tiles > 2x", "verdict"))
    }
    foreach ($p in $shots) {
        $q = Join-Path $B.Dir $p.Name
        if (-not (Test-Path $q)) { $out.Add(("{0,-24} missing in B" -f $p.Name)); $flagged++; continue }
        $d = [BenchImgDiff]::Diff($p.FullName, $q, $Tiles, $Threshold * 2)
        if (-not $d) { $out.Add(("{0,-24} size differs" -f $p.Name)); $flagged++; continue }
        $bad = $d[1] -gt $Threshold -or $d[2] -gt $TileFrac
        if ($bad) { $flagged++ }
        $v = if ($bad) { "FLAG" } else { "ok" }
        $out.Add(("{0,-24} {1,9:N2} {2,12:N2} {3,11:N0}%  {4}" -f $p.Name, $d[0], $d[1], (100 * $d[2]), $v))
        $rows += [pscustomobject]@{ Name = $p.Name; Rms = $d[0]; Med = $d[1]; Over = $d[2]; Verdict = $v }
    }
}
$out | ForEach-Object { Write-Output $_ }
if ($Html) {
    $h = "<html><head><meta charset='utf-8'><title>bench_compare</title><style>body{font-family:sans-serif}td,th{padding:2px 10px;text-align:right}.FLAG{color:#c00;font-weight:bold}</style></head><body>"
    $h += "<h2>Benchmark comparison</h2><p>A: $([Net.WebUtility]::HtmlEncode($RunA))<br>B: $([Net.WebUtility]::HtmlEncode($RunB))<br>Warm-up dropped: $WarmupSec s</p><table><tr><th></th><th>A</th><th>B</th><th>B-A</th></tr>"
    foreach ($k in @(@('avg fps', 'Avg'), @('1% low', 'Low1'), @('0.1% low', 'Low01'))) {
        $h += ("<tr><td>{0}</td><td>{1:N2}</td><td>{2:N2}</td><td>{3:N2}</td></tr>" -f $k[0], $sa.($k[1]), $sb.($k[1]), ($sb.($k[1]) - $sa.($k[1])))
    }
    $h += "</table>"
    if ($rows) {
        $h += "<h3>Screenshots (threshold: median tile RMS $Threshold)</h3><table><tr><th>shot</th><th>RMS</th><th>median tile</th><th>tiles over</th><th></th></tr>"
        foreach ($r in $rows) { $h += ("<tr><td>{0}</td><td>{1:N2}</td><td>{2:N2}</td><td>{3:N0}%</td><td class='{4}'>{4}</td></tr>" -f $r.Name, $r.Rms, $r.Med, (100 * $r.Over), $r.Verdict) }
        $h += "</table>"
    }
    $h += "</body></html>"
    [IO.File]::WriteAllText($Html, $h, (New-Object Text.UTF8Encoding $false))
    Write-Output "HTML report: $Html"
}
if ($flagged) { Write-Output "$flagged screenshot(s) flagged"; exit 1 }
exit 0
