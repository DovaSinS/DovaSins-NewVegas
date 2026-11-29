# Probe.ps1: build, start and talk to NvProbe (our logger + controller DLL inside the real Fallout New Vegas).
#   .\Probe.ps1 build            compile NvProbe.cpp (32-bit) and copy the DLL to the game's Data\NVSE\Plugins
#   .\Probe.ps1 remove           remove NvProbe.dll from the game's Data\NVSE\Plugins folder
#   .\Probe.ps1 start [save|new] start the game (remembers its PID); with a save name, also load that save (nvprobe = Goodsprings, DLC pop-ups already closed);
#                                with "new": click past the splashes, New, Yes (overwrites the autosave), skip the intro, close the DLC pop-ups,
#                                then save "nvnew" (start nvnew = quick restart at Doc Mitchell's house)
#   .\Probe.ps1 stop             close the game this script started (that PID only)
#   .\Probe.ps1 send <order>     send one order: ping | con <console line> | menus | menu [ids] | watch <ms> [ids] | log <text> | click <menu> <path> | key tap <code> <ms> | point <x> <y> | mouse tap <button> <ms> | player | forcesave <name>
#   .\Probe.ps1 shot [name]      screenshot of the game window -> Saved\real-game\<name>.png
# Log: Saved\real-game\NvProbe.log
param([Parameter(Position = 0)][string]$Do = 'help', [Parameter(Position = 1, ValueFromRemainingArguments)][string[]]$Rest)
$ErrorActionPreference = 'Stop'
$Proj = Split-Path $PSScriptRoot
$Out = "$Proj\Saved\real-game"
$Data = if ($env:NV_GAME_DATA) { $env:NV_GAME_DATA } else { (Select-String -Path "$Proj\Config\DefaultGame.ini" -Pattern '^DataDirectory=(.+)$').Matches[0].Groups[1].Value }
$Game = Split-Path ($Data -replace '/', '\')
$Port = if ($env:NVPROBE_PORT) { [int]$env:NVPROBE_PORT } else { 8571 }
New-Item -ItemType Directory -Force $Out | Out-Null

switch ($Do) {
    'build' {
        $vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath
        # Options go through a response file: the log folder has spaces and must reach the compiler as a quoted C string.
        # It is baked in because the Epic launcher starts the game, so no env var of ours reaches it.
        $f = $Out -replace '\\', '/'
        '/nologo /O2 /MT /LD /W3 "/DNVPROBE_DIR=\"' + $f + '\"" "' + "$PSScriptRoot\NvProbe.cpp" + '" "/Fo' + $f + '/" "/Fe' + $f + '/NvProbe.dll" /link ws2_32.lib user32.lib' | Set-Content "$Out\build.rsp" -Encoding ascii
        $cl = "`"$vs\VC\Auxiliary\Build\vcvarsall.bat`" x86 >nul 2>nul && cl `"@$Out\build.rsp`""
        cmd /c $cl
        if ($LASTEXITCODE) { throw "build failed" }
        New-Item -ItemType Directory -Force "$Game\Data\NVSE\Plugins" | Out-Null
        Copy-Item "$Out\NvProbe.dll" "$Game\Data\NVSE\Plugins\NvProbe.dll" -Force
        "built -> $Game\Data\NVSE\Plugins\NvProbe.dll"
    }
    'remove' {
        Remove-Item "$Out\armed" -ErrorAction SilentlyContinue
        $dll = "$Game\Data\NVSE\Plugins\NvProbe.dll"
        if (Test-Path $dll) { Remove-Item $dll -Force; "removed -> $dll" }
        else { "not installed: $dll" }
    }
    'start' {
        # Epic copy: the exe bounces through the Epic launcher, which opens the game's own launcher; its PLAY then
        # starts the game with xNVSE loaded.  src: doc https://www.nexusmods.com/newvegas/mods/81281 (Epic Games Patcher)
        Add-Type 'using System; using System.Runtime.InteropServices; public class NvMsg { [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l); }'
        # A shell with NoDefaultCurrentDirectoryInExePath set (some tool shells do) hands it to a cold-started Epic, whose Launcher.exe then
        # cannot find FalloutNVLauncher.exe in its locale folder ("Launcher Error: CreateProcess"; seen with Process Monitor 2026-11-22).
        Remove-Item Env:NoDefaultCurrentDirectoryInExePath -ErrorAction SilentlyContinue
        Set-Content "$Out\armed" (Get-Date -Format o)   # wakes the DLL if the game loads it within 15 minutes; without it the DLL stays asleep
        $before = @(Get-Process FalloutNV -ErrorAction SilentlyContinue | ForEach-Object Id)
        if (-not (Get-Process FalloutNVLauncher -ErrorAction SilentlyContinue)) { Start-Process "$Game\FalloutNV.exe" -WorkingDirectory $Game }
        foreach ($i in 1..120) {
            Start-Sleep -Milliseconds 500
            $p = Get-Process FalloutNV -ErrorAction SilentlyContinue | Where-Object { $before -notcontains $_.Id -and $_.MainWindowHandle -ne 0 } | Select-Object -First 1
            if ($p) {
                $p.Id | Set-Content "$Out\game.pid"; "game started, pid $($p.Id)"
                $send = { & $PSCommandPath send @args }
                # Close each DLC "items added" pop-up (menu 1001) until only the HUD (1004) shows for 4 checks in a row
                # (about 12 s: the pop-ups come one by one). $escape: tap Escape while something else shows (skips the intro movie).
                $closePopups = {
                    param($escape)
                    $n = 0; $quiet = 0
                    foreach ($j in 1..80) {
                        Start-Sleep 3
                        $m = & $send menus
                        if ($m -match '1001') { & $send click 1001 MessageMenu/NOGLOW_BRANCH/MM_MainRect/MM_ButtonList/MM_Button | Out-Null; $n++; $quiet = 0 }
                        elseif ($m -match '^visible: 1004\s*$') { if (++$quiet -ge 4) { return $n } }
                        else { $quiet = 0; if ($escape) { & $send key tap 0x01 150 | Out-Null } }
                    }
                    throw "pop-ups or loading did not settle in 4 minutes"
                }
                if ($Rest -and $Rest[0] -eq 'new') {   # a real New Game, the way a player does it, all through the DLL
                    foreach ($j in 1..90) { Start-Sleep 1; if ((& $send menus) -match '1013') { break } }
                    # Each splash waits for a click. Click where New is until the game's confirm box shows (or New starts at once).
                    # New and Yes: screen fractions of the pixels measured on Saved\real-game\newgame-hover2.png / newgame-clicked4.png
                    # (1680x720 window: New 1625,290; Yes 1318,243). Other window shapes are unproven: the menu may stay at the right edge.
                    $asked = $false
                    foreach ($j in 1..10) {
                        Start-Sleep 4
                        & $send point 0.9673 0.4028 | Out-Null; & $send mouse tap 0 100 | Out-Null; Start-Sleep 2
                        if ((& $send menu 1013) -match 'Start a new game') { $asked = $true; break }
                        if ((& $send menus) -notmatch '1013') { break }
                    }
                    if ($asked) { & $send point 0.7845 0.3375 | Out-Null; & $send mouse tap 0 100 | Out-Null; "clicked New, then Yes" } else { "clicked New" }
                    # The intro movie: Escape skips it. Then the DLC "items added" pop-ups.
                    $closed = & $closePopups $true
                    "closed $closed pop-ups"; & $send player
                    # Quick restart point in the bed (Probe.ps1 start nvnew). The game refuses saves here (player under
                    # AI control), so the DLL's forcesave turns its CanSave gate off for this one save.
                    & $send forcesave nvnew | Out-Null; Start-Sleep 3
                    $sv = "$env:USERPROFILE\Documents\My Games\FalloutNV_Epic\Saves\nvnew.fos"
                    if ((Test-Path $sv) -and (Get-Item $sv).LastWriteTime -gt (Get-Date).AddMinutes(-1)) { "saved nvnew" } else { "NOT saved nvnew" }
                    return
                }
                if ($Rest) {   # a save name: wait for the main menu (menu 1013), then load it with the game's own console
                    foreach ($j in 1..90) { Start-Sleep 1; if ((& $PSCommandPath send menus) -match '1013') { break } }
                    & $PSCommandPath send con load $Rest[0] | Out-Null
                    # "start <save> watch": log NPCs + player every 250 ms when they change, from the load on (no menu dumps)
                    if ($Rest.Count -gt 1 -and $Rest[1] -eq 'watch') { & $send log "load $($Rest[0])" | Out-Null; & $send watch 250 0 | Out-Null }
                    # Loading also shows the DLC "items added" pop-ups again (seen: Caravan Pack), a few seconds after the world is up.
                    $closed = & $closePopups $false
                    "loaded save $($Rest[0]), closed $closed pop-ups"; return
                }
                return
            }
            $l = Get-Process FalloutNVLauncher -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
            if ($l -and $i % 6 -eq 0) {
                $at = [IntPtr](107 * 65536 + 733)   # PLAY in the launcher window, measured on its picture (Saved\real-game\launcher.png)
                [NvMsg]::PostMessage($l.MainWindowHandle, 0x200, [IntPtr]0, $at) | Out-Null   # WM_MOUSEMOVE
                [NvMsg]::PostMessage($l.MainWindowHandle, 0x201, [IntPtr]1, $at) | Out-Null   # WM_LBUTTONDOWN
                [NvMsg]::PostMessage($l.MainWindowHandle, 0x202, [IntPtr]0, $at) | Out-Null   # WM_LBUTTONUP
            }
        }
        throw "the game did not start in 60 s"
    }
    'stop' {
        Remove-Item "$Out\armed" -ErrorAction SilentlyContinue
        if (-not (Test-Path "$Out\game.pid")) { "no game.pid: this script did not start a game (use .\Probe.ps1 start)"; return }
        $id = [int](Get-Content "$Out\game.pid")
        $p = Get-Process -Id $id -ErrorAction SilentlyContinue
        if (-not ($p -and $p.ProcessName -eq 'FalloutNV')) { "pid $id is not a running game"; return }
        & $PSCommandPath send con qqq | Out-Null   # the game's own quit first (console command QuitGame)
        if ($p.WaitForExit(15000)) { "closed pid $id" } else { Stop-Process -Id $id; "stopped pid $id (hard kill: qqq did not close it in 15 s)" }
    }
    'send' {
        curl.exe -s --max-time 30 --data-binary ($Rest -join ' ') "http://127.0.0.1:$Port/"
    }
    'shot' {
        Add-Type -AssemblyName System.Drawing
        Add-Type 'using System; using System.Runtime.InteropServices; public class NvWin { [StructLayout(LayoutKind.Sequential)] public struct R { public int L, T, Rt, B; } [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out R r); [DllImport("user32.dll")] public static extern bool SetProcessDPIAware(); [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint f); }'
        [NvWin]::SetProcessDPIAware() | Out-Null
        if (-not (Test-Path "$Out\game.pid")) { "no game.pid: this script did not start a game (use .\Probe.ps1 start)"; return }
        $p = Get-Process -Id ([int](Get-Content "$Out\game.pid")) -ErrorAction SilentlyContinue
        if (-not ($p -and $p.ProcessName -eq 'FalloutNV')) { "the game this script started is not running"; return }
        $r = New-Object NvWin+R
        [NvWin]::GetWindowRect($p.MainWindowHandle, [ref]$r) | Out-Null
        $bmp = New-Object Drawing.Bitmap ($r.Rt - $r.L), ($r.B - $r.T)
        # The game window itself, even with other windows on top (PW_RENDERFULLCONTENT = 2, Windows 8.1+)
        $g = [Drawing.Graphics]::FromImage($bmp); $dc = $g.GetHdc()
        [NvWin]::PrintWindow($p.MainWindowHandle, $dc, 2) | Out-Null
        $g.ReleaseHdc($dc)
        $file = "$Out\$(if ($Rest) { $Rest[0] } else { 'shot' }).png"
        $bmp.Save($file)
        $file
    }
    default { Get-Content $PSCommandPath -TotalCount 10 }
}
