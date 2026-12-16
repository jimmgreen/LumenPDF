#requires -Version 7.2
param([string]$ExePath="$PSScriptRoot/../build/app/LumenPDF.exe",[switch]$FastIdle,[switch]$Baseline,
      [ValidateRange(1,5)][int]$Rounds=1,[switch]$HideSidebar)
if($Rounds -gt 1 -and ($Baseline -or $FastIdle)){throw 'Use the standard single round with Baseline or FastIdle'}
$ErrorActionPreference='Stop'
$dir=(New-Item -Type Directory -Path "$PSScriptRoot/../build/tabs-$([guid]::NewGuid().ToString('N'))").FullName
$info=[Diagnostics.ProcessStartInfo]::new((Resolve-Path -LiteralPath $ExePath).Path)
$info.UseShellExecute=$false;$info.WorkingDirectory=$dir;$info.ArgumentList.Add('--smoke')
$info.Environment['LPDF_TAB_TRACE']='1';$info.Environment['LPDF_TAB_MEMORY']='1'
$info.Environment['LPDF_TAB_ROUNDS']=[string]$Rounds
if($HideSidebar){$info.Environment['LPDF_TAB_HIDE_SIDE']='1'}else{$null=$info.Environment.Remove('LPDF_TAB_HIDE_SIDE')}
$info.Environment['LPDF_SMOKE_TIMEOUT']=if($Rounds -gt 1){'115'}else{'50'};$info.Environment['LPDF_SMOKE_SIZE']='1050x720'
$info.Environment['LPDF_NO_DEFAULT_PROMPT']='1'
foreach($key in 'LPDF_TAB_CYCLE','LPDF_TAB_STRESS','LPDF_IDLE_RELEASE_SECONDS','LPDF_WORKSPACE_TEST'){$null=$info.Environment.Remove($key)}
if($FastIdle){$info.Environment['LPDF_IDLE_RELEASE_SECONDS']='1'}
# Compress one deterministic 1920 x 1440 RGB scan, with a distinct text overlay per tab.
$mem=[IO.MemoryStream]::new();$zip=[IO.Compression.ZLibStream]::new($mem,[IO.Compression.CompressionLevel]::Fastest,$true)
$row=[byte[]]::new(1920*3);for($x=0;$x -lt $row.Length;$x++){$row[$x]=[byte](180+($x%64))}
for($y=0;$y -lt 1440;$y++){$zip.Write($row,0,$row.Length)}
$zip.Dispose();$data=$mem.ToArray();$mem.Dispose()
function Put([string]$s){$bytes=[Text.Encoding]::ASCII.GetBytes($s);$pdf.Write($bytes,0,$bytes.Length)}
function BeginObj{$pos.Add($pdf.Position);Put "$($pos.Count) 0 obj`n"}
foreach($n in 1..30){
    $path=Join-Path $dir "tab-sample-$n.pdf"
    $pdf=[IO.File]::Open($path,[IO.FileMode]::CreateNew);$pos=[Collections.Generic.List[long]]::new()
    try{
        Put "%PDF-1.5`n"
        BeginObj;Put "<< /Type /Catalog /Pages 2 0 R >>`nendobj`n"
        BeginObj;Put "<< /Type /Pages /Count 1 /Kids [3 0 R] >>`nendobj`n"
        BeginObj;Put "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 800 600] /Resources << /XObject << /Im 4 0 R >> /Font << /F 6 0 R >> >> /Contents 5 0 R >>`nendobj`n"
        BeginObj;Put "<< /Type /XObject /Subtype /Image /Width 1920 /Height 1440 /ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /FlateDecode /Length $($data.Length) >>`nstream`n"
        $pdf.Write($data,0,$data.Length);Put "`nendstream`nendobj`n"
        $s="q 800 0 0 600 0 0 cm /Im Do Q BT /F 48 Tf 48 440 Td (Document $n) Tj ET`n"
        BeginObj;Put "<< /Length $($s.Length) >>`nstream`n${s}endstream`nendobj`n"
        BeginObj;Put "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>`nendobj`n"
        $start=$pdf.Position;Put "xref`n0 7`n0000000000 65535 f `n"
        foreach($offset in $pos){Put (('{0:D10} 00000 n ' -f $offset)+"`n")}
        Put "trailer`n<< /Size 7 /Root 1 0 R >>`nstartxref`n$start`n%%EOF`n"
    }finally{$pdf.Dispose()}
    $info.ArgumentList.Add($path)
}
$p=[Diagnostics.Process]::Start($info);$peak=0L;$threads=0
$threadLog=[Collections.Generic.List[int]]::new()
try{
    while(!$p.WaitForExit(120)){
        $p.Refresh();if($p.HasExited){break}
        $peak=[math]::Max($peak,$p.PrivateMemorySize64);$count=$p.Threads.Count;$threads=[math]::Max($threads,$count)
        if(Test-Path "$dir/tab-memory.csv"){
            $lines=@(Get-Content -LiteralPath "$dir/tab-memory.csv").Count
            while($threadLog.Count -lt $lines){$threadLog.Add($count)}
        }
    }
    if($p.ExitCode){throw "Smoke exit $($p.ExitCode)"}
}finally{$p.Dispose()}
Write-Output $dir
$rows=@(Import-Csv "$dir/tab-memory.csv" -Header phase,tabs,privateMiB,workingMiB,handles,cacheIds,retired,refReleased,released,round,sidebar,canvasWidth,zoom)
for($i=0;$i -lt $rows.Count;$i++){
    $observed=if($i -lt $threadLog.Count){$threadLog[$i]}else{$null}
    $rows[$i] | Add-Member -NotePropertyName threadsNearPhase -NotePropertyValue $observed
}
$rows | Export-Csv "$dir/lifecycle.csv" -NoTypeInformation
$rows | Select-Object round,phase,tabs,privateMiB,workingMiB,handles,threadsNearPhase,cacheIds,retired,sidebar,canvasWidth,zoom,released | ConvertTo-Csv -NoTypeInformation
for($r=1;$r -le $Rounds;$r++){
    $part=@($rows | Where-Object {$_.round -eq $r -or ($Rounds -eq 1 -and !$_.round)})
    $one=$part | Where-Object phase -eq 'oneLeft'
    $split=$part | Where-Object phase -eq 'splitIdle'
    if(!$one -or !$split -or $one.tabs -ne 1 -or $one.retired -ne 0){throw "Incomplete lifecycle $r"}
    if(!$Baseline){
        $opened=$part | Where-Object phase -eq 'opened'
        if($one.sidebar -ne $opened.sidebar -or $part[-1].sidebar -ne $opened.sidebar){throw 'Split view did not restore the sidebar'}
        if($split.refReleased -ne 0 -or [int]$split.released -gt 28){throw 'Visible document trimmed'}
        if($FastIdle -and [int]$split.released -ne 28){throw 'Idle release did not finish'}
        if([int]$one.cacheIds -gt 1){throw 'Stale identities after close'}
        if($part[-1].phase -ne 'closed' -or $part[-1].tabs -ne 0 -or $part[-1].cacheIds -ne 0 -or $part[-1].retired -ne 0){throw "Final close left stale resources in round $r"}
    }
}
$times=@(Get-Content "$dir/tab-switch.txt" | ForEach-Object {[int]$_} | Sort-Object)
if($times.Count -ne (30*$Rounds)){throw 'Incomplete tab switching'}
$first=@(Get-Content "$dir/draw-cycle.txt" | Group-Object {($_ -split ' ')[0]} | ForEach-Object {[int](($_.Group[0] -split ' ')[1])} | Sort-Object)
if(!$first.Count){throw 'No first-paint samples'}
[ordered]@{peakPrivateMiB=[math]::Round($peak/1MB,1);peakThreads=$threads;switchP50ms=$times[[math]::Ceiling($times.Count*.5)-1]/1000;switchP95ms=$times[[math]::Ceiling($times.Count*.95)-1]/1000;drawSamples=$first.Count;drawP50ms=$first[[math]::Ceiling($first.Count*.5)-1]/1000;drawP95ms=$first[[math]::Ceiling($first.Count*.95)-1]/1000}|ConvertTo-Json -Compress
