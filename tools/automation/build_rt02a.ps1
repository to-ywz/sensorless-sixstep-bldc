# Offline-only, isolated RT-02A variants from Motor Control.
param([Parameter(Mandatory=$true)][string]$UV4,[ValidateSet(1,2)][int]$Divider=1)
$ErrorActionPreference='Stop'
$root=(Resolve-Path "$PSScriptRoot/../../firmware/projects/keil/lks32mc071").Path
$project=Join-Path $root "RT02A_div$Divider.uvprojx"
$xml=[xml](Get-Content "$root/LK_StdPeriph.uvprojx" -Raw)
$target=$xml.SelectSingleNode("//Target[TargetName='Motor Control']")
$option=$target.TargetOption
if($option.SelectNodes(".//*[starts-with(name(),'RunUserProg') and text()='1']").Count){throw 'Build hooks enabled'}
$define=$option.SelectSingleNode('TargetArmAds/Cads/VariousControls/Define')
if(!$define -or $define.InnerText){throw 'Unexpected defines'}
$out="ObjectsRT02ADiv$Divider"
$log=Join-Path $root "$out/build.log"
[void][IO.Directory]::CreateDirectory((Join-Path $root $out))
$handle=[IO.File]::Open($project,'CreateNew','Write','None')
try {
    try {
        $projectText=[IO.File]::ReadAllText((Join-Path $root 'LK_StdPeriph.uvprojx'))
        $index=$projectText.IndexOf('<TargetName>Motor Control</TargetName>')
        if($index -lt 0){throw 'Motor Control target missing'}
        $startTarget=$projectText.LastIndexOf('<Target>',$index)
        $targetList=$projectText.IndexOf('<Targets>')+'<Targets>'.Length
        $prefix=$projectText.Substring(0,$targetList)+[Environment]::NewLine
        $motor=$projectText.Substring($startTarget)
        $motor=$motor.Replace('ObjectsMotorControl',$out).Replace('ListingsMotorControl',"ListingsRT02ADiv$Divider")
        $motor=$motor.Replace('<FileName>motor_main.c</FileName>','<FileName>rt02a_adc_probe.c</FileName>').Replace('..\..\..\application\motor_main.c','..\..\..\tests\rt02a_adc_probe.c')
        foreach($name in 'motor_runtime.c','diagnostic.c'){
            $pattern='(?s)<File>\s*<FileName>'+[regex]::Escape($name)+'</FileName>(?:(?!</File>).)*</File>'
            if([regex]::Matches($motor,$pattern).Count -ne 1){throw "Unexpected source $name"}
            $motor=[regex]::Replace($motor,$pattern,'')
        }
        $pos=$motor.IndexOf('<Define></Define>',$motor.IndexOf('<Cads>'))
        if($pos -lt 0){throw 'Compiler defines missing'}
        $motor=$motor.Insert($pos+8,"RT02A_TRIGGER_DIV=$Divider")
        $candidateProject=[xml]($prefix+$motor)
        $actual=$candidateProject.SelectSingleNode("//Target[TargetName='Motor Control']")
        if($actual.SelectNodes(".//File[FileName='rt02a_adc_probe.c']").Count -ne 1 -or $actual.SelectNodes(".//File[FileName='motor_runtime.c' or FileName='motor_main.c' or FileName='diagnostic.c']").Count){throw 'Unexpected candidate inputs'}
        $bytes=[Text.Encoding]::UTF8.GetBytes($prefix+$motor)
        $handle.Write($bytes,0,$bytes.Length)
    } finally { $handle.Dispose() }
    $start=Get-Date
    $proc=Start-Process -FilePath $UV4 -WorkingDirectory $root -ArgumentList ('-r "{0}" -t "Motor Control" -o "{1}"' -f $project,$log) -WindowStyle Hidden -PassThru
    if(!$proc.WaitForExit(90000)){Stop-Process -Id $proc.Id; throw "Keil build timed out"}
    Get-Content $log -Tail 12
    $hex=Get-Item "$root/$out/MotorControl.hex"
    if($proc.ExitCode -ne 0 -or $hex.LastWriteTime -lt $start -or !(Select-String -Path $log -SimpleMatch '0 Error(s), 0 Warning(s)')){throw 'Build failed'}
    Get-FileHash $hex.FullName
} finally {
    Remove-Item -LiteralPath $project
}

