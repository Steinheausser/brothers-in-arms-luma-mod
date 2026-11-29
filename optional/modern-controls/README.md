# Optional Add-on: Modern FPS & Tactical RTS Controls (+ Tutorial Prompt Fixes)

A standalone, optional control overhaul for **Brothers in Arms: Road to Hill 30** (2005) that replaces the dated 2005 bindings (`E` / `Middle Mouse` to aim, `Right Mouse` for squad command, `Tab` to switch weapons, `V` for Situational Awareness, `Q` for melee) with intuitive modern PC FPS + RTS controls — **while ensuring every in-game tutorial, hint, and Controls menu prompt displays the exact right key and icon.**

Works with or without the main Luma HDR + FSR 4 mod, preserves your existing profile name, FOV, mouse sensitivity, and audio settings, and does **not** redistribute any original Gearbox game files.

---

## Keybind Overview

### FPS Movement & Combat
| Action | Keybind(s) | Notes |
|---|---|---|
| Move | `W` / `A` / `S` / `D` | Standard |
| Jump / Continue / Cancel Command | `Space` | Advances training popups & cancels an active Command Ring |
| Crouch (Toggle) | `Ctrl` or `C` | Both keys work (`bUseCrouchToggle=True`) |
| Fire Weapon | `Left Mouse` | Also serves as the Assault/Charge chord while holding Command |
| **Aim Down Sights (Iron Sights)** | **`Right Mouse`** | Replaces `E` / `Middle Mouse`; also zooms Situational Awareness view |
| **Reload / Context Use** | **`R`** or **`F`** | Both trigger BiA's unified `AUse` (reload, plant TNT, mount tank MG, resupply ammo, pick up weapons) |
| **Throw Grenade** | **`G`** | Standard |
| **Melee Attack** | **`V`** or **`Mouse 5`** | Replaces `Q` |
| **Switch Weapon** | **`Q`** or **`Mouse Wheel Up/Down`** | Replaces `Tab`; `Middle Mouse` unbound to prevent accidental scroll-clicks |

### Squad / Tank RTS Commands (Real-Time)
| Action | Keybind(s) | Notes |
|---|---|---|
| **Command Ring (Move / Suppress)** | **Hold `E`** (or **`Mouse 4`**) | Aim with mouse and **release** to order Move or Suppressing Fire |
| **Assault / Charge Order** | **Hold `E` + `Left Mouse`** | Aim Command Ring at an enemy (red crosshair), then Left-Click |
| **Cancel Command Ring** | **`Space`** (while holding `E`) | Exits command mode without issuing an order |
| **Cycle Squad / Tank (Tap) • Fall In (Hold)** | **`Shift`** | BiA has no sprint key, making `Shift` ideal for squad switching & rally |
| **Direct-Select Fire / Assault Team** | **`1`** (Fire Team) / **`2`** (Assault Team) | Matches campaign introduction and Fix-then-Flank order |
| **Fall In / Fall Out** | **`Z`** / **`X`** | Follow Baker / hold position |

### Situational Awareness (Paused Overhead Tactical RTS View)
| Action | Keybind(s) | Notes |
|---|---|---|
| **Toggle Situational Awareness** | **`Tab`** | Replaces `V`; pauses combat for overhead tactical view |
| **Rotate / Tilt Tactical Camera** | `W` / `A` / `S` / `D` | Built-in SA camera orbit/tilt |
| **Look Around / Pan** | `Mouse` | Built-in SA camera pan |
| **Zoom / Unzoom Tactical Camera** | **`Right Mouse`** | Shared with `AZoom` |
| **Cycle Battlefield Markers** | **`Left` / `Right`** or **`Mouse Wheel Up/Down`** (or `F` / `G`) | Scroll smoothly through objectives, allies, and spotted enemies |
| **Focus Objective / Baker** | `Up` (`O`) / `Down` (`B`) | Quick camera jump |

---

## Tutorial & Prompt Fixes Included

Brothers in Arms dynamically populates tutorial prompts via `Engine.u` (`InitKeyBindings`, which scans virtual-key codes `0..255` and picks the **first** bound key for each action) and `gbxHUD.u` (`TranslateIconKeywords`):

1. **Clean Primary Keys Guaranteed:** All secondary binds (`Mouse 4`, `Mouse 5`, `Mouse Wheel Up/Down`) have higher virtual-key codes than the primary keyboard keys (`E`, `V`, `Q`, `Left`, `Right`), so every tutorial and the in-game Controls menu cleanly shows `[RMB icon]`, `'E'`, `'TAB'`, `'CTRL'`, `'F'`, `'SHIFT'`, `'Z'`, `'LEFT'`, and `'RIGHT'`.
2. **`System\keys.int`:** Adds missing uppercase display names (`Ctrl="CTRL"`, `Alt="ALT"`, `LShift`, `RShift`, `LControl`, `RControl`, `Backspace`, `Tilde`, `Mouse4`–`Mouse8`) so crouch prompts render `'CTRL'` instead of mixed-case `'Ctrl'`.
3. **`System\TrainingButtons.int`:** Adds the missing `KEY_Space="'SPACE'"` fallback entry under `[Training_PC]`.
4. **`System\D0_0130_EAGLES.int` & `System\D1_0900_VIERVILLE.int`:**
   - Fixes broken legacy Gearbox hint tokens (`%duck%`, `%jump%`, `%fire%`, `%use%` → `%icon_crouch%`, `%icon_jump%`, `%icon_fire%`, `%icon_use%`).
   - Updates `TRAINING_G` in Mission 1 (`D0_0130_EAGLES.int`) to `"%action_reload% 'R' or %icon_reload% to reload your weapon."` so players see **`"Press 'R' or 'F' to reload your weapon."`** (since the engine aliases `%icon_reload%` directly to `%icon_use%`).

---

## Installation Instructions

### Option A: Automatic Installer (Recommended)
1. Download **`BiA-Modern-Controls-v1.0.zip`** from **[Releases](https://github.com/Steinheausser/brothers-in-arms-luma-mod/releases/latest)** and extract it anywhere (e.g. a temporary folder or inside your `Brothers In Arms` folder).
2. Double-click **`Install-ModernControls.bat`** (or run `.\Install-ModernControls.ps1` in PowerShell).
   - If your game is in a custom location, either enter the folder path when prompted or pass it directly:
     ```powershell
     .\Install-ModernControls.ps1 -GameSystemDir "D:\Games\Brothers In Arms\System"
     ```
3. The script automatically:
   - Backs up your original files to `<GameRoot>\_backup_modern_controls\` (never overwriting an existing backup).
   - Patches `[Engine.Input]` in `System\DefUser.ini`, `System\User.ini`, and every existing profile under `%APPDATA%\Gearbox Software\Brothers In Arms\<Profile>\User.ini` without touching your FOV, sensitivity, or audio settings.
   - Applies the tutorial and key-name prompt fixes to `keys.int`, `TrainingButtons.int`, `D0_0130_EAGLES.int`, and `D1_0900_VIERVILLE.int` (preserving Windows-1252 encoding).

#### To Uninstall / Revert to Vanilla Controls
Double-click **`Uninstall-ModernControls.bat`** (or run `.\Install-ModernControls.ps1 -Uninstall`).

---

### Option B: Manual Installation
If you prefer to edit your files by hand without running any script:
1. Back up `System\DefUser.ini`, `System\User.ini`, `%APPDATA%\Gearbox Software\Brothers In Arms\<YourProfile>\User.ini`, `System\keys.int`, `System\TrainingButtons.int`, `System\D0_0130_EAGLES.int`, and `System\D1_0900_VIERVILLE.int`.
2. Copy the `[Engine.Input]`, `[KeyNames]`, and `[Training_PC]` lines from [`modern-controls-keybinds.ini`](modern-controls-keybinds.ini) into the corresponding files.
3. *(Optional)* In `System\D0_0130_EAGLES.int`, replace `%duck%` → `%icon_crouch%`, `%jump%` → `%icon_jump%`, `%fire%` → `%icon_fire%`, `%use%` → `%icon_use%`, and change `TRAINING_G` to:
   ```ini
   TRAINING_G="%action_reload% 'R' or %icon_reload% to reload your weapon."
   ```
   And in `System\D1_0900_VIERVILLE.int`, replace `%use%` → `%icon_use%` in `HINT_6`.
