# Rebuild only. No debug, download, reset or target connection.
param([Parameter(Mandatory=$true)][string]$UV4, [switch]$NoTrace, [switch]$IrqTx, [switch]$Pwm10k)
$ErrorActionPreference='Stop'
$root=Resolve-Path "$PSScriptRoot\..\..\firmware\projects\keil\lks32mc071"
$source=Join-Path $root 'LK_StdPeriph.uvprojx'
$temp=Join-Path $root 'T01_trace.uvprojx'
if($IrqTx -and !$NoTrace){throw 'IRQ fallback requires -NoTrace'}
$variant=if($Pwm10k){'PWM10K'}else{'PWM16K'}
$variant+=if($IrqTx){'IRQ'}elseif($NoTrace){'DMA'}else{'Trace'}
$macro=if($IrqTx){'RT01_TX_IRQ'}elseif($NoTrace){''}else{'MOTOR_TIMING_TRACE'}
$variant='RT02BR1'+$variant
if($Pwm10k){$macro=('MOTOR_PWM_10K,'+$macro).TrimEnd(',')}
$out=Join-Path $root "Objects$variant"
$log=Join-Path $out 'trace-build.log'
$xml=[xml](Get-Content -LiteralPath $source -Raw -Encoding utf8)
$target=$xml.SelectSingleNode("//Target[TargetName='Motor Control']/TargetOption")
$define=$target.SelectSingleNode('TargetArmAds/Cads/VariousControls/Define')
if(!$define -or $define.InnerText -or $target.TargetCommonOption.OutputName -ne 'MotorControl'){throw 'Unexpected target'}
if($target.SelectNodes(".//*[starts-with(name(),'RunUserProg') and text()='1']").Count){throw 'Build hooks enabled'}
[void][IO.Directory]::CreateDirectory($out)
$handle=[IO.File]::Open($temp,'CreateNew','Write','None')
try {
    try {
        $raw=[IO.File]::ReadAllText($source)
        $at=$raw.IndexOf('<TargetName>Motor Control</TargetName>')
        $pos=$raw.IndexOf('<Define></Define>',$raw.IndexOf('<Cads>',$at))
        $raw=$raw.Insert($pos+8,$macro).Replace('ObjectsMotorControl',"Objects$variant").Replace('ListingsMotorControl',"Listings$variant")
        $options=([xml]$raw).SelectSingleNode("//Target[TargetName='Motor Control']/TargetOption/TargetCommonOption")
        if($options.OutputDirectory -ne ".\Objects$variant\" -or $options.ListingPath -ne ".\Listings$variant\"){throw 'Unexpected output path'}
        if(([xml]$raw).SelectSingleNode("//Target[TargetName='Motor Control']//Cads/VariousControls/Define").InnerText -ne $macro){throw 'Invalid trace define'}
        $buf=[Text.Encoding]::UTF8.GetBytes($raw)
        $handle.Write($buf,0,$buf.Length)
    } finally { $handle.Dispose() }
    $start=Get-Date
    $proc=Start-Process -FilePath $UV4 -WorkingDirectory $root -ArgumentList ('-r "{0}" -t "Motor Control" -o "{1}"' -f $temp,$log) -WindowStyle Hidden -PassThru -Wait
    Write-Output $proc.ExitCode
    Get-Content $log -Tail 8
    $hex=Get-Item "$out\MotorControl.hex"
    if($proc.ExitCode -ne 0 -or $hex.LastWriteTime -lt $start -or !(Select-String -Path $log -SimpleMatch '0 Error(s), 0 Warning(s)')){throw 'Trace build failed'}
    (Get-FileHash $hex.FullName).Hash
} finally {
    Remove-Item -LiteralPath $temp
}
