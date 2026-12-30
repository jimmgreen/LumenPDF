#requires -Version 7.2
# Run pdf_core first to create the 100-page document. Use -Paged to check page turns.
# Timings end at canvas draw entry. A ready page has at least one bitmap, not necessarily all tiles.
param([string]$Exe="$PSScriptRoot/../build/app/LumenPDF.exe",[switch]$Paged)
$ErrorActionPreference="Stop"
$source=(Resolve-Path "$PSScriptRoot/../build/app/test-output/长文档100页.pdf").Path
$path=(Resolve-Path $Exe).Path
$dir=(New-Item -ItemType Directory "$PSScriptRoot/../build/wheel-$([guid]::NewGuid().ToString('N'))").FullName
if(!("WheelBench" -as [type])){
Add-Type @'
using System;
using System.Runtime.InteropServices;
public class WheelBench {
 [DllImport("user32.dll",SetLastError=true)] public static extern bool PostMessage(IntPtr h,uint m,IntPtr w,IntPtr l);
 [StructLayout(LayoutKind.Sequential)] public struct Rect {public int l,t,r,b;}
 [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd,out Rect r);
 [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
}
'@
}
[void][WheelBench]::SetThreadDpiAwarenessContext([IntPtr](-4))
$info=[Diagnostics.ProcessStartInfo]::new($path);$info.WorkingDirectory=$dir;$info.UseShellExecute=$false
$info.ArgumentList.Add('--smoke');$info.ArgumentList.Add($source)
$info.Environment['LPDF_SMOKE_SIZE']='1050x720';$info.Environment['LPDF_SMOKE_MODE']='0'
$info.Environment['LPDF_SCROLL_TRACE']='1';$info.Environment['LPDF_WHEEL_TRACE']='1'
$info.Environment['LPDF_GLASS_TRACE']='1';$info.Environment['LPDF_SMOKE_TIMEOUT']='17'
if($Paged){$info.Environment['LPDF_SMOKE_PAGED']='1'}
$p=[Diagnostics.Process]::Start($info)
try{
 Start-Sleep -Milliseconds 3900
 $p.Refresh();$h=$p.MainWindowHandle
 $rect=[WheelBench+Rect]::new()
 if(!$h -or ![WheelBench]::GetWindowRect($h,[ref]$rect)){throw "No main window $h"}
 $x=[int](($rect.l+$rect.r)/2);$y=[int](($rect.t+$rect.b)/2)
 "$dir $h $($rect.r-$rect.l)x$($rect.b-$rect.t) $x $y"
 $times=@()
 $seq=if($Paged){@(1)*10+@(-1)*3}else{@(1)*6}
 foreach($step in $seq){
   $times+=[Diagnostics.Stopwatch]::GetTimestamp()
   if(![WheelBench]::PostMessage($h,0x20A,[IntPtr](-120*65536*$step),[IntPtr](($y -shl 16) -bor ($x -band 65535)))){throw "post failed $([Runtime.InteropServices.Marshal]::GetLastWin32Error())"}
   Start-Sleep -Milliseconds $(if($Paged){100}else{650})
 }
 $times|Set-Content "$dir/posted.txt"
 if(!$Paged){
   1..55|ForEach-Object {
     if(![WheelBench]::PostMessage($h,0x20A,[IntPtr](-120*65536),[IntPtr](($y -shl 16) -bor ($x -band 65535)))){throw 'post failed'}
     Start-Sleep -Milliseconds 30
   }
 }
 Start-Sleep -Milliseconds 900
}finally{
 if(!$p.HasExited -and $h){[void][WheelBench]::PostMessage($h,0x10,[IntPtr]::Zero,[IntPtr]::Zero)}
 if(!$p.WaitForExit(18000)){throw 'close timeout'}
 if($p.ExitCode){throw "exit $($p.ExitCode)"}
}
$rows=Import-Csv "$dir/wheel.csv"
$inputs=@($rows|Where-Object event -eq input)
$vp=@($rows|Where-Object event -eq viewport)
$frames=@($rows|Where-Object event -eq draw)
"inputs=$($inputs.Count) viewport=$($vp.Count) lastPage=$([int]$frames[-1].page+1) lastPos=$($frames[-1].pos)"
if($inputs.Count -ne $(if($Paged){13}else{61})){throw 'Wheel input count mismatch'}
if($Paged -and ($vp.Count -ne 13 -or [int]$frames[-1].page -ne 7)){throw 'Wrong page after 10 forward and 3 reverse turns'}
$timing=for($i=0;$i -lt $seq.Count;$i++){
 $start=[long]$times[$i];$end=[long]$inputs[$i+1].qpc
 if(!$end){$end=[long]::MaxValue}
 $before=$inputs[$i]
 $draw=@($frames|Where-Object {[long]$_.qpc -ge [long]$before.qpc -and [long]$_.qpc -lt $end -and $_.pos -ne $before.pos})
 $view=$vp|Where-Object {[long]$_.qpc -ge [long]$before.qpc -and [long]$_.qpc -lt $end}|Select-Object -First 1
 function DeltaMs($item){if($item){[math]::Round(([long]$item.qpc-$start)*1000/[Diagnostics.Stopwatch]::Frequency,2)}}
 [pscustomobject]@{n=$i;page=[int]$before.page+1;dispatch=DeltaMs $before;viewport=DeltaMs $view;first=DeltaMs $draw[0];settled=DeltaMs ($draw|Where-Object {$_.pos -eq $_.target -and $_.ready -eq '1'}|Select-Object -First 1);ready=$draw[0].ready}
}
$timing|Export-Csv "$dir/timing.csv" -NoTypeInformation
$timing|Format-Table
if(Test-Path "$dir/scroll-coverage.txt"){Get-Content "$dir/scroll-coverage.txt"}
