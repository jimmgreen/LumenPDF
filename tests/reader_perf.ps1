#requires -Version 7.2
# Smoke benchmark. Launch from the project: pwsh -File tests/reader_perf.ps1
param([ValidateRange(1,10)][int]$Runs=3,[ValidateRange(20,240)][int]$Steps=100,[switch]$ShadowStress,
      [switch]$GpuSample,[switch]$PointerMotion,[ValidateRange(1050,3840)][int]$Width=1050,[ValidateRange(720,2160)][int]$Height=720,
      [string]$ExePath="$PSScriptRoot/../build/app/LumenPDF.exe")
$ErrorActionPreference='Stop'
$exe=(Resolve-Path -LiteralPath $ExePath).Path
# Sample only the child process, never treat unavailable counters as zero.
function Read-GpuMemory([int]$childId){
    try{
        $items=@(Get-CimInstance -ClassName Win32_PerfFormattedData_GPUPerformanceCounters_GPUProcessMemory `
            -Filter "Name LIKE 'pid_${childId}_%'" -OperationTimeoutSec 3 -ErrorAction Stop |
            Where-Object {$_.Name.StartsWith("pid_${childId}_")})
        if(!$items.Count){return $null}
        return [ordered]@{dedicatedMiB=[math]::Round(($items | Measure-Object DedicatedUsage -Sum).Sum/1MB,2);
                         sharedMiB=[math]::Round(($items | Measure-Object SharedUsage -Sum).Sum/1MB,2)}
    }catch{return $null}
}
$dir=New-Item -Type Directory -Path "$PSScriptRoot/../build/reader-$([guid]::NewGuid().ToString('N'))"
# ASCII only: character offsets match PDF byte offsets.
$pdf=[Text.StringBuilder]::new("%PDF-1.4`n")
$offsets=[Collections.Generic.List[int]]::new()
function Obj([string]$body){
    $offsets.Add($pdf.Length)
    [void]$pdf.Append("$($offsets.Count) 0 obj`n$body`nendobj`n")
}
Obj '<< /Type /Catalog /Pages 2 0 R >>'
$refs=(0..79 | ForEach-Object {"$(4+2*$_) 0 R"}) -join ' '
Obj "<< /Type /Pages /Count 80 /Kids [$refs] >>"
Obj '<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>'
foreach($n in 1..80){
    Obj "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 595 842] /Resources << /Font << /F1 3 0 R >> >> /Contents $(3+2*$n) 0 R >>"
    $stream="0.14 0.35 0.58 rg 36 733 523 65 re f 1 g BT /F1 24 Tf 55 757 Td (Page $n) Tj ET 0 g BT /F1 12 Tf 48 698 Td 18 TL`n" + ("(Reader performance sample - text, paths and continuous scrolling.) Tj T*`n"*36) + "ET`n"
    Obj "<< /Length $($stream.Length) >>`nstream`n${stream}endstream"
}
$xref=$pdf.Length;$size=$offsets.Count+1
[void]$pdf.Append("xref`n0 $size`n0000000000 65535 f `n")
foreach($offset in $offsets){[void]$pdf.Append(('{0:D10} 00000 n ' -f $offset)+"`n")}
[void]$pdf.Append("trailer`n<< /Size $size /Root 1 0 R >>`nstartxref`n$xref`n%%EOF`n")
$source=Join-Path $dir.FullName 'reader.pdf'
[IO.File]::WriteAllText($source,$pdf.ToString(),[Text.Encoding]::ASCII)
Add-Type @'
using System;using System.Runtime.InteropServices;
public static class ReaderBench {
 [DllImport("kernel32.dll")] public static extern ulong GetTickCount64();
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd,uint msg,IntPtr w,IntPtr l);
 [StructLayout(LayoutKind.Sequential)] public struct Rect {public int l,t,r,b;}
 [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd,out Rect r);
 [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
}
'@
[void][ReaderBench]::SetThreadDpiAwarenessContext([IntPtr](-4))
foreach($trial in 1..$Runs){
    $out=(New-Item -Type Directory -Path (Join-Path $dir.FullName $trial)).FullName
    $info=[Diagnostics.ProcessStartInfo]::new($exe);$info.WorkingDirectory=$out;$info.UseShellExecute=$false
    $info.ArgumentList.Add('--smoke');$info.ArgumentList.Add($source)
    $info.Environment['LPDF_SMOKE_SIZE']="${Width}x${Height}";$info.Environment['LPDF_SMOKE_MODE']='0'
    $info.Environment['LPDF_SCROLL_TRACE']='1';$info.Environment['LPDF_VECTOR_TRACE']='1'
    $info.Environment['LPDF_STARTUP_TRACE']='1'
    $info.Environment['LPDF_GLASS_TRACE']='1'
    if($ShadowStress){$info.Environment['LPDF_SHADOW_STRESS']='1'}
    $info.Environment['LPDF_SMOKE_TIMEOUT']='24';$info.Environment['LPDF_NO_DEFAULT_PROMPT']='1'
    $start=[ReaderBench]::GetTickCount64();$p=[Diagnostics.Process]::Start($info)
    try{
        Start-Sleep -Milliseconds 1800
        $p.Refresh();$h=$p.MainWindowHandle
        $first=(Get-Content "$out/vector-draw.txt" -First 1) -split ' '
        $rect=[ReaderBench+Rect]::new()
        if(!$h -or ![ReaderBench]::GetWindowRect($h,[ref]$rect)){throw 'No smoke window'}
        $x=[int](($rect.l+$rect.r)/2);$y=[int](($rect.t+$rect.b)/2)
        $before=$p.PrivateMemorySize64;$maxPrivate=$before
        if($ShadowStress){
            $watch=[Diagnostics.Stopwatch]::StartNew()
            while(!(Test-Path "$out/zoom-finished.txt")){
                if($p.HasExited -or $watch.Elapsed.TotalSeconds -gt 11){throw 'Zoom sequence incomplete'}
                Start-Sleep -Milliseconds 50
                $p.Refresh();$maxPrivate=[Math]::Max($maxPrivate,$p.PrivateMemorySize64)
            }
            Start-Sleep -Milliseconds 1400
            $p.Refresh();$restPrivate=$p.PrivateMemorySize64;$cpu=$p.TotalProcessorTime
            $idle=[Diagnostics.Stopwatch]::StartNew();Start-Sleep -Milliseconds 2000
            $p.Refresh();$oneCore=100*($p.TotalProcessorTime-$cpu).TotalSeconds/$idle.Elapsed.TotalSeconds
        }
        if($GpuSample){$gpuBefore=Read-GpuMemory $p.Id}
        # Send client events only to this smoke window, without moving the desktop cursor.
        if($PointerMotion){
            $cx=[int](($rect.r-$rect.l)/2);$cy=[int](($rect.b-$rect.t)/2)
            if(![ReaderBench]::PostMessage($h,0x200,[IntPtr]0,[IntPtr](($cy -shl 16) -bor $cx))){throw 'Hover failed'}
        }
        $movingStart=[Diagnostics.Stopwatch]::GetTimestamp()
        for($i=0;$i -lt $Steps;$i++){
            if($PointerMotion){
                $mx=$cx+[int](65*[math]::Sin(.22*$i))
                if(![ReaderBench]::PostMessage($h,0x200,[IntPtr]0,[IntPtr](($cy -shl 16) -bor $mx))){throw 'Pointer trace failed'}
            }
            if(![ReaderBench]::PostMessage($h,0x20A,[IntPtr](-120*65536),[IntPtr](($y -shl 16) -bor ($x -band 65535)))){throw 'Scroll failed'}
            Start-Sleep -Milliseconds 30
            $p.Refresh();$maxPrivate=[Math]::Max($maxPrivate,$p.PrivateMemorySize64)
        }
        $movingEnd=[Diagnostics.Stopwatch]::GetTimestamp()
        Start-Sleep -Milliseconds 900
        $p.Refresh();$after=$p.PrivateMemorySize64;$peakWS=$p.PeakWorkingSet64
        if($GpuSample){$gpuAfter=Read-GpuMemory $p.Id}
    }finally{
        if(!$p.HasExited){[void]$p.CloseMainWindow();if(!$p.WaitForExit(6000)){throw 'Smoke window did not close'}}
        $code=$p.ExitCode;$p.Dispose()
    }
    if($code){throw "Exit $code"}
    $frames=@(Get-Content "$out/scroll-frames.csv" | ForEach-Object {[double]$_} | Sort-Object)
    if($frames.Count -lt 20){throw 'Insufficient moving frames'}
    $result=[ordered]@{run=$trial;firstDrawMs=([long]$first[0]-[long]$start);state=$first[1];frames=$frames.Count;
        p50=$frames[[math]::Ceiling($frames.Count*.5)-1];p95=$frames[[math]::Ceiling($frames.Count*.95)-1];p99=$frames[[math]::Ceiling($frames.Count*.99)-1];
        over33=@($frames | Where-Object {$_ -gt 33.333}).Count;privateStartMiB=[math]::Round($before/1MB,1);
        sampledMaxPrivateMiB=[math]::Round($maxPrivate/1MB,1);privateEndMiB=[math]::Round($after/1MB,1);
        peakWorkingMiB=[math]::Round($peakWS/1MB,1);coverage=(Get-Content "$out/scroll-coverage.txt") -join ' '}
    if($ShadowStress){
        $statsLines=@(Get-Content "$out/shadow-stats.txt")
        $stats=$statsLines[0] -split ' '
        if($statsLines.Count -gt 1){
            $counts=$statsLines[1] -split ' '
            $result.patches=[long]$counts[0];$result.shadowCalls=[long]$counts[1]
        }
        $result.shadowCount=[int]$stats[0];$result.shadowMiB=[math]::Round([long]$stats[1]/1MB,3)
        $result.afterZoomMiB=[math]::Round($restPrivate/1MB,1);$result.idleCorePct=[math]::Round($oneCore,2)
    }
    if(Test-Path "$out/glass-reuse.txt"){
        $glass=(Get-Content "$out/glass-reuse.txt" -First 1) -split ' '
        $result.glassHits=[int]$glass[0];$result.glassBuilds=[int]$glass[1]
    }
    if(Test-Path "$out/window-paint.csv"){
        $moving=@(Import-Csv "$out/window-paint.csv" | Where-Object {[long]$_.qpc -ge $movingStart -and [long]$_.qpc -le $movingEnd})
        if($moving.Count){
            $result.paintSamples=$moving.Count
            $result.fullFrames=@($moving | Where-Object {[double]$_.dirtyPct -ge 99.99}).Count
            if($moving[0].PSObject.Properties['cause']){
                $result.redrawCauses=($moving | Group-Object cause | ForEach-Object {"$($_.Name)=$($_.Count)"}) -join ';'
            }
            foreach($field in 'drawMs','presentMs','dirtyPct'){
                $values=@($moving | ForEach-Object {[double]$_.$field} | Sort-Object)
                $result[$field+'P50']=$values[[math]::Ceiling($values.Count*.5)-1]
                $result[$field+'P95']=$values[[math]::Ceiling($values.Count*.95)-1]
            }
        }
    }
    if(Test-Path "$out/glass-frames.csv"){
        $effects=@(Import-Csv "$out/glass-frames.csv" | Where-Object {[long]$_.qpc -ge $movingStart -and [long]$_.qpc -le $movingEnd})
        $result.motionFrames=@($effects | Where-Object {$_.motion -eq '1'}).Count
        $result.afterMotion=@(Import-Csv "$out/glass-frames.csv" | Where-Object {[long]$_.qpc -gt $movingEnd -and $_.motion -eq '1'}).Count
    }
    $result.pointerMotion=[bool]$PointerMotion
    $result.windowPx="$($rect.r-$rect.l)x$($rect.b-$rect.t)"
    if($GpuSample){$result.gpuBeforeScroll=$gpuBefore;$result.gpuAfterScroll=$gpuAfter}
    $result | ConvertTo-Json -Compress | Tee-Object -FilePath "$out/summary.json"
}
$dir.Name
