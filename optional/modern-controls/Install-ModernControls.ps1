<#
.SYNOPSIS
    Installs (or uninstalls) sensible modern FPS + Tactical RTS controls and
    tutorial keybind prompt fixes for Brothers in Arms: Road to Hill 30.

.DESCRIPTION
    - Patches [Engine.Input] keybindings in System\DefUser.ini, System\User.ini,
      and all existing profiles under %APPDATA%\Gearbox Software\Brothers In Arms\*\User.ini
      while preserving your existing FOV, mouse sensitivity, audio, and profile name.
    - Updates System\keys.int, System\TrainingButtons.int, System\D0_0130_EAGLES.int,
      and System\D1_0900_VIERVILLE.int so all in-game tutorial and hint prompts
      accurately display the modern bindings.
    - Automatically creates a backup in <GameRoot>\_backup_modern_controls\ before
      making any changes (never overwrites an existing backup).

.PARAMETER GameSystemDir
    Path to the game's System folder containing bia.exe (auto-detected if omitted).

.PARAMETER Uninstall
    Restores all files from <GameRoot>\_backup_modern_controls\.
#>
[CmdletBinding()]
param(
    [string]$GameSystemDir = "",
    [switch]$Uninstall
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

# Windows-1252 preserves legacy UE2 curly quotes/apostrophes in .int files byte-for-byte.
try {
    $Enc1252 = [System.Text.Encoding]::GetEncoding(1252)
} catch {
    [System.Text.Encoding]::RegisterProvider([System.Text.CodePagesEncodingProvider]::Instance)
    $Enc1252 = [System.Text.Encoding]::GetEncoding(1252)
}

function Resolve-GameSystemDir {
    param([string]$Requested)

    if ($Requested) {
        $trimmed = $Requested.Trim().Trim('"')
        if (Test-Path (Join-Path $trimmed "bia.exe")) { return (Resolve-Path $trimmed).Path }
        if (Test-Path (Join-Path $trimmed "System\bia.exe")) { return (Resolve-Path (Join-Path $trimmed "System")).Path }
        throw "Could not find bia.exe in '$trimmed' or '$trimmed\System'."
    }

    $candidates = @(
        (Get-Location).Path,
        (Join-Path (Get-Location).Path "System"),
        $PSScriptRoot,
        (Join-Path $PSScriptRoot "System"),
        "C:\Program Files (x86)\Steam\steamapps\common\Brothers in Arms - Road to Hill 30\System",
        "D:\SteamLibrary\steamapps\common\Brothers in Arms - Road to Hill 30\System",
        "C:\GOG Games\Brothers in Arms - Road to Hill 30\System",
        "D:\Games\Brothers In Arms\System",
        "C:\Games\Brothers In Arms\System",
        "C:\Program Files (x86)\Ubisoft\Gearbox Software\Brothers in Arms\System"
    )

    foreach ($c in $candidates) {
        if ($c -and (Test-Path (Join-Path $c "bia.exe"))) {
            return (Resolve-Path $c).Path
        }
    }

    Write-Host "Could not auto-detect your Brothers in Arms installation." -ForegroundColor Yellow
    $inputPath = Read-Host "Enter the path to your Brothers In Arms folder (or its System folder)"
    if (-not $inputPath) { throw "Installation cancelled (no path entered)." }
    return (Resolve-GameSystemDir -Requested $inputPath)
}

function Backup-Once {
    param(
        [string]$SourceFile,
        [string]$BackupFile
    )
    if (-not (Test-Path $SourceFile)) { return }
    $parent = Split-Path -Parent $BackupFile
    if (-not (Test-Path $parent)) { New-Item -ItemType Directory -Path $parent -Force | Out-Null }
    if (-not (Test-Path $BackupFile)) {
        Copy-Item -Path $SourceFile -Destination $BackupFile -Force
    }
}

function Patch-UserIni {
    param(
        [string]$Path,
        [hashtable]$KeyMap
    )

    $raw = [System.IO.File]::ReadAllText($Path, $Enc1252)
    $nl = if ($raw.Contains("`r`n")) { "`r`n" } else { "`n" }
    $lines = [System.Collections.Generic.List[string]]::new()
    foreach ($l in ($raw -split "\r?\n")) { $lines.Add($l) }

    $inInput = $false
    $inputEndIdx = -1
    $seen = @{}

    for ($i = 0; $i -lt $lines.Count; $i++) {
        $trim = $lines[$i].Trim()
        if ($trim -match '^\[(.+)\]$') {
            if ($inInput -and $inputEndIdx -lt 0) { $inputEndIdx = $i }
            $inInput = ($Matches[1].ToLowerInvariant() -eq 'engine.input')
            continue
        }
        if ($inInput -and $trim -match '^([^;=\s]+)=(.*)$') {
            $k = $Matches[1]
            foreach ($targetKey in $KeyMap.Keys) {
                if ($k.Equals($targetKey, [System.StringComparison]::OrdinalIgnoreCase)) {
                    $lines[$i] = "$targetKey=$($KeyMap[$targetKey])"
                    $seen[$targetKey] = $true
                    break
                }
            }
        }
    }

    if ($inInput -and $inputEndIdx -lt 0) { $inputEndIdx = $lines.Count }

    # Insert any keys that weren't already present in [Engine.Input] (e.g. Mouse4/Mouse5 in DefUser.ini)
    if ($inputEndIdx -ge 0) {
        $toInsert = @()
        foreach ($targetKey in ($KeyMap.Keys | Sort-Object)) {
            if (-not $seen.ContainsKey($targetKey)) {
                $toInsert += "$targetKey=$($KeyMap[$targetKey])"
            }
        }
        if ($toInsert.Count -gt 0) {
            $insertAt = $inputEndIdx
            while ($insertAt -gt 0 -and $lines[$insertAt - 1].Trim() -eq "") { $insertAt-- }
            for ($j = 0; $j -lt $toInsert.Count; $j++) {
                $lines.Insert($insertAt + $j, $toInsert[$j])
            }
        }
    }

    $outText = [string]::Join($nl, $lines)
    [System.IO.File]::WriteAllText($Path, $outText, $Enc1252)
}

function Patch-IniEntries {
    param(
        [string]$Path,
        [string]$SectionName,
        [System.Collections.Specialized.OrderedDictionary]$Entries
    )

    $raw = [System.IO.File]::ReadAllText($Path, $Enc1252)
    $nl = if ($raw.Contains("`r`n")) { "`r`n" } else { "`n" }
    $lines = [System.Collections.Generic.List[string]]::new()
    foreach ($l in ($raw -split "\r?\n")) { $lines.Add($l) }

    $inSection = $false
    $sectionEndIdx = -1
    $seen = @{}

    for ($i = 0; $i -lt $lines.Count; $i++) {
        $trim = $lines[$i].Trim()
        if ($trim -match '^\[(.+)\]$') {
            if ($inSection -and $sectionEndIdx -lt 0) { $sectionEndIdx = $i }
            $inSection = $Matches[1].Equals($SectionName, [System.StringComparison]::OrdinalIgnoreCase)
            continue
        }
        if ($inSection -and $trim -match '^([^;=\s]+)=(.*)$') {
            $k = $Matches[1]
            foreach ($ek in $Entries.Keys) {
                if ($k.Equals($ek, [System.StringComparison]::OrdinalIgnoreCase)) {
                    $lines[$i] = "$ek=$($Entries[$ek])"
                    $seen[$ek] = $true
                    break
                }
            }
        }
    }

    if ($inSection -and $sectionEndIdx -lt 0) { $sectionEndIdx = $lines.Count }
    if ($sectionEndIdx -lt 0) {
        throw "Section [$SectionName] not found in $Path."
    }

    $insertAt = $sectionEndIdx
    while ($insertAt -gt 0 -and $lines[$insertAt - 1].Trim() -eq "") { $insertAt-- }
    $offset = 0
    foreach ($ek in $Entries.Keys) {
        if (-not $seen.ContainsKey($ek)) {
            $lines.Insert($insertAt + $offset, "$ek=$($Entries[$ek])")
            $offset++
        }
    }

    $outText = [string]::Join($nl, $lines)
    [System.IO.File]::WriteAllText($Path, $outText, $Enc1252)
}

function Patch-TextReplacements {
    param(
        [string]$Path,
        [System.Collections.Specialized.OrderedDictionary]$Replacements
    )

    $text = [System.IO.File]::ReadAllText($Path, $Enc1252)
    foreach ($old in $Replacements.Keys) {
        $new = $Replacements[$old]
        if ($text.Contains($old)) {
            $text = $text.Replace($old, $new)
        }
    }
    [System.IO.File]::WriteAllText($Path, $text, $Enc1252)
}

# ---- Main ----
$systemDir = Resolve-GameSystemDir -Requested $GameSystemDir
$gameRoot = Split-Path -Parent $systemDir
$backupRoot = Join-Path $gameRoot "_backup_modern_controls"
$appDataRoot = Join-Path $env:APPDATA "Gearbox Software\Brothers In Arms"

Write-Host "Game System directory: $systemDir" -ForegroundColor Cyan

if ($Uninstall) {
    if (-not (Test-Path $backupRoot)) {
        throw "No backup found at '$backupRoot'. Nothing to restore."
    }

    $sysBackup = Join-Path $backupRoot "System"
    if (Test-Path $sysBackup) {
        foreach ($f in @(Get-ChildItem -Path $sysBackup -File)) {
            Copy-Item -Path $f.FullName -Destination (Join-Path $systemDir $f.Name) -Force
            Write-Host "  Restored System\$($f.Name)" -ForegroundColor Green
        }
    }

    $profBackup = Join-Path $backupRoot "AppData"
    if (Test-Path $profBackup) {
        foreach ($dir in @(Get-ChildItem -Path $profBackup -Directory)) {
            $profName = $dir.Name
            $dstProfile = Join-Path $appDataRoot $profName
            if (Test-Path $dstProfile) {
                foreach ($f in @(Get-ChildItem -Path $dir.FullName -File)) {
                    Copy-Item -Path $f.FullName -Destination (Join-Path $dstProfile $f.Name) -Force
                    Write-Host "  Restored AppData\$profName\$($f.Name)" -ForegroundColor Green
                }
            }
        }
    }

    Write-Host "`nOriginal controls and tutorial files restored!" -ForegroundColor Green
    exit 0
}

# Modern FPS + Tactical RTS keybind map
$modernKeys = @{
    "1"              = "ASelectUnitFire"
    "2"              = "ASelectUnitAssault"
    "W"              = "MoveForward"
    "S"              = "MoveBackward"
    "A"              = "StrafeLeft"
    "D"              = "StrafeRight"
    "Space"          = "Continue | Jump"
    "Ctrl"           = "Duck"
    "C"              = "Duck"
    "LeftMouse"      = "Fire"
    "RightMouse"     = "AZoom"
    "MiddleMouse"    = ""
    "MouseWheelUp"   = "ASelectWeapon | PrevOracleCamTarget"
    "MouseWheelDown" = "ASelectWeapon | NextOracleCamTarget"
    "Mouse4"         = "ACommand"
    "Mouse5"         = "MeleeAttack"
    "E"              = "ACommand"
    "F"              = "AUse | PrevOracleCamTarget"
    "R"              = "AUse"
    "G"              = "AltFire | NextOracleCamTarget"
    "Q"              = "ASelectWeapon"
    "V"              = "MeleeAttack"
    "Tab"            = "ActivateOracleKey"
    "Shift"          = "UnitSelect"
    "Z"              = "FallInInput"
    "X"              = "FallOutInput"
    "Left"           = "PrevOracleCamTarget"
    "Right"          = "NextOracleCamTarget"
    "Up"             = "OracleCamTargetObjective"
    "Down"           = "OracleCamTargetSelf"
    "O"              = "OracleCamTargetObjective"
    "B"              = "OracleCamTargetSelf"
}

# 1. Patch System\DefUser.ini and System\User.ini
foreach ($iniName in @("DefUser.ini", "User.ini")) {
    $iniPath = Join-Path $systemDir $iniName
    if (Test-Path $iniPath) {
        Backup-Once -SourceFile $iniPath -BackupFile (Join-Path $backupRoot "System\$iniName")
        Patch-UserIni -Path $iniPath -KeyMap $modernKeys
        Write-Host "  Updated System\$iniName" -ForegroundColor Green
    }
}

# 2. Patch all existing AppData profiles
if (Test-Path $appDataRoot) {
    foreach ($prof in @(Get-ChildItem -Path $appDataRoot -Directory)) {
        $profUserIni = Join-Path $prof.FullName "User.ini"
        if (Test-Path $profUserIni) {
            Backup-Once -SourceFile $profUserIni -BackupFile (Join-Path $backupRoot "AppData\$($prof.Name)\User.ini")
            Patch-UserIni -Path $profUserIni -KeyMap $modernKeys
            Write-Host "  Updated AppData profile '$($prof.Name)'\User.ini" -ForegroundColor Green
        }
    }
} else {
    Write-Host "  Note: No AppData profiles found yet (new profiles will inherit System\DefUser.ini)." -ForegroundColor Yellow
}

# 3. Patch System\keys.int (clean uppercase key names for CTRL, ALT, Mouse4/5, etc.)
$keysInt = Join-Path $systemDir "keys.int"
if (Test-Path $keysInt) {
    Backup-Once -SourceFile $keysInt -BackupFile (Join-Path $backupRoot "System\keys.int")
    $keyNames = [ordered]@{
        "LShift"    = '"LEFT SHIFT"'
        "RShift"    = '"RIGHT SHIFT"'
        "Ctrl"      = '"CTRL"'
        "LControl"  = '"LEFT CTRL"'
        "RControl"  = '"RIGHT CTRL"'
        "Alt"       = '"ALT"'
        "Backspace" = '"BACKSPACE"'
        "Tilde"     = '"TILDE"'
        "Mouse4"    = '"MOUSE 4"'
        "Mouse5"    = '"MOUSE 5"'
        "Mouse6"    = '"MOUSE 6"'
        "Mouse7"    = '"MOUSE 7"'
        "Mouse8"    = '"MOUSE 8"'
    }
    Patch-IniEntries -Path $keysInt -SectionName "KeyNames" -Entries $keyNames
    Write-Host "  Updated System\keys.int" -ForegroundColor Green
}

# 4. Patch System\TrainingButtons.int (add missing KEY_Space fallback)
$trainingInt = Join-Path $systemDir "TrainingButtons.int"
if (Test-Path $trainingInt) {
    Backup-Once -SourceFile $trainingInt -BackupFile (Join-Path $backupRoot "System\TrainingButtons.int")
    $tbEntries = [ordered]@{
        "KEY_Space" = "`"'SPACE'`""
    }
    Patch-IniEntries -Path $trainingInt -SectionName "Training_PC" -Entries $tbEntries
    Write-Host "  Updated System\TrainingButtons.int" -ForegroundColor Green
}

# 5. Patch System\D0_0130_EAGLES.int (fix legacy %duck%/%jump%/%fire%/%use% hint tokens + show R/F for reload)
$eaglesInt = Join-Path $systemDir "D0_0130_EAGLES.int"
if (Test-Path $eaglesInt) {
    Backup-Once -SourceFile $eaglesInt -BackupFile (Join-Path $backupRoot "System\D0_0130_EAGLES.int")
    $eaglesRep = [ordered]@{
        'HINT_B="Press %duck% to crouch."'                           = 'HINT_B="Press %icon_crouch% to crouch."'
        'HINT_BB="Press %duck% again to stand."'                     = 'HINT_BB="Press %icon_crouch% again to stand."'
        'HINT_C="Press %jump% to jump."'                             = 'HINT_C="Press %icon_jump% to jump."'
        'HINT_D="Press %fire% to fire your weapon."'                 = 'HINT_D="Press %icon_fire% to fire your weapon."'
        'HINT_G="Press %use% to plant explosives on the Flakvierling."' = 'HINT_G="Press %icon_use% to plant explosives on the Flakvierling."'
        'HINT_H="Press %use% to plant explosives on the Flakvierling."' = 'HINT_H="Press %icon_use% to plant explosives on the Flakvierling."'
        'TRAINING_G="%action_reload% %icon_reload% to reload your weapon."' = 'TRAINING_G="%action_reload% ''R'' or %icon_reload% to reload your weapon."'
    }
    Patch-TextReplacements -Path $eaglesInt -Replacements $eaglesRep
    Write-Host "  Updated System\D0_0130_EAGLES.int" -ForegroundColor Green
}

# 6. Patch System\D1_0900_VIERVILLE.int (fix legacy %use% hint token)
$viervilleInt = Join-Path $systemDir "D1_0900_VIERVILLE.int"
if (Test-Path $viervilleInt) {
    Backup-Once -SourceFile $viervilleInt -BackupFile (Join-Path $backupRoot "System\D1_0900_VIERVILLE.int")
    $viervilleRep = [ordered]@{
        'HINT_6="You can mount the Stuart''s machine gun by pressing %use% at its rear."' = 'HINT_6="You can mount the Stuart''s machine gun by pressing %icon_use% at its rear."'
    }
    Patch-TextReplacements -Path $viervilleInt -Replacements $viervilleRep
    Write-Host "  Updated System\D1_0900_VIERVILLE.int" -ForegroundColor Green
}

Write-Host "`nDone! Modern controls & tutorial prompt fixes installed." -ForegroundColor Green
Write-Host "Backups saved to: $backupRoot" -ForegroundColor DarkGray
Write-Host "Run Uninstall-ModernControls.bat anytime to revert." -ForegroundColor DarkGray
