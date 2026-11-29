@echo off
rem Edit.bat      = size check, port check, build, then open the editor.
rem Edit.bat play = size check, port check, build, then the game window (ray tracing off; log: Saved\Logs\play.log).
setlocal
if "%UE_ROOT%"=="" set "UE_ROOT=C:\Program Files\Epic Games\UE_5.9"
set "UE-LocalDataCachePath=%~dp0DerivedDataCache"
rem Size check: a source file over 3000 lines or 150 KB prints a yellow BIG line (still one job? no need to split),
rem a file in notes\ (if you keep one) over 60 KB a red TOO BIG line.
for %%f in ("%~dp0Source\Nukacola\*.cpp" "%~dp0Source\Nukacola\*.h") do for /f %%n in ('find /c /v "" ^< "%%f"') do if %%n gtr 3000 powershell -NoProfile -Command "Write-Host 'BIG: %%~nxf is %%n lines: check it is still one job' -ForegroundColor Yellow"
for %%f in ("%~dp0Source\Nukacola\*.cpp" "%~dp0Source\Nukacola\*.h") do if %%~zf gtr 153600 powershell -NoProfile -Command "Write-Host 'BIG: %%~nxf is %%~zf bytes: check it is still one job' -ForegroundColor Yellow"
for %%f in ("%~dp0notes\*.*") do if %%~zf gtr 61440 powershell -NoProfile -Command "Write-Host 'TOO BIG: notes\%%~nxf is %%~zf bytes (limit 60 KB): trim it or move it to tools\reference' -ForegroundColor Red"
rem Port check: a "port: 0xADDR" or "todo: 0xADDR" tag whose address is not in tools\reference\fnv-index.tsv prints a red BAD PORT line.
if exist "%~dp0tools\reference\fnv-index.tsv" powershell -NoProfile -Command "$i=@{}; foreach($l in [IO.File]::ReadLines('%~dp0tools\reference\fnv-index.tsv')){ if($l.Length -ge 10){ $i[$l.Substring(0,10)]=1 } }; Select-String -Path '%~dp0Source\Nukacola\*.cpp','%~dp0Source\Nukacola\*.h' -Pattern '(port|todo): (0x[0-9A-Fa-f]{8})' -AllMatches | ForEach-Object { foreach($m in $_.Matches){ $a=$m.Groups[2].Value.ToLower(); if(-not $i[$a]){ Write-Host ('BAD PORT: '+$_.Filename+':'+$_.LineNumber+' '+$a+' is not in fnv-index.tsv') -ForegroundColor Red } } }"
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Build.ps1"
if errorlevel 1 (echo BUILD FAILED & pause & exit /b 1)
if /i "%1"=="play" (
  start "" "%UE_ROOT%\Engine\Binaries\Win64\UnrealEditor.exe" "%~dp0Nukacola.uproject" -game -windowed -ResX=1920 -ResY=1080 -log "-abslog=%~dp0Saved\Logs\play.log" -LocalDataCachePath="%~dp0DerivedDataCache" -dpcvars=r.RayTracing.Enable=0
) else (
  start "" "%UE_ROOT%\Engine\Binaries\Win64\UnrealEditor.exe" "%~dp0Nukacola.uproject" -LocalDataCachePath="%~dp0DerivedDataCache"
)
