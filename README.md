# Brothers in Arms: Road to Hill 30 — Luma HDR + FSR 4 / DLSS / XeSS / SMAA Mod

A custom **[Luma-Framework](https://github.com/Filoppi/Luma-Framework)** ReShade Add-on (32-bit) for **Brothers in Arms: Road to Hill 30** (2005, Unreal Engine 2, Direct3D 9), running through **dgVoodoo2** (`D3D9 → D3D11`).

### Features
- **Native 16-bit scRGB HDR Output (`R16G16B16A16_FLOAT`)**:
  - Upgrades the DXGI swapchain to scRGB HDR and applies smooth `PumboAutoHDR` highlight expansion, soft peak rolloff, and live Exposure / Contrast / Saturation sliders directly in `Luma_DisplayComposition.hlsl`.
  - Intentionally keeps internal D3D9 render targets as `R8G8B8A8_UNORM` so the game's 120+ `ps_1_1` shaders and `MAD oFog` vertex fog retain authentic D3D9 `[0, 1]` clamping (preventing black fog, alpha inversion, and dark-night shadow crush).
- **AMD FSR 4, AMD FSR 3.1, Intel XeSS, and NVIDIA DLSS (Native AA / Super Resolution)**:
  - Runs 64-bit upscalers in a 32-bit 2005 game via Luma's 64-bit **SR Bridge** (`Luma-Upscaler.exe`).
  - Automatically patches dgVoodoo2-translated DXBC vertex & pixel shaders on the fly to inject **sub-pixel Halton projection jitter**, **per-vertex motion vectors** (tracking previous-frame `vc4` constant buffers per draw, including skinned soldiers and vehicles), **FSR reactive/transparency masks**, and upgrades hardware `D24S8`/`D32F` depth buffers to typeless SRVs.
- **Depth-Predicated SMAA Ultra + AMD FidelityFX RCAS**:
  - Automatic fallback whenever Super Resolution is disabled or initializing, using hardware depth plane-deviation edge predication plus optional RCAS sharpening.
- **Luma Multi-Scale Pyramidal HDR Bloom**:
  - Soft, energy-preserving multi-octave bloom blended in linear light before HUD rendering.
- **Guaranteed 16× Anisotropic Filtering**:
  - Enforced across `dgVoodoo.conf` (with point-sampled UI preserved), Luma's sampler upgrade (`samplers_upgrade_mode = 4`) + automatic SR mip LOD bias, and engine INI settings.
- **Native 1:1 Windows Raw Mouse Input (`WM_INPUT`)**:
  - Wraps `WinDrv!UWindowsViewport::Mouse` (`IDirectInputDevice8W`) with a zero-overhead `WM_INPUT` HID mouse proxy running on a dedicated message-only thread, feeding coalesced, unaccelerated 1:1 hardware counts directly to the engine while preserving mouse buttons, scroll wheel, Alt-Tab behavior, and ReShade overlay input blocking.
  - Includes live **Enable Native 1:1 Raw Input** toggle and **Raw Input Sensitivity Scale** multiplier in the Luma overlay (`Home` → Add-ons → Luma).
- **Modern Display & Engine Fixes**:
  - Borderless flip-model presentation (`flip_discard`) for HDR, VRR/FreeSync, instant Alt-Tab, and Lossless Scaling compatibility.
  - High-framerate optimization (`ReduceMouseLag=False` + `UseTripleBuffering=True` + zero-copy scene linearization + tracked RTV/DSV hooks): lifts 1440p gameplay from ~106–114 FPS to **340–465 FPS** with live FSR 4.1.2 + RCAS + Bloom + scRGB HDR.
  - Step-by-step 4GB Large Address Aware (LAA) patch and 16:9 Hor+ FOV / high-refresh-rate INI guide.

---

## Visual Comparisons & HDR Verification

All screenshots below were captured live in-game on **Mission 3 (`D0_1015_XYZ`)** at **2560×1440** (AMD Radeon RX 9070 XT, FSR 4.1.2 via Luma SR Bridge, `RCASSharpness=0.25`, `GamePaperWhiteNits=203`, `PeakWhiteNits=1150`, `HDRBoost=0.75`).

### scRGB HDR Analysis (Lilium HDR Analysis)
Live 16-bit FP16 scRGB output measured with [Lilium's HDR Analysis](https://github.com/EndlesslyFlowering/ReShade_HDR_shaders): smooth `PumboAutoHDR` highlight expansion above 203-nit paper white up to **800.6 nits** on sunlit Normandy sky highlights, natural **61.6-nit** scene average, clean shadow floor (**2.25 nits**), and **0.000% invalid gamut**.

![scRGB HDR Analysis](docs/screenshots/hdr-analysis-scrgb.jpg)

### Anti-Aliasing Comparison: No AA vs. SMAA Ultra vs. FSR 4 Native AA (3× Zoom)
Pixel-matched 3× nearest-neighbor crops from identical camera frames comparing vanilla un-antialiased 1440p (`sr_ran=0, SMAA=0`), depth-predicated **SMAA Ultra + RCAS** (`sr_ran=0, SMAA=1`), and **FSR 4 Native AA + RCAS** (`sr_ran=1`, sub-pixel Halton jitter + per-vertex motion vectors + reactive masks). Notice how FSR 4 eliminates stair-stepping on diagonal geometry (M1 Garand barrel, radio whip antenna) and temporally resolves 1-bit alpha-tested foliage and grass blades far beyond single-frame post-process SMAA.

![Anti-Aliasing Comparison: No AA vs SMAA Ultra vs FSR 4 Native AA](docs/screenshots/aa-comparison-fsr4.png)

---

## What Is Included (and What Is Not)

To respect upstream licenses and avoid redistributing proprietary or game files we did not create:

- **Included in this repository / release:**
  - `dist/Luma-Brothers in Arms.addon` — Our compiled 32-bit Luma addon (`Publishing-Release`)
  - `Luma-Upscaler.exe` *(in the [GitHub Release zip](https://github.com/Steinheausser/brothers-in-arms-luma-mod/releases/latest))* — 64-bit SR Bridge helper built from `Filoppi/Luma-Framework`
  - `src/` — Full C++ source (`main.cpp`, `raw_input_mouse.h`) and Visual Studio 2026 project (`Brothers in Arms.vcxproj`)
  - `shaders/` — Our custom Brothers in Arms HLSL shaders + modified `Luma_DisplayComposition.hlsl`
  - `config/` — Pre-tuned `dgVoodoo.conf`, `ReShade.ini`, and convenience `.bat` launcher
  - `optional/modern-controls/` *(also available as a separate **[`BiA-Modern-Controls-v1.0.zip`](https://github.com/Steinheausser/brothers-in-arms-luma-mod/releases/latest)** download)* — Optional modern FPS & Tactical RTS controls + tutorial prompt fix patcher (patches your local INI/`.int` files in-place with automatic backups; no original game files redistributed)
- **NOT redistributed (you download these from their official sources in the steps below):**
  - **dgVoodoo2** (`d3d9.dll`)
  - **ReShade 6.x with Full Add-on Support** (`dxgi.dll`)
  - **Luma-Framework shared shaders & `d3dcompiler_47_x32.dll`** (`Luma/Global/*`, `Luma/Includes/*`)
  - **Vendor Super Resolution DLLs** (`amd_fidelityfx_loader_dx12.dll`, `amd_fidelityfx_upscaler_dx12.dll`, `libxess.dll`, `nvngx_dlss.dll`)
  - **Original game files** (`bia.exe`, `bia.ini`, `User.ini`)

---

## Step-by-Step Installation Guide

All mod files go inside your game's **`System`** folder (the folder containing `bia.exe`, e.g. `D:\Games\Brothers In Arms\System\`).

### Step 1: Install dgVoodoo2 (DirectX 9 → DirectX 11 Wrapper)
1. Download **dgVoodoo2 v2.87.x** from the official site: **[https://dege.freeweb.hu/dgVoodoo2/](https://dege.freeweb.hu/dgVoodoo2/)**.
2. Open the archive, navigate to `MS\x86\`, and copy **`D3D9.dll`** (rename to `d3d9.dll` if needed) into `Brothers In Arms\System\`.
3. Copy **`config/dgVoodoo.conf`** from this repo into `Brothers In Arms\System\`.
   - *(Tip: Edit `ExtraEnumeratedResolutions` in `dgVoodoo.conf` if your monitor is not 2560×1440@180Hz.)*

### Step 2: Install ReShade (32-bit, Full Add-on Support)
1. Download **ReShade 6.x with full add-on support** from **[https://reshade.me](https://reshade.me)** *(click the **"Download ReShade with full add-on support"** button — standard ReShade will not load `.addon` files)*.
2. Run the installer, browse to **`Brothers In Arms\System\bia.exe`**, and select **DirectX 10/11/12** *(NOT DirectX 9 — dgVoodoo2 translates the game to D3D11, so ReShade must install as `dxgi.dll`)*.
3. Copy **`config/ReShade.ini`** from this repo into `Brothers In Arms\System\` (adjust `PeakWhiteNits` to match your HDR monitor's peak brightness).

### Step 3: Install Luma Shared Shaders & This Mod
1. Download **`Luma-Brothers-in-Arms-v2.2.0.zip`** from **[Releases](https://github.com/Steinheausser/brothers-in-arms-luma-mod/releases/latest)** (or grab the files from this repo).
2. Download the shared Luma shader libraries (`Shaders/Global/*` and `Shaders/Includes/*`) and `d3dcompiler_47_x32.dll` from **[Filoppi/Luma-Framework](https://github.com/Filoppi/Luma-Framework)** (any recent x32 Luma release zip also contains `Luma/Global/`, `Luma/Includes/`, and `Luma/d3dcompiler_47_x32.dll`).
3. Place the shared `Luma/` folder into `Brothers In Arms\System\Luma\`.
4. Extract this mod's files into `Brothers In Arms\System\`, **allowing our `Luma/Global/Luma_DisplayComposition.hlsl` to overwrite** the stock copy:
   - `Luma-Brothers in Arms.addon` → `System\`
   - `Luma-Upscaler.exe` → `System\`
   - `shaders/Brothers in Arms/*` → `System\Luma\Brothers in Arms\`
   - `shaders/Global/Luma_DisplayComposition.hlsl` → `System\Luma\Global\Luma_DisplayComposition.hlsl`

### Step 4: Add Upscaler DLLs (for FSR 4 / FSR 3.1 / XeSS / DLSS)
Place the **64-bit (`x64`)** upscaler DLLs for your GPU directly into `Brothers In Arms\System\` next to `Luma-Upscaler.exe` *(these are also bundled with official `Filoppi/Luma-Framework` SR-Bridge releases)*:
- **AMD GPUs (FSR 4 on RDNA 4 / FSR 3.1 on all GPUs):**
  - `amd_fidelityfx_loader_dx12.dll` and `amd_fidelityfx_upscaler_dx12.dll` from the **[AMD FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK)**.
- **NVIDIA RTX GPUs (DLSS / DLAA):**
  - `nvngx_dlss.dll` from the **[NVIDIA DLSS SDK](https://github.com/NVIDIA/DLSS)** (or DLSS Swapper).
- **Intel / Cross-Vendor (XeSS):**
  - `libxess.dll` from the **[Intel XeSS SDK](https://github.com/intel/xess)**.

*(Note: If you skip Step 4 or set Super Resolution to `None`, the mod still gives you full scRGB HDR, 16× AF, Luma Bloom, and depth-predicated **SMAA Ultra + RCAS**.)*

### Step 5: Recommended Game Engine Tweaks (4GB LAA Patch + Widescreen FOV + INI)
1. **4GB Large Address Aware (LAA) Patch (Highly Recommended):**
   - Back up `System\bia.exe`, then apply the standard **[NTCore 4GB Patch](https://ntcore.com/4gb-patch/)** to `bia.exe`. This raises the 32-bit process's virtual address space from 2 GB to 4 GB and prevents out-of-memory crashes with ReShade + Luma + FP16 buffers.
2. **Engine INI Upgrades:**
   Update **`System\bia.ini`** AND your active profile's **`%APPDATA%\Gearbox Software\Brothers In Arms\<ProfileName>\bia.ini`**:
   ```ini
   [Engine.GameEngine]
   CacheSizeMegs=256

   [WinDrv.WindowsClient]
   FullscreenViewportX=2560
   FullscreenViewportY=1440
   MinDesiredFrameRate=10.000000
   TextureDetailInterface=UltraHigh
   TextureDetailTerrain=UltraHigh
   TextureDetailWeaponSkin=UltraHigh
   TextureDetailPlayerSkin=UltraHigh
   TextureDetailWorld=UltraHigh
   TextureDetailRenderMap=UltraHigh
   TextureDetailLightmap=UltraHigh

   [D3DDrv.D3DRenderDevice]
   UsePrecaching=True
   UseMipmapping=True
   UseTrilinear=True
   ReduceMouseLag=False
   UseTripleBuffering=True
   DesiredRefreshRate=180
   UseVSync=0
   LevelOfAnisotropy=16
   DefaultTexMipBias=0.0
   UseCubeMapRenderTarget=True
   CubeMapRenderTargetSize=512
   UseLowerDetailTextures=False

   [gbxBase.ImpactManager]
   MaxBulletDecals=512

   [Engine.TerrainInfo]
   DecoDrawDistanceScale=3.000000

   [GUI.GUIController]
   MenuMouseAccel=0.000000
   ```
   > **Important:**
   > - Set **`ReduceMouseLag=False`** and **`UseTripleBuffering=True`**. In Unreal Engine 2's `D3DDrv.dll`, `ReduceMouseLag=True` calls `GetBackBuffer()` → `LockRect(1×1, READONLY)` → `UnlockRect()` every single frame inside `Present()`, forcing a full CPU↔GPU pipeline stall and VRAM readback through dgVoodoo2 (~6.5 ms wasted per frame, capping performance around ~106–115 FPS). Disabling it unlocks **340–475+ FPS** with zero visual compromise.
   > - Keep **`MinDesiredFrameRate=10.000000`** (the default). Raising it to 60 causes Unreal Engine 2 to dynamically pull distance fog and draw distance closer during brief frame-time spikes.

3. **16:9 Hor+ Widescreen FOV & 1:1 Mouse Smoothing/Acceleration Fix:**
   Update **`System\User.ini`**, **`System\DefUser.ini`**, AND **`%APPDATA%\Gearbox Software\Brothers In Arms\<ProfileName>\User.ini`**:
   ```ini
   [Engine.PlayerInput]
   MouseSmoothingMode=0
   MouseSmoothingStrength=0.000000
   MouseAccelThreshold=0.000000

   [Engine.PlayerController]
   DefaultFOV=81.000000
   DesiredFOV=81.000000
   iAFiltering=16
   bUseVSync=false
   bUseCube=True
   fGrassDetail=2.000000
   bFullTimeHDR=true
   bUseLowDetailTextures=false
   ```
   *(Use `75` for 16:10, `81` for 16:9, or `98` for 21:9 ultrawide.)*

---

## Optional Download: Modern FPS & Tactical RTS Controls (+ Tutorial Prompt Fixes)

If you want modern PC shooter & squad-command controls instead of the 2005 defaults (`E` / `Middle Mouse` to aim, `Right Mouse` to command, `Tab` to switch weapons, `V` for Situational Awareness), a **separate optional download** is available on the **[Releases](https://github.com/Steinheausser/brothers-in-arms-luma-mod/releases/latest)** page (**`BiA-Modern-Controls-v1.0.zip`**) and in [`optional/modern-controls/`](optional/modern-controls/).

### Key Changes
| Action | Modern Bind(s) | Replaces (2005 Default) |
|---|---|---|
| **Aim Down Sights / SA Zoom** | **`Right Mouse`** | `E` / `Middle Mouse` |
| **Squad / Tank Command Ring** | **Hold `E`** (or **`Mouse 4`**) — *+ `Left Mouse` to Assault, `Space` to Cancel* | `Right Mouse` |
| **Situational Awareness (RTS View)** | **`Tab`** *(Scroll Wheel or `Left`/`Right` cycles markers)* | `V` |
| **Switch Weapon** | **`Q`** / **`Mouse Wheel Up & Down`** | `Tab` |
| **Melee Attack** | **`V`** / **`Mouse 5`** | `Q` |
| **Reload / Context Use** | **`R`** / **`F`** | `R` / `F` *(prompt now shows both)* |
| **Crouch (Toggle)** | **`Ctrl`** / **`C`** | `Ctrl` / `C` *(fixed `'CTRL'` display)* |
| **Select Fire / Assault Team** | **`1`** (Fire) / **`2`** (Assault) • **`Shift`** (Cycle / Hold Fall In) • **`Z`/`X`** (Fall In / Out) | `1` Assault / `2` Fire |

### Tutorial & Key-Name Fixes Included
- Updates `System\keys.int` (`Ctrl`, `Alt`, `Mouse4`–`Mouse8`, etc.) and `System\TrainingButtons.int` (`KEY_Space` fallback) so tutorials render clean uppercase labels.
- Fixes broken legacy Gearbox hint tokens (`%duck%`, `%jump%`, `%fire%`, `%use%`) in `D0_0130_EAGLES.int` and `D1_0900_VIERVILLE.int`, and updates the reload tutorial prompt to display both `'R'` and `'F'`.
- Secondary mouse binds (`Mouse4`, `Mouse5`, `MouseWheelUp/Down`) sit at higher virtual-key codes than the primary keyboard keys so every tutorial and Controls menu entry displays the clean primary key/mouse icon.

### How to Install (Separate Optional Package)
1. Download **`BiA-Modern-Controls-v1.0.zip`** from **[Releases](https://github.com/Steinheausser/brothers-in-arms-luma-mod/releases/latest)** and extract it anywhere.
2. Double-click **`Install-ModernControls.bat`** *(or run `.\Install-ModernControls.ps1 -GameSystemDir "D:\Games\Brothers In Arms\System"` in PowerShell)*.
   - Automatically backs up originals to `<GameRoot>\_backup_modern_controls\` before patching `System\DefUser.ini`, `System\User.ini`, all `%APPDATA%\Gearbox Software\Brothers In Arms\*\User.ini` profiles, and the four `.int` files — preserving your existing FOV, sensitivity, audio, and profile name.
3. To revert at any time, double-click **`Uninstall-ModernControls.bat`** *(or run `.\Install-ModernControls.ps1 -Uninstall`)*.
4. Prefer manual editing? See [`optional/modern-controls/README.md`](optional/modern-controls/README.md) and [`optional/modern-controls/modern-controls-keybinds.ini`](optional/modern-controls/modern-controls-keybinds.ini).

---

### Expected Folder Structure

```text
Brothers In Arms/
└── System/
    ├── bia.exe                                 (4GB LAA patched)
    ├── d3d9.dll                                (from dgVoodoo2 MS\x86\)
    ├── dgVoodoo.conf                           <-- from this mod
    ├── dxgi.dll                                (ReShade 6.x 32-bit, full add-on support)
    ├── ReShade.ini                             <-- from this mod
    ├── Luma-Brothers in Arms.addon             <-- from this mod
    ├── Luma-Upscaler.exe                       <-- from this mod's Release
    ├── amd_fidelityfx_loader_dx12.dll          (optional: AMD FSR 3.1 / FSR 4)
    ├── amd_fidelityfx_upscaler_dx12.dll        (optional: AMD FSR 3.1 / FSR 4)
    ├── libxess.dll                             (optional: Intel XeSS)
    ├── nvngx_dlss.dll                          (optional: NVIDIA DLSS / DLAA)
    └── Luma/
        ├── d3dcompiler_47_x32.dll              (from Luma-Framework)
        ├── Global/
        │   ├── Luma_DisplayComposition.hlsl    <-- overwritten by this mod
        │   └── ...                             (other Global shaders from Luma-Framework)
        ├── Includes/
        │   └── ...                             (from Luma-Framework)
        └── Brothers in Arms/                   <-- from this mod
            ├── Includes/
            │   ├── Common.hlsl
            │   └── GameCBuffers.hlsl
            ├── Luma_BiA_DepthEdges.hlsl
            ├── Luma_BiA_HDRGrade.hlsl
            ├── Luma_BiA_MotionVectorFill.hlsl
            ├── Luma_BiA_SMAALinearize.hlsl
            ├── Luma_Bloom_impl.hlsl
            └── Luma_SMAA_impl.hlsl
```

---

## In-Game Usage & Verification

1. Enable **Windows HDR** (`Win + Alt + B`).
2. Launch `bia.exe` (your existing Start Menu / Desktop shortcut works automatically).
3. Press **`Home`** → **Add-ons → Luma**:
   - **Display Mode:** Confirm it reads **`HDR`** and set **Peak White Nits** to match your display.
   - **Super Resolution:** Select **`Auto`** (picks **DLSS** on NVIDIA RTX, **FSR 4** on AMD RDNA 4, **XeSS** on Intel, or **FSR 3**), or switch manually between **`FSR 4`**, **`FSR 3`**, **`XeSS`**, **`DLSS`**, and **`None`** (instant fallback to depth-predicated **SMAA Ultra + RCAS**).
   - **HDR Grading & Bloom:** Tune `HDR Highlight Expansion`, `HDR Shoulder Curve`, `Exposure`, `Contrast`, `Saturation`, `Luma HDR Pyramidal Bloom`, and `RCAS Sharpness` live.
4. Check `System\Luma-Upscaler.log` and `System\ReShade.log` to confirm the active upscaler and `[BiA]` telemetry.

---

## Building from Source

Requires **Visual Studio 2026** (`v145` C++ build tools) and **Windows 11 SDK (`10.0.26100.0`)**:
1. Clone **[Filoppi/Luma-Framework](https://github.com/Filoppi/Luma-Framework)** with its `Source/External/reshade` submodule (plus `deps/imgui` and `deps/stb`).
2. Copy `src/main.cpp` and `src/Brothers in Arms.vcxproj` into `Luma-Framework/Source/Games/Brothers in Arms/`.
3. Copy `shaders/Brothers in Arms/` into `Luma-Framework/Shaders/Brothers in Arms/`.
4. Build `Brothers in Arms.vcxproj` with `Configuration=Publishing-Release`, `Platform=Win32` (and `Source/Tools/SR Bridge Helper/SR Bridge Helper.vcxproj` with `Configuration=Publishing-Release`, `Platform=x64` for `Luma-Upscaler.exe`).

---

## Attributions & Credits

This mod builds directly on the incredible work of the PC graphics modding community:

- **[Luma-Framework](https://github.com/Filoppi/Luma-Framework)** by **Filoppi (Pumbo)** and contributors — Core DX11 HDR framework, `PumboAutoHDR`, pyramidal HDR bloom, SMAA/RCAS integration, and the 32-bit↔64-bit **SR Bridge** (`Luma-Upscaler.exe`) and dgVoodoo2 DXBC `MotionVectorPatch` / `PatchedDraws` architecture (including work from the `Borderlands 2` / `Mass Effect` / `Medal of Honor: Airborne` / `Metal Gear Rising` Luma ports).
- **[ReShade](https://reshade.me)** by **crosire** and contributors — DirectX hooking & Add-on API (BSD-3-Clause).
- **[dgVoodoo2](https://dege.freeweb.hu/dgVoodoo2/)** by **Dege** — Direct3D 9 → Direct3D 11 translation layer.
- **[SMAA (Enhanced Subpixel Morphological Antialiasing)](https://github.com/iryoku/smaa)** by **Jorge Jimenez / Iryoku** — Morphological anti-aliasing shaders.
- **[AMD FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK)** — FSR 4, FSR 3.1, and RCAS sharpening.
- **[NVIDIA DLSS SDK](https://github.com/NVIDIA/DLSS)** — NVIDIA DLSS / DLAA super resolution.
- **[Intel XeSS SDK](https://github.com/intel/xess)** — Intel XeSS super resolution.
- **[Dear ImGui](https://github.com/ocornut/imgui)** by **Omar Cornut** — Overlay UI.
- **Gearbox Software** — Original developers of *Brothers in Arms: Road to Hill 30* (2005).
