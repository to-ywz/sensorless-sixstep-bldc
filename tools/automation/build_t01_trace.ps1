# Rebuild only. No debug, download, reset or target connection.
param([Parameter(Mandatory=$true)][string]$UV4, [switch]$NoTrace, [switch]$IrqTx, [switch]$LogicOnly, [switch]$CutoffWitness, [switch]$StageProbe,
      [ValidateSet('External','R69','U')][string]$OcSource='External',
      [ValidateRange(-1,3)][int]$GainCode=-1)
$ErrorActionPreference='Stop'
$root=Resolve-Path "$PSScriptRoot\..\..\firmware\projects\keil\lks32mc071"
$source=Join-Path $root 'LK_StdPeriph.uvprojx'
$temp=Join-Path $root 'T01_trace.uvprojx'
if($IrqTx -and !$NoTrace){throw 'IRQ fallback requires -NoTrace'}
$variant='PWM16K'
$variant+=if($IrqTx){'IRQ'}elseif($NoTrace){'DMA'}else{'Trace'}
$macro=if($IrqTx){'RT01_TX_IRQ'}elseif($NoTrace){''}else{'MOTOR_TIMING_TRACE'}
$variant='V03A2'+$variant
if($CutoffWitness -and !$LogicOnly){throw 'Cutoff witness requires -LogicOnly'}
if($StageProbe -and (!$LogicOnly -or $CutoffWitness)){throw 'Stage probe requires LogicOnly without cutoff witness'}
if($LogicOnly){
    if(!$NoTrace -or $IrqTx -or $OcSource -ne 'External'){throw 'Logic target requires 16 kHz DMA external OC'}
    $variant+='Logic'
    $macro='V03_LOGIC_ONLY'
    if($StageProbe){$macro+=',V03_STAGE_PROBE'; $variant+='Stage1'}
    if($CutoffWitness){$macro+=',V03_CUTOFF_WITNESS'; $variant+='Trip50'}
}
if($OcSource -ne 'External'){
    if(!$NoTrace -or $IrqTx -or $GainCode -lt 0){throw 'Explicit gain and isolated 16K DMA required'}
    $inputCode=if($OcSource -eq 'R69'){3}else{2}
    $macro="LKS_OC_SOURCE=$inputCode,LKS_OC_GAIN_CODE=$GainCode"
    $variant+="Oc${OcSource}G$GainCode"
}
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
