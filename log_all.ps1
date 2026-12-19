# Log every connected board's terminal to its own file, with timestamps, and
# ask each board for `who` and `status` every few minutes. Leave it running
# during a bench test; the files in logs\ show what every board did and when.
#
#   .\log_all.ps1                         # all boards found, who/status every 5 min
#   .\log_all.ps1 -EveryMin 2             # ask more often (0 = never ask)
#   .\log_all.ps1 -Ports COM3,COM5        # only these ports
#   log_all.bat                           # same, from cmd or a shortcut
#
# Files: logs\<date>_<time>\COMx.log, one per board, plus all.log with every
# board's lines interleaved in time order (each line tagged with its port and
# call sign). Ctrl+C stops it. Close PuTTY and other serial monitors first:
# a port that is open elsewhere can't be used.

[CmdletBinding(PositionalBinding = $false)]
param(
    [Parameter()][string[]]$Ports = @(),
    [Parameter()][double]$EveryMin = 5,
    [Parameter()][string[]]$Ask = @("who", "status")
)

$Ports = @($Ports | ForEach-Object { $_ -split "," } | Where-Object { $_ })
if ($Ports.Count -eq 0) {
    $Ports = @(Get-CimInstance Win32_PnPEntity |
        Where-Object { $_.PNPDeviceID -match "VID_10C4&PID_EA60|VID_1A86&PID_55D4|VID_1A86&PID_7523" -and $_.Name -match "\((COM\d+)\)" } |
        ForEach-Object { if ($_.Name -match "\((COM\d+)\)") { $Matches[1] } } | Sort-Object -Unique)
    if ($Ports.Count -eq 0) {
        Write-Host "No CP210x/CH9102 boards found. Serial ports present:" -ForegroundColor Yellow
        [System.IO.Ports.SerialPort]::GetPortNames() | ForEach-Object { Write-Host "  $_" }
        Write-Host "Run again with -Ports COMx,COMy to pick them yourself."
        exit 1
    }
}

$dir = Join-Path $PSScriptRoot ("logs\" + (Get-Date -Format "yyyy-MM-dd_HHmmss"))
New-Item -ItemType Directory -Force -Path $dir | Out-Null
$allLog = Join-Path $dir "all.log"

$boards = @()
foreach ($p in $Ports) {
    $sp = New-Object System.IO.Ports.SerialPort $p, 115200, "None", 8, "One"
    $sp.NewLine = "`r`n"
    $sp.ReadTimeout = 50
    $sp.DtrEnable = $false   # don't reset the board when the port opens
    $sp.RtsEnable = $false
    try { $sp.Open() } catch { Write-Host "$p busy or gone, skipped" -ForegroundColor Yellow; continue }
    $boards += [pscustomobject]@{ Port = $p; Sp = $sp; Buf = ""; Call = "?"; File = (Join-Path $dir "$p.log") }
}
if ($boards.Count -eq 0) { Write-Host "No port could be opened." -ForegroundColor Red; exit 1 }
Write-Host ("Logging " + ($boards.Port -join ", ") + " to $dir  (Ctrl+C stops)") -ForegroundColor Cyan

function Write-Line($b, [string]$text) {
    $ts = Get-Date -Format "yyyy-MM-dd HH:mm:ss.fff"
    if ($text -match "net \S+, (\S+) \(ID") { $b.Call = $Matches[1] }   # boot banner names the board
    Add-Content -Path $b.File -Value "$ts  $text"
    Add-Content -Path $allLog -Value ("$ts  {0,-6} {1,-9} {2}" -f $b.Port, $b.Call, $text)
    if ($text -match "^\s*[*!]") { Write-Host ("{0} {1,-9} {2}" -f $ts.Substring(11), $b.Call, $text) }
}

function Send-All([string]$cmd) {
    foreach ($b in $boards) {
        try { $b.Sp.Write("$cmd`r") } catch {}
        Write-Line $b "<<< $cmd"
    }
}

# Learn each board's call sign from `status` right away, then at the interval.
$nextAsk = Get-Date
try {
    while ($true) {
        if ($EveryMin -gt 0 -and (Get-Date) -ge $nextAsk) {
            foreach ($c in $Ask) { Send-All $c; Start-Sleep -Milliseconds 700 }
            $nextAsk = (Get-Date).AddMinutes($EveryMin)
        }
        foreach ($b in $boards) {
            try { $chunk = $b.Sp.ReadExisting() } catch { $chunk = "" }
            if (-not $chunk) { continue }
            $b.Buf += $chunk
            while (($i = $b.Buf.IndexOf("`n")) -ge 0) {
                $line = $b.Buf.Substring(0, $i).TrimEnd("`r")
                $b.Buf = $b.Buf.Substring($i + 1)
                if ($line -match "Net role:.*call (\S+)") { $b.Call = $Matches[1] }
                Write-Line $b $line
            }
        }
        Start-Sleep -Milliseconds 50
    }
} finally {
    foreach ($b in $boards) { try { $b.Sp.Close() } catch {} }
    Write-Host "Logs in $dir" -ForegroundColor Cyan
}
