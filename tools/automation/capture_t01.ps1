# Explicit manual invocation only, on an authorized IDLE board.
param([Parameter(Mandatory=$true)][string]$Port,
      [Parameter(Mandatory=$true)][string]$Output,
      [ValidateRange(1,1000)][int]$Samples=40,
      [switch]$Contrast,
      [switch]$VerifyStop,
      [switch]$FirstWindowOnly,
      [ValidateSet('trace01','trace02','r_trace01','lock01','dma01','r_dma01','PWM10K-dma01','PWM16K-dma01','PWM16K-trace01','PWM10K-rt02b-dma01','PWM16K-rt02b-dma01','PWM10K-rt02br1-dma01','PWM16K-rt02br1-dma01','PWM16K-rt02br1-trace01','PWM10K-rt02br2-dma01','PWM16K-rt02br2-dma01','PWM16K-rt02br2-trace01','PWM16K-rt02br2-dma02','PWM10K-rt02br2-dma02','PWM16K-rt02br2-trace02')][string]$Version='trace01')
$ErrorActionPreference='Stop'
$uart=[IO.Ports.SerialPort]::new($Port,115200)
$uart.NewLine=([char]10).ToString()
$uart.ReadBufferSize=32768
$uart.ReadTimeout=500
$uart.WriteTimeout=500
$stream=[IO.File]::Open($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output),'CreateNew','Write','Read')
$log=[IO.StreamWriter]::new($stream,[Text.UTF8Encoding]::new($false))
$log.AutoFlush=$true
function Read-TraceReply([ValidateSet('MODE TEXT','VERSION','STATUS','ARMTRACE','ARMWINDOW','STATS','SAMPLEWHY','MODE JUSTFLOAT','GROUP BASIC','GROUP STARTUP','STREAM 0','STREAM 1','RATE 1','RATE 20','RTSTATS','RTWINDOW','STOPWHY','STOP')][string]$Command) {
    $time=[DateTime]::UtcNow.ToString('o')
    # Pace the single-byte receiver during long masked intervals.
    foreach($ch in $Command.ToCharArray()){
        $uart.Write([string]$ch)
        if($Contrast -and $Version -in 'trace02','r_trace01'){
            $pace=[Diagnostics.Stopwatch]::StartNew()
            while($pace.Elapsed.TotalMilliseconds -lt 2){[Threading.Thread]::SpinWait(60)}
        }else{[Threading.Thread]::Sleep(2)}
    }
    $sent=[Diagnostics.Stopwatch]::GetTimestamp()/[double][Diagnostics.Stopwatch]::Frequency
    $uart.Write($uart.NewLine)
    if($Contrast -and $Version -in 'trace02','r_trace01'){[Threading.Thread]::Sleep(35)}
    else{Start-Sleep -Milliseconds 100}
    $buf=[byte[]]::new($uart.BytesToRead)
    $count=0
    while($count -lt $buf.Length){$count+=$uart.Read($buf,$count,$buf.Length-$count)}
    [ordered]@{utc=$time;sent=$sent;window=$window;port=$Port;cmd=$Command;raw=[Convert]::ToBase64String($buf)} |
        ConvertTo-Json -Compress | ForEach-Object {$log.WriteLine($_)}
    return [Text.Encoding]::ASCII.GetString($buf)
}
function Read-IdleRecord([ValidateSet('STATUS','SAMPLEWHY','RTWINDOW')][string]$Name) {
    $limit=if($Version -like '*rt02br2*'){24}else{5}
    for($attempt=0;$attempt -lt $limit;$attempt++){
        if($attempt -and $limit -gt 5){[Threading.Thread]::Sleep(7*$attempt%31)}
        $response=Read-TraceReply $Name
        if($response.Trim() -ne 'BUSY'){return $response}
    }
    throw "No coherent $Name snapshot"
}
function Confirm-TraceIdle {
    $reply=Read-IdleRecord 'STATUS'
    if($reply -notmatch 'MOE,sector 00000001,00000001,00000000,000000FF' -or
       $reply -notmatch 'FAULT latched,reason,EIF,RAW 00000000,00000000,' -or
       $reply -notmatch 'running,current,count,faults 00000000,'){throw 'IDLE status not confirmed'}
}
$window=''
function Measure-IdleWindow([string]$Label,[int]$Seconds) {
    $window=$Label
    $mode=$Label.Split('-')[0]
    if($mode -ne 'TEXT'){
        $group=if($mode -eq 'STARTUP'){'GROUP STARTUP'}else{'GROUP BASIC'}
        $streamCmd=if($mode -eq 'OFF'){'STREAM 0'}else{'STREAM 1'}
        if((Read-TraceReply $group) -notmatch 'OK GROUP'){throw 'Group error'}
        if((Read-TraceReply $streamCmd) -notmatch 'OK'){throw 'Stream error'}
    }
    Confirm-TraceIdle
    if($mode -ne 'TEXT'){$null=Read-TraceReply 'MODE JUSTFLOAT'}
    Start-Sleep -Seconds $Seconds
    if($mode -ne 'TEXT' -and (Read-TraceReply 'MODE TEXT') -notmatch 'OK TEXT'){throw 'Mode error'}
    Confirm-TraceIdle
    $null=Read-IdleRecord 'SAMPLEWHY'
}
function Measure-Contrast([string]$Kind,[int]$Round) {
    $window="$Kind-$Round"
    $binary=$Kind -in 'OFF','BASIC'
    $rate=if($Kind -eq 'SLOW'){'RATE 1'}else{'RATE 20'}
    $send=if($Kind -eq 'BASIC'){'STREAM 1'}else{'STREAM 0'}
    foreach($setting in 'GROUP BASIC',$send,$rate){
        if((Read-TraceReply $setting) -notmatch 'OK'){throw "Failed $setting"}
    }
    $null=Read-TraceReply 'RTSTATS'
    $null=Read-IdleRecord 'SAMPLEWHY'
    if($Version -like 'PWM*'){$null=Read-IdleRecord 'RTWINDOW'}
    Start-Sleep -Milliseconds (173*($Round-1))
    Confirm-TraceIdle
    $timer=[Diagnostics.Stopwatch]::StartNew()
    if($binary){$null=Read-TraceReply 'MODE JUSTFLOAT'}
    if($Kind -eq 'QUERY'){
        foreach($i in 1..8){
            Start-Sleep -Milliseconds ([Math]::Max(0,500*$i-[int]$timer.ElapsedMilliseconds))
            Confirm-TraceIdle
        }
    }
    Start-Sleep -Milliseconds ([Math]::Max(0,4450-[int]$timer.ElapsedMilliseconds))
    if($binary -and (Read-TraceReply 'MODE TEXT') -notmatch 'OK TEXT'){throw 'Text ACK missing'}
    Start-Sleep -Milliseconds ([Math]::Max(0,4550-[int]$timer.ElapsedMilliseconds))
    Confirm-TraceIdle
    $null=Read-IdleRecord 'SAMPLEWHY'
    $null=Read-TraceReply 'RTSTATS'
    if($Version -like 'PWM*'){
        $null=Read-IdleRecord 'RTWINDOW'
        if((Read-TraceReply 'STOPWHY') -notmatch 'detail,0,0 00000000,00000000,'){throw 'Unexpected STOP'}
        if($Version -in 'PWM16K-trace01','PWM16K-rt02br1-trace01','PWM16K-rt02br2-trace01','PWM16K-rt02br2-trace02'){
            $page=Read-TraceReply 'ARMTRACE'
            if($page -match 'TR2 '){
                if((Read-TraceReply 'ARMWINDOW') -notmatch 'TRA '){throw 'Incomplete trace'}
            }elseif($page.Trim() -ne 'NO TRACE'){throw 'Unexpected trace'}
        }
    }
}
function Measure-TracePair([string]$Kind,[int]$Index){
    $window="$Kind-$Index"
    Confirm-TraceIdle
    $null=Read-TraceReply 'RTSTATS'
    $begin=if($Kind -eq 'OFF'){'MODE JUSTFLOAT'}else{'MODE TEXT'}
    $null=Read-TraceReply $begin
    Start-Sleep -Milliseconds (1600+($Index*137)%500)
    if((Read-TraceReply 'MODE TEXT') -notmatch 'OK TEXT'){throw 'Text ACK missing'}
    $page=Read-TraceReply 'ARMTRACE'
    if($page -match 'TR2 '){
        if((Read-TraceReply 'ARMWINDOW') -notmatch 'TRA '){throw 'Missing trace window'}
    }elseif($page.Trim() -ne 'NO TRACE'){throw 'Invalid trace reply'}
    $null=Read-TraceReply 'RTSTATS'
    Confirm-TraceIdle
}
if($Contrast -and $Version -in 'trace01','dma01','r_dma01'){throw 'Contrast requires lock01, trace02 or r_trace01'}
if($VerifyStop -and $Version -notmatch '^PWM(10|16)K-rt02b((r[12])?-dma01|r2-dma02)$'){throw 'STOP check requires an RT-02B DMA candidate'}
try {
    $uart.Open()
    if((Read-TraceReply 'MODE TEXT') -notmatch 'OK TEXT'){throw 'No text ACK'}
    $expected=if($Version -like 'PWM*'){"V03-$Version"}elseif($Version -like 'r_*'){'V03-RT01R-'+$Version.Substring(2)}elseif($Version -eq 'dma01'){'V03-RT01-dma01'}else{"V03-T01-$Version"}
    if((Read-TraceReply 'VERSION') -notmatch "$expected JustFloat-V03/1"){throw 'Unexpected image'}
    if($FirstWindowOnly){
        $window='FIRST-CHECK'
        foreach($i in 1,2){
            foreach($name in 'RTWINDOW','SAMPLEWHY'){Read-IdleRecord $name}
            Read-TraceReply 'RTSTATS'
            Read-TraceReply 'STOPWHY'
            Read-IdleRecord 'STATUS'
            if($i -eq 1){Start-Sleep -Seconds 1}
        }
        if($VerifyStop){
            if((Read-TraceReply 'STOP').Trim() -ne 'OK'){throw 'STOP not acknowledged'}
            foreach($i in 1,2){
                Read-IdleRecord 'STATUS'
                Read-TraceReply 'RTSTATS'
                Read-TraceReply 'STOPWHY'
                Start-Sleep -Milliseconds 250
            }
        }
        return
    }
    Confirm-TraceIdle
    $null=Read-TraceReply 'STATS'
    if($Contrast -and $Version -in 'trace02','r_trace01'){
        foreach($setting in 'STREAM 0','RATE 20'){
            if((Read-TraceReply $setting) -notmatch 'OK'){throw $setting}
        }
        for($i=1;$i -le $Samples;$i++){
            $order=if($i%2){'TEXT','OFF'}else{'OFF','TEXT'}
            foreach($kind in $order){Measure-TracePair $kind $i}
        }
        Confirm-TraceIdle
        Read-TraceReply 'STATS'
        return
    }
    if($Version -like 'PWM*'){
        foreach($round in 1..3){
            $order='TEXT','BASIC','OFF','QUERY'
            if($round -eq 2){[array]::Reverse($order)}
            foreach($kind in $order){Measure-Contrast $kind $round}
        }
        Confirm-TraceIdle
        Read-TraceReply 'STATS'
        if($VerifyStop){
            $window='STOP-CHECK'
            if((Read-TraceReply 'STOP').Trim() -ne 'OK'){throw 'STOP not acknowledged'}
            $null=Read-TraceReply 'STOPWHY'
            foreach($i in 1,2){
                $status=Read-IdleRecord 'STATUS'
                if($status -notmatch 'MOE,sector 00000004,00000000,00000000,000000FF'){
                    throw 'STOP carrier or MOE readback'
                }
                $null=Read-TraceReply 'RTSTATS'
                if($i -eq 1){Start-Sleep -Milliseconds 250}
            }
        }
        return
    }
    if($Contrast){
        $order='TEXT','QUERY','OFF','BASIC','SLOW'
        try {
            foreach($round in 1..3){
                foreach($k in $order){Measure-Contrast $k $round}
                if($round -eq 1){[array]::Reverse($order)}
                else {$order='OFF','SLOW','QUERY','TEXT','BASIC'}
            }
        } finally {
            $null=Read-TraceReply 'MODE TEXT'
            $null=Read-TraceReply 'RATE 20'
            $null=Read-TraceReply 'STREAM 0'
        }
        Confirm-TraceIdle
        Read-TraceReply 'STATS'
        return
    }
    if($Version -in 'lock01','dma01','r_dma01'){
        foreach($label in 'TEXT-1','BASIC-1','STARTUP-1','TEXT-2','OFF-1','BASIC-2','OFF-2'){
            Measure-IdleWindow $label 3
        }
        Measure-IdleWindow 'BASIC-long' 12
        Measure-IdleWindow 'TEXT-long' 12
        Confirm-TraceIdle
        Read-TraceReply 'STATS'
        return
    }
    for($i=0;$i -lt $Samples;$i++){
        if($i -and ($i%10 -eq 0)){Confirm-TraceIdle}
        $page=Read-TraceReply 'ARMTRACE'
        if($page.Trim() -eq 'NO TRACE'){continue}
        if($page -notmatch 'TR2 '){throw 'Missing trace page'}
        if((Read-TraceReply 'ARMWINDOW') -notmatch 'TRA '){throw 'Missing window page'}
    }
    Confirm-TraceIdle
    $null=Read-TraceReply 'STATS'
} finally {
    $uart.Dispose()
    $log.Dispose()
}
