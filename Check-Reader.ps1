param([switch]$AllRecords,[string]$Check)
$ErrorActionPreference = 'Stop'
$checkArgs = @("$PSScriptRoot\Nukacola.uproject", '-run=NewVegasRead', '-MakeBlueprints', '-unattended', '-nop4', '-nullrhi', '-nosound', '-UTF8Output')
if ($AllRecords) { $checkArgs += '-AllRecords' }
if ($Check) { $checkArgs += "-Check=$Check" }
$ue = if ($env:UE_ROOT) { $env:UE_ROOT } else { 'C:\Program Files\Epic Games\UE_5.9' }
& "$ue\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" @checkArgs
exit $LASTEXITCODE
