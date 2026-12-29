# Saves a picture of the screen, with the mouse, about twice a second until film/stop exists.
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
New-Item -ItemType Directory -Force film | Out-Null
$b = [Windows.Forms.Screen]::PrimaryScreen.Bounds; $n = 0
$codec = [Drawing.Imaging.ImageCodecInfo]::GetImageEncoders() | Where-Object MimeType -eq "image/jpeg"
$q = New-Object Drawing.Imaging.EncoderParameters 1; $q.Param[0] = New-Object Drawing.Imaging.EncoderParameter ([Drawing.Imaging.Encoder]::Quality), 80L
while (-not (Test-Path film/stop) -and $n -lt 4000) {
  $m = New-Object Drawing.Bitmap $b.Width, $b.Height; $g = [Drawing.Graphics]::FromImage($m)
  $g.CopyFromScreen(0, 0, 0, 0, $m.Size); $c = [Windows.Forms.Cursor]::Position
  $p = [Drawing.Point[]]@((New-Object Drawing.Point $c.X, $c.Y), (New-Object Drawing.Point $c.X, ($c.Y + 26)), (New-Object Drawing.Point ($c.X + 18), ($c.Y + 18)))
  $g.FillPolygon([Drawing.Brushes]::Gold, $p); $g.DrawPolygon([Drawing.Pens]::Black, $p)
  $m.Save(("film/{0:d5}.jpg" -f $n), $codec, $q); $g.Dispose(); $m.Dispose(); $n++; Start-Sleep -Milliseconds 350
}
