# Starts Sakvolt (built with -DSAKVOLT_DEMO) on a real desktop and checks the widget: it shows,
# stays inside the taskbar, covers nothing, uses little memory, and leaves the taskbar as it was.
param([string]$Exe = 'SakvoltDemo.exe')
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices;
public struct Rect { public int L, T, R, B; public override string ToString() { return L + "," + T + "," + R + "," + B; } }
public static class Win {
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr p, IntPtr a, string c, IntPtr t);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out Rect r);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
}
'@
[void][Win]::SetProcessDPIAware()
# The usual screen size on Windows 11; Windows 10 keeps the small one, where room is short.
if ([Environment]::OSVersion.Version.Build -ge 22000) { try { Set-DisplayResolution -Width 1920 -Height 1080 -Force; Start-Sleep 3 } catch { "screen size unchanged: $_" } }
$zero = [IntPtr]::Zero
$failed = 0
function Child($parent, $class) { [Win]::FindWindowEx($parent, $zero, $class, $zero) }
function Rect($h) { $r = New-Object Rect; [void][Win]::GetWindowRect($h, [ref]$r); $r }
function Check($name, $ok) { if ($ok) { "ok    $name" } else { "FAIL  $name"; $script:failed++ } }
function Shot($file) {
    try {
        $t = Rect $tray
        $b = New-Object Drawing.Bitmap ($t.R - $t.L), ($t.B - $t.T)
        [Drawing.Graphics]::FromImage($b).CopyFromScreen($t.L, $t.T, 0, 0, $b.Size)
        $b.Save("$PWD\$file")
    } catch { "no screenshot: $_" }
}

$v = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
"$($v.ProductName) build $($v.CurrentBuild), $env:PROCESSOR_ARCHITECTURE"
$tray = Child $zero 'Shell_TrayWnd'
if ($tray -eq $zero) { Start-Process explorer; Start-Sleep 15; $tray = Child $zero 'Shell_TrayWnd' }
Check 'the desktop has a taskbar' ($tray -ne $zero)
if ($tray -eq $zero) { exit 1 }
$tasks = Child (Child $tray 'ReBarWindow32') 'MSTaskSwWClass'
$notify = Child $tray 'TrayNotifyWnd'
$before = Rect $tasks
"taskbar $(Rect $tray), tasks $before, notification area $(Rect $notify)"
Shot 'before.png'

$p = Start-Process (Resolve-Path $Exe) -PassThru
$bar = $zero
for ($i = 0; $i -lt 50 -and -not ($bar -ne $zero -and [Win]::IsWindowVisible($bar)); $i++) { Start-Sleep -Milliseconds 100; $bar = Child $tray 'SakvoltBar' }
"widget after about $($i * 100) ms"
Check 'the widget shows' ($bar -ne $zero -and [Win]::IsWindowVisible($bar))
Start-Sleep 6
$t = Rect $tray; $b = Rect $bar; $k = Rect $tasks; $n = Rect $notify
"widget $b, tasks $k, notification area $n"
Shot 'with.png'
Check 'inside the taskbar' ($b.L -ge $t.L -and $b.R -le $t.R -and $b.T -ge $t.T -and $b.B -le $t.B -and $b.R - $b.L -gt 60)
Check 'left of the notification area' ($b.R -le $n.L)
if ($v.CurrentBuild -lt 22000) { Check 'the task buttons end before the widget' ($k.R -le $b.L) }
$q = Get-Process -Id $p.Id
"private memory $([math]::Round($q.PrivateMemorySize64 / 1KB)) KB, CPU $([math]::Round($q.TotalProcessorTime.TotalMilliseconds)) ms, $($q.Threads.Count) threads"
Check 'less than 3 MB of private memory' ($q.PrivateMemorySize64 -lt 3MB)
$cpu = $q.TotalProcessorTime.TotalMilliseconds
Start-Sleep 15
$q = Get-Process -Id $p.Id
Check 'idle' ($q.TotalProcessorTime.TotalMilliseconds - $cpu -lt 40)

[void][Win]::PostMessage((Child $zero 'SakvoltMain'), 0x10, $zero, $zero)
Check 'quits' ($p.WaitForExit(3000))
Start-Sleep 1
$after = Rect $tasks
Check 'the task buttons get their room back' ("$after" -eq "$before")
Check 'the widget is gone' ((Child $tray 'SakvoltBar') -eq $zero)
Shot 'after.png'
exit $failed
