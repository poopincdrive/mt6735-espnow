param([string]$Port = "COM3", [int]$Seconds = 8)
$sp = New-Object System.IO.Ports.SerialPort($Port, 115200)
$sp.DtrEnable = $false
$sp.RtsEnable = $false
$sp.ReadTimeout = 1000
$sp.Open()
Start-Sleep -Milliseconds 500
$sp.DiscardInBuffer()
$all = ""
for ($i = 0; $i -lt ($Seconds * 2); $i++) {
    Start-Sleep -Milliseconds 500
    try { $all += $sp.ReadExisting() } catch { }
}
$sp.Close()
Write-Output $all
