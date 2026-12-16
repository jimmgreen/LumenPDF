param([Parameter(Mandatory)][string]$source,[string]$Exe="$PSScriptRoot/../build/app/LumenPDF.exe")
$ErrorActionPreference='Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes,System.Drawing
Add-Type @"
using System;using System.Runtime.InteropServices;
public class ScrollNative {
[DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h,uint m,IntPtr w,IntPtr l);
[DllImport("user32.dll")] public static extern bool ScreenToClient(IntPtr h,ref P p);
[DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h,IntPtr dc,uint f);
[DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h,out R r);
[DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
[StructLayout(LayoutKind.Sequential)] public struct P { public int x,y; }
[StructLayout(LayoutKind.Sequential)] public struct R {public int left,top,right,bottom;}
}
"@
[void][ScrollNative]::SetThreadDpiAwarenessContext([IntPtr](-4))
$env:LPDF_SMOKE_SIZE='1050x720';$env:LPDF_SMOKE_MODE='0'
$env:LPDF_SCROLL_TRACE="1"; $dir=New-Item -ItemType Directory -Path "$PSScriptRoot/../build/frame-$PID" -Force
$p=Start-Process $Exe -ArgumentList @('--smoke',([char]34+$source+[char]34)) -WindowStyle Normal -PassThru -WorkingDirectory $dir.FullName
try {
 Start-Sleep -Seconds 5
 $p.Refresh()
 $root=[System.Windows.Automation.AutomationElement]::FromHandle($p.MainWindowHandle)
 $condition=New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::NameProperty,'PDF 文档')
 $canvas=$root.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$condition)
 if(!$canvas){throw 'PDF canvas missing'}
 $r=$canvas.Current.BoundingRectangle
 $x=[int]($r.X+$r.Width/2);$y=[int]($r.Y+$r.Height/2)
 for($i=0;$i -lt 140;$i++){
  [void][ScrollNative]::PostMessage($p.MainWindowHandle,0x20A,[IntPtr](-120*65536),[IntPtr](($y -shl 16)-bor $x))
  Start-Sleep -Milliseconds 30
 }
 Start-Sleep -Milliseconds 800
}finally{
 [void]$p.CloseMainWindow();if(!$p.WaitForExit(5000)){throw 'close failed'}
}
$f=@(Get-Content "$dir/scroll-frames.csv"|% {[double]$_}|Sort-Object)
if($f.Count -lt 20){throw 'not enough samples'}
$summary=[ordered]@{
 samples=$f.Count;medianMs=($f[[math]::Floor(($f.Count-1)/2)]+$f[[math]::Floor($f.Count/2)])/2
 p95Ms=$f[([math]::Ceiling($f.Count*.95)-1)];p99Ms=$f[([math]::Ceiling($f.Count*.99)-1)];maxMs=$f[-1]
 over33Pct=[math]::Round(100*@($f|where {$_ -gt 1000/30}).Count/$f.Count,2)
 over50=@($f|where {$_ -gt 50}).Count;over100=@($f|where {$_ -gt 100}).Count
}
$summary|ConvertTo-Json|Set-Content "$dir/summary.json"
"$dir $($summary|ConvertTo-Json -Compress)"
