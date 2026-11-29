$ErrorActionPreference = 'Stop'
# Live rebuild. When this project's game (or editor) is open, UnrealBuildTool refuses a normal build ("Unable to build while Live Coding
# is active"), so the open game is asked to rebuild itself: Unreal's Live Coding compiles the changed .cpp files and patches them into the
# running game (function bodies; a changed struct or header still needs the game closed and a normal build).
# How: the engine's own MCP server inside the game (port 8000) runs the console command LiveCoding.Compile through the ConsoleToolset
# plugin. That plugin is OFF in Nukacola.uproject (it lets local programs run console commands in the game): to use live rebuild, set its
# "Enabled" to true yourself. With it off, this branch stops with "LIVE REBUILD NOT SENT"; close the game and build normally instead.
# The result is read from the game's log. Headless checks see the change only after a normal build.
$open = Get-CimInstance Win32_Process -Filter "Name='UnrealEditor.exe'" | Where-Object { $_.CommandLine -match 'Nukacola\.uproject' } | Select-Object -First 1
if ($open) {
    $log = if ($open.CommandLine -match '-abslog=([^"]+)') { $Matches[1].Trim() } else { "$PSScriptRoot\Saved\Logs\Nukacola.log" }
    if (-not (Test-Path $log)) { Write-Host "LIVE REBUILD NOT SENT: the open game has no log at $log yet (close it and build normally)" -ForegroundColor Red; exit 1 }
    $from = (Get-Item $log).Length
    $url = 'http://localhost:8000/mcp'; $head = @{ Accept = 'application/json, text/event-stream' }
    function Rpc($id, $method, $params) {
        $body = @{ jsonrpc = '2.0'; id = $id; method = $method; params = $params } | ConvertTo-Json -Depth 8 -Compress
        Invoke-WebRequest -Uri $url -Method Post -ContentType 'application/json' -Headers $head -Body $body -UseBasicParsing
    }
    try {
        $r = Rpc 1 'initialize' @{ protocolVersion = '2025-06-18'; capabilities = @{}; clientInfo = @{ name = 'Build.ps1'; version = '1' } }
        $head['Mcp-Session-Id'] = "$($r.Headers['Mcp-Session-Id'])"
        $sets = (Rpc 2 'tools/call' @{ name = 'list_toolsets'; arguments = @{} }).Content
        $set = [regex]::Match($sets, '[\w.]*ConsoleToolset[\w.]*').Value
        if (-not $set) { throw "the game has no ConsoleToolset (close the game and start it again once: the plugin loads at start). Toolsets: $sets" }
        $call = (Rpc 3 'tools/call' @{ name = 'call_tool'; arguments = @{ toolset_name = $set; tool_name = 'RunConsoleCommand'; arguments = @{ Command = 'LiveCoding.Compile' } } }).Content
        if ($call -match '"isError"\s*:\s*true') { throw "the game refused the command: $call" }
    } catch { Write-Host "LIVE REBUILD NOT SENT: $($_.Exception.Message)" -ForegroundColor Red; exit 1 }
    Write-Host "Live rebuild sent to the open game (PID $($open.ProcessId)). Waiting for Live Coding..."
    $end = (Get-Date).AddMinutes(5); $seen = 0; $result = ''
    while (-not $result -and (Get-Date) -lt $end) {
        Start-Sleep -Milliseconds 500
        $fs = [IO.File]::Open($log, 'Open', 'Read', 'ReadWrite'); $fs.Position = $from; $text = (New-Object IO.StreamReader($fs)).ReadToEnd(); $fs.Close()
        $lines = @($text -split "`r?`n" | Where-Object { $_ -match 'LogLiveCoding' })
        for (; $seen -lt $lines.Count; $seen++) {
            $l = $lines[$seen] -replace '^.*LogLiveCoding: (Display: |Warning: |Error: )?', ''; Write-Host $l
            if ($l -match 'error|failed|Unable') { $result = 'FAILED' } elseif ($l -match 'Finished|succe|No changes|no code changes') { if (-not $result) { $result = 'OK' } }
        }
    }
    if (-not $result) { $result = 'NO ANSWER in 5 minutes' }
    if ($result -eq 'FAILED') { Select-String -Path "$env:LOCALAPPDATA\UnrealBuildTool\Log.txt" -Pattern ': error ' | Select-Object -Last 10 | ForEach-Object { Write-Host $_.Line -ForegroundColor Red } }   # the compiler's own lines
    Write-Host "Result: Live $result"
    exit $(if ($result -eq 'OK') { 0 } else { 1 })
}
$workers = [Math]::Max(1, [int][Math]::Floor([Environment]::ProcessorCount * 0.8))
$ue = if ($env:UE_ROOT) { $env:UE_ROOT } else { 'C:\Program Files\Epic Games\UE_5.9' }
& "$ue\Engine\Build\BatchFiles\Build.bat" NukacolaEditor Win64 Development "-Project=$PSScriptRoot\Nukacola.uproject" -WaitMutex "-MaxParallelActions=$workers"
exit $LASTEXITCODE
