# ONE PIECE WORLD SEEKER: mod feasibility and architecture

> **Note:** this is the design analysis written **before** the implementation. It is kept as the reverse-engineering
> reference that the source code cites (sections such as 2(a) and 3.1). The shipped behaviour, the ini keys and the
> log lines are described in `docs/technical.md` and `dist/OPWSFix.ini`, not here. Parts that no longer match the code are
> marked **Historical** and left as they were written.

**Target:** OPWS.exe (x64, Steam build 4402468, SHA-256 efbe294b...cc90, PE timestamp 2019-11-18)

**Historical status:** this was the original analysis, written before any code. Version 0.1 implemented Phases 0 to 2
(F1, an own limiter in place of F3/F4, DPI awareness and a generic R3). Version 1.0.0 also ships the variable
timestep (the idea of F2, see 2(a)), the direct mouse camera, the joystick crash guard and the CRI audio frequency
pin. Upscaling (FSR and the other upscalers of sections 2(d), 2(e), 3.4, 5a to 5c) is not part of OPWSFix: it is
done by the separate OPWSUpscale mod. Version 1.1.0 adds the full-width HUD and menus (`WideUI`, the idea of A2 in
2(c) and 3.3, done differently) and the optional movie fill (`MovieFill`).

The authoritative source for the ini keys and the dependencies is `docs/technical.md` and `dist/OPWSFix.ini`. The
current keys include `MonitorAspect`/`AspectFrom` and `PreciseLimiter`/`SpinMicroseconds`, and there are no external
libraries.

Section 4 below describes the original plan (safetyhook, `CustomAspect` and others), not the current code.

Two findings made after the analysis:
- The main cause of the "1080p limit" was Windows DPI virtualization. The exe has no DPI manifest, and the display
  scale in use was 125%.
- The FPS cap also becomes the target of the dynamic resolution.

**Evidence legend used in this document:**
- **[OBS]**: observed in the binary.
- **[VER]**: confirmed by an independent verification.
- **[COR]**: confirmed, with a correction by the independent verification.
- **[INF]**: inference.
- **[NV]**: not independently verified.

**Address conversion** (checked against the section headers):

| Section | File offset |
|---|---|
| `.text` | VA - 0x140000C00 |
| `.rdata` | VA - 0x140000E00 |
| `.data` | VA - 0x140001600 |

---

## 1. Engine identification

**Conclusion: the engine is Ganbarion's own. It is not Unreal Engine 4.** High confidence.

| Evidence | Type |
|---|---|
| RTTI shows the namespaces `jet::` (gfx/core), `vw::` (EngineProxy, MainRenderingTask) and `app::` (Engine, EngineScheme, actor). No `UObject`/`FName`/`UE4` symbols. | [OBS] |
| Middleware: CRIWARE (CPK, ADX2, Sofdec2/Mana with its own `CriManaSystemTimer`), AngelScript for game logic and UI, libcurl/OpenSSL. | [OBS] |
| Direct3D 11 with feature level 11_0 only. Legacy swapchain (`IDXGIFactory::CreateSwapChain`), SwapEffect DISCARD, 2 buffers, R8G8B8A8_UNORM, refresh fixed at 60/1. | [VER] |
| Shaders are precompiled DXBC in `gfxShaders.jarc`, compressed inside the CPK. `d3dcompiler_47` is only used for `D3DReflect`. | [OBS] |
| The save path imitates the UE layout (`Saved/SaveGames`). This is cosmetic and probably explains the "UE4" rumours. | [OBS] |
| The TAA uses the UE4 TAA weight formula: `exp(-2.29*d^2)`. Ganbarion took inspiration from UE4, but the code is their own. | [OBS]/[INF] |
| There is no upscaler string at all (nvngx, ffx, FSR, XeSS, DLSS). No HDR10, NVAPI or AGS. | [VER] |
| There is no public OPWS mod (FPS, ultrawide or FOV) on Lyall's GitHub, Flawless Widescreen, Nexus or Steam. The only modding tool is CPKLoader (CPK repacking). | [OBS], web source |

**Key global pointers:**

| Global | Contents |
|---|---|
| `*(0x14077B140)` | `app::Engine` instance |
| `*(0x14077C738)` | settings struct (0x80 bytes) |
| `0x14077D048` | `ID3D11Device` |
| `0x14077D058` | immediate context |
| `0x14077D050` | swapchain |
| `0x14077D074` / `0x14077D080` | render area width/height |

---

## 2. Feasibility per goal

### (a) More than 60 FPS: **Feasible with caveats**

**How the engine works today** [VER]:

1. At startup, `app::Engine` slot 10 (`0x14051D330`) calls the settings function `0x140369060`. It returns `60.0f`
   when `FrameRate==1` and `30.0f` otherwise.
2. The value is written once to `Engine+0x24` (limiter target), `Engine+0x20` (fps) and `Engine+0x28` (`1/fps`).
3. `Engine+0x28` is used as a **fixed dt** in every update phase. The engine never measures the real frame time.
   Scripts receive `get_delta_update_frames() = dt*60`.
4. The limiter (`0x14051BD00`, vtable slot 28) loops `Sleep(1)` on QPC, aims at `1e6/fps` us and carries up to 4 ms of
   lateness into the next frame.
5. Present uses `SyncInterval = (VSYNC != 0) ? 1 : 0` and `Flags = 0`. VSYNC=2 does not give interval 2.

**Consequences:**
- Game speed is `real_fps / target_fps` [INF, high confidence]. A Steam Deck review confirms this in the field: below
  60 FPS the game runs in slow motion.
- Since 30 and 60 FPS already exist and the native timers sampled accumulate dt, a target of 120/144/165 is
  technically consistent [OBS, sample of 35 xrefs, medium confidence].

**Minimal patch:** replace the `60.0f` returned by the getter (F1). A single point feeds the limiter, dt, the dynamic
resolution target and the "fps*2" subsystem.

**Robust patch:** a mid-hook at `0x14051EE1F` (F2) that writes the measured and clamped dt to `Engine+0x28`. This
removes the slow motion when FPS drops and allows an uncapped or VRR mode.
*Historical:* the shipped variable timestep does not use this mid-hook. The mod's own limiter writes the measured
step to `Engine+0x28` (see `docs/technical.md`). There is no uncapped mode.

**Risks:**
- Without a variable dt, any drop below the target slows the game down. VSync on with a target above the refresh rate
  makes the game **permanently** slow.
- AngelScript scripts have never received `get_delta_update_frames() < 1.0`. Exact frame comparisons in the scripts
  inside the CPK could not be audited.
- There is an unidentified subsystem created with rate `fps*2` (`0x140334634`) [INF, low confidence].
  *Historical:* later identified as the CRI ADX2 audio server frequency (fps getter * 2.0). The mod pins it to 120 Hz.
- The "== 60.0" heuristic at `0x14051D830` (renders the scene at half rate for 300 frames after a hitch) no longer
  fires with a custom target. It should not cause a crash [VER].
- The dynamic resolution starts targeting `(int)fps`. **Keep it off.**
  *Historical:* the shipped ini documents this side effect instead of requiring dynamic resolution off.
- An FPS change only takes effect after restarting the game.

### (b) Resolutions above 1080p / 3440x1440: **Feasible** (high confidence)

**The renderer accepts any size** [VER]. The limit comes from a filter in the settings layer:

- `FUN_14036DDF0` builds the resolution list accepting only three aspect ratios: 16:9, 16:10 and 4:3. The doubles are
  at `0x140725E30` and are converted to integers at `0x14077C740` at startup.
- Every resolution is limited to the monitor size.
- `FUN_14036E440` "snaps" the requested resolution to the closest list entry (width **and** height).
- `FUN_14036E390` downgrades exclusive fullscreen to borderless when the monitor is not 16:9, 16:10 or 4:3. That is
  the case of 3440x1440 (43:18).

**Correction to the original problem statement:** with an unsupported aspect the list falls back to 16:9 and goes up
to 2560x1440, so the game is **not** actually stuck at 1920x1080.

**Important note about the analysed setting.ini:** `Resolution=s125_01920_01080` means 125% scale. The game was
already rendering internally at 2400x1350 (supersampling). The scale only accepts 100/125/150/175/200 (>=1.0) [VER].

**Recommended path:**
- **R3** (replace the 4:3 double with 18/43): 3440x1440 becomes a native list entry, is detected as a supported
  aspect, and exclusive fullscreen works again.
- The verification corrected an earlier warning: the exact value 18/43 works. The first pass of the analysis warned
  against using exact 43/18, and that concern was wrong.
- Minimal alternative: **R1** (NOP the "snap"), Window=1 and `Resolution=s100_03440_01440` in the ini.

**Risks:**
- Real 4:3 monitors lose support.
- The label of index 2 in the menu may still say "4:3".
- The bloom effect is limited internally to a width of 1920 (quality, not correctness).
- The resolution is only applied at startup [INF, medium confidence].
- The swapchain declares refresh 60/1. In exclusive fullscreen above 60 Hz the mode should come from
  `FindClosestMatchingMode` [NV].

### (c) 21:9: FOV, HUD and FMV: **Feasible** (little work)

- **3D / FOV** [VER on the main path]:
  - The camera uses a vertical FOV (`cam+0xE4`) and aspect = render width/height (`cam+0xF4`). This gives
    **automatic Hor+** in gameplay and cutscenes (the script parameter is literally called `fovy`).
  - The alternative projection paths `FUN_1401B5460` and `FUN_140427E60` (ortho) were not verified [COR].
- **The only fixed 16:9 in 3D:** `FUN_14042F5A0` (world-to-screen used for particle and trail angles) multiplies by
  1.7777f.
  - 8-byte in-place fix: read the camera's real aspect through `[rcx+0xF4]` [VER].
- **HUD and menus** [OBS]: virtual 1920x1080 canvas. Above 16:9, `FUN_14034E7F0` scales by H/1080 and centres.
  Result: **centred 16:9 HUD (pillarbox), no distortion, no patch.**
  - A "full-width" HUD (A2) is only an experiment. The verification found no anchoring logic, so the result is
    unpredictable [COR].
  - *Historical:* the layouts do anchor their nodes to the edges or the centre of the parent (`set_reference`).
    Version 1.1.0 ships the full-width UI (`WideUI=1`, the default): the layer root is widened to W*1080/H units
    after `FUN_14034E7F0` returns, at its two call sites, instead of A2's patch inside it, and full-screen backgrounds
    are fitted separately. See the Wide UI section of `docs/technical.md`.
- **Second 2D path:** `vw::EngineProxy` slot 14 (`FUN_14051C570`) **expands** horizontally instead of pillarboxing
  [VER]. Elements of this layer may behave differently from the `ui::ext` HUD. Needs testing.
- **FMV:** drawn by `ui::ext::MovieControl` inside the canvas. The expectation is a centred pillarbox [INF].
  - *Historical:* confirmed in game: story and title videos are pillarboxed with black side bars. Version 1.1.0 adds
    `MovieFill=1`, which makes them fill the width (top and bottom cropped).
  - The colour of the side bars is unknown (black, or the 3D scene underneath).
  - The fade to black is a native fader (`CFadeOut` -> `FUN_14051D5D0`), not a 1920x1080 asset. Its coverage at 21:9
    is unknown [COR].
- **Present:** if the render size equals the backbuffer size (3440x1440 for both), there are no bars. If only the
  backbuffer is 21:9 and the render stays 16:9, `FUN_1404550B0` pillarboxes [VER].

### (d) FSR 3: **Feasible with caveats** (upscaling, high effort) and **Not feasible** in DX11 for native Frame Generation

*Historical:* upscaling is not part of OPWSFix. It was implemented later in the separate OPWSUpscale mod, which
replaces the game's TAA with the upscaler the user picks in OptiScaler (DLSS, FSR 3.1, FSR 4, XeSS and others).

**External fact** (AMD documentation, GPUOpen): FSR 3.1 and SDK 2.4 officially support **only DX12 and Vulkan**. In DX11
there is only:
- the community FSR 2.2 backend;
- the unofficial DX11 port of FSR 3.1.2 shipped with OptiScaler;
- D3D11on12 interop (about 10% cost according to OptiScaler).

OptiScaler **alone does not work** in OPWS: it only replaces DLSS/FSR/XeSS calls the game already makes, and OPWS makes
none.

**The good news:** the "pulse" renderer already has every input of a temporal upscaler [VER, except where noted]:
- **Real TAA:** AntiAliasing=2 corresponds to the global `0x140A68310 == 2`. Function `FUN_1401D0D70`, single call
  at `0x1401AFCEF`.
- **Jitter:** 8-phase Halton(2,3), applied to the projection. Current value at `0x140A685A8/AC`, previous at
  `0x140A685B0/B4`.
  - The web research said "jitter not observed". That claim was superseded by the render pipeline verification,
    which confirmed `FUN_1401CFE80`.
- **Motion vectors:** full-screen R16G16_FLOAT, ping-pong (`0x140A669C0 + 0x60*idx`). Written in the G-buffer; the
  sky gets camera reprojection [INF, medium confidence].
- **Depth:** D32S8 at `0x140A68FA0`. **An R32_FLOAT_X8X24 SRV already exists at +0x18** [COR]. Linear R16F at
  `0x140A667C0`. Reverse-Z likely, via `camera+0x110` [INF].
- **Input colour:** pre-tonemap HDR, after DOF and motion blur. The format is disputed: the first pass said
  RGBA16F; the verification says the default history is R11G11B10_FLOAT. **Confirm at runtime.**
- **Exposure:** 1x1 R32F texture of adapted luminance, or use FSR auto-exposure.
- **Internal scale:** the dynamic resolution is already a "viewport sub-rectangle" kind (like UE4's screen
  percentage). It is enough to pin `0x140A653A4` to the FSR ratio (U2). All render targets stay at output size.
- **UI:** drawn **after** the composite, straight into the backbuffer at native resolution. The HUD does not go
  through the upscaler [OBS].

**Critical unknowns:**
- MV encoding (UV or NDC, sign, whether jitter is included). Needs RenderDoc.
- Whether skinned objects have per-object motion vectors.
- No reactive mask (transparencies and particles do not write velocity).
- Tonemap, bloom and the final composite run in the scaled sub-rectangle. Forcing scale 1.0 after FSR has side
  effects [COR].

**Frame Generation:**
- FSR3-FG and OptiFG are DX12-only. The game's swapchain is DISCARD (blt).
- **No-code alternatives:** AMD AFMF 2 (DX11 on RX 6000+) and Lossless Scaling (LSFG).
- With a fixed dt, external FG does not change the game speed. That is a plus.

### (e) FSR 4: **Feasible with strong caveats / hardware dependent**

*Historical:* see the note in (d). FSR 4 (like the other upscalers) is done by OPWSUpscale through OptiScaler, not by
OPWSFix.

- It only exists for DX12 and Vulkan, with AMD-signed DLLs. Hardware (web sources, Dec 2026):
  - RDNA4: FP8.
  - RDNA3: INT8, through Adrenalin 26.6.2.
  - RDNA2 and some APUs: SDK 2.4 (Oct 2026), native DX12/Vulkan only.
- **NVIDIA and Intel: no FSR 4.**
- In OPWS the only path is DX12 interop, the same as OptiScaler's. OptiScaler states FSR 4 is "officially RDNA4/RDNA3
  dGPU". This requires the mod to expose an input that OptiScaler intercepts (for example a "fake" DLSS/NGX or FSR
  call) or to implement its own D3D11on12 interop.
- Prerequisite: the temporal integration of section (d) must work first.
- **The GPU model decides this item.**

---

## 3. Patch point tables (VA, offset, AOB)

The F1-F9 IDs below name patch points of this analysis. They have nothing to do with the keyboard keys F4 and F7
that the shipped mod uses as hotkeys.

### 3.1 FPS

| ID | Function | VA (match -> patch) | Offset | AOB | Change | Status |
|---|---|---|---|---|---|---|
| F1 | fps getter (60.0f) | 0x140369060 -> **0x140369071** | 0x368460 / 0x368471 | `8B 49 48 83 F9 01 74 09 F3 0F 10 05 ?? ?? ?? ?? C3 F3 0F 10 05 ?? ?? ?? ?? C3` | At match+0x11: `B8 <float LE> 66 0F 6E C0 C3` (uses 1 int3 byte). 120=`00 00 F0 42`, 144=`00 00 10 43`, 165=`00 00 25 43`. Do **not** change the shared constant 0x1405C4988 (~91 references). | [VER] |
| F2 | variable dt (frame start) | **0x14051EE1F** | 0x51E21F | `48 89 83 80 00 00 00 F3 0F 10 4B 28 48 8B CB E8` | Mid-hook: `dt = (rax - [rbx+0x80])*1e-6`, clamp to [1/360, 1/30], write to `[rbx+0x28]`. Read `+0x80` **before** the original instruction. rax = now in us; rdx free. | [VER] static |
| F3 | Disable the limiter | 0x14051BD00 -> **0x14051BD10** | 0x51B100 / 0x51B110 | `40 56 48 83 EC 20 80 B9 F9 00 00 00 00 48 8B F1 0F 85 ?? ?? ?? ?? F3 0F 10 05 ?? ?? ?? ?? F3 0F 5E 41 24` | `0F 85 B1 00 00 00` -> `E9 B2 00 00 00 90`. Runtime alternative: `Engine+0xF9 = 1`. **Only use together with F2.** | [VER] |
| F4 | Precise limiter | 0x14051BD66 -> **0x14051BD67** | 0x51B166 / 0x51B167 | `B9 01 00 00 00 E8 ?? ?? ?? ?? 48 8D 4C 24 30 E8 ?? ?? ?? ?? 48 8B C8 E8 ?? ?? ?? ?? 48 8B D8 48 8B F8 48 2B 9E 88 00 00 00` | `01` -> `00`: turns `Sleep(1)` into `SwitchToThread`, which keeps a core busy. Better: reimplement the limiter in the ASI as a hybrid (sleep until ~1.5 ms before the target, then spin). | [VER] |
| F5 | Force SyncInterval 0 | **0x1404567F7** | 0x455BF7 | `8B D6 89 05 ?? ?? ?? ?? 48 8B 01 FF 50 40` | `8B D6` -> `31 D2`. VSYNC=0 in the ini already has the same effect. | [VER] |
| F6 | FrameRate 0..9 in the ini | 0x14036935F -> **0x140369367** | 0x36875F / 0x368767 | `0F BE 00 83 E8 30 83 F8 01 77 03 89 43 48` | imm8 `01` -> `09` and map 2..9 to an fps table inside the F1 hook. The menu probably expects only 0/1. | [VER] |
| F7 | "== 60.0" heuristic (reference) | **0x14051D830** | 0x51CC30 | `F3 0F 10 41 24 0F 2E 05 ?? ?? ?? ?? 7A ?? 75` | None: with a custom cap the heuristic simply does not fire. | [VER] |
| F8 | `get_delta_update_frames` (log/clamp) | 0x14035EC80 | 0x35E080 | `48 8B 05 ?? ?? ?? ?? F3 0F 10 80 20 01 00 00 F3 0F 59 05 ?? ?? ?? ?? C3` | Diagnostics only. | [NV] |
| F9 | fps apply (vtable slot 10) | 0x14051D342 (called from the main loop at 0x14052A89A) | 0x51C742 | `48 8B 49 08 48 8B 01 FF 50 48 F3 0F 11 43 24 48 8B 4B 08 48 8B 01 FF 50 50 F3 0F 11 43 20` | Alternative to F1: write `Engine+0x20/+0x24/+0x28` at runtime. Does not update the dynamic resolution target. | behaviour [VER], AOB [NV] |

### 3.2 Resolution

| ID | Function | VA (match -> patch) | Offset | AOB | Change | Status |
|---|---|---|---|---|---|---|
| R3 (**main**) | 4:3 aspect -> 43:18 | 0x140725E30 -> **0x140725E40** (.data) | 0x724830 / 0x724840 | `00 00 00 00 00 00 E2 3F 00 00 00 00 00 00 E4 3F 00 00 00 00 00 00 E8 3F` | Replace `00 00 00 00 00 00 E8 3F` with `0A 4B 3C A0 6C CA DA 3F` (0.418605, i.e. exactly 18/43). From the ASI: write the double **and** the integer at 0x14077C748 (= `(int)(d*100000)`) before `FUN_140367DD0`. Generic version: `d = H/W` of the monitor. | [COR] |
| R1 | Remove the "snap" | 0x14036E54A -> **0x14036E551** | 0x36D94A / 0x36D951 | `48 8B 03 42 8B 0C 80 89 4B 40 48 83 C4 20 5B C3` | `89 4B 40` -> `90 90 90`. Keeps the width and height from the ini. | [VER] |
| R2 | Do not downgrade exclusive -> borderless | 0x14036E419 -> **0x14036E422** | 0x36D819 / 0x36D822 | `83 F8 02 75 0D 44 38 43 78 75 07 C7 43 44 01 00 00 00` | `75 07` -> `EB 07`. Combine with R3 or R4. | [VER] |
| R4 | Accept any DXGI mode (exclusive) | 0x14036DF6C -> **0x14036DF79** | 0x36D36C / 0x36D379 | `41 69 C0 A0 86 01 00 33 D2 F7 F1 3B C6 75 10` | `75 10` -> `90 90` | [VER] |
| R5 | List detour (DSR etc.) | **0x14036DDF0** | 0x36D1F0 | `40 55 56 57 41 54 41 55 41 56 41 57 48 83 EC 60` (16 bytes, unique) | Allocate with `FUN_140339170(0)->vtbl[0](count*4,0)`; pairs `{u16 w,u16 h}`; pointer at +0x00 and count at +0x08. No need to touch +0x74/+0x78. | [COR] |
| R6 | Flip model swapchain | 0x140455FB2 | 0x4553B2 | `89 75 A8 89 75 CC C7 45 D0 02 00 00 00 C7 45 C8 01 00 00 00` | 20 bytes: `C7 45 CC 04 00 00 00 C7 45 D0 02 00 00 00 C6 45 C8 01 90 90`. Prefer a `CreateSwapChain` hook (vtbl+0x50). | [VER] static |
| R7 | Render scale < 1 (letterbox style) | 0x140454F70 | 0x454370 | `F3 0F 5F 15 ?? ?? ?? ?? 80 0D ?? ?? ?? ?? 04 89 0D ?? ?? ?? ?? 89 15 ?? ?? ?? ?? F3 0F 11 15 ?? ?? ?? ?? C3` | Not recommended for FSR. Use U2. | [NV] |

### 3.3 Aspect and UI

| ID | Function | VA | Offset | AOB | Change | Status |
|---|---|---|---|---|---|---|
| A1 | Fixed 16:9 in the effects world-to-screen | match 0x14042F660 -> **0x14042F67B** | 0x42EA60 / 0x42EA7B | `83 C4 18 C3 F3 0F 10 0D ?? ?? ?? ?? F3 0F 5E CC 0F 28 C1 F3 0F 59 CD F3 0F 59 C6 F3 0F 59 0D ?? ?? ?? ?? 0F 57 05` | At match+0x1B: `F3 0F 59 0D 31 A5 1C 00` -> `F3 0F 59 89 F4 00 00 00` (`mulss xmm1,[rcx+0xF4]`) | [VER] (caveat: ortho camera) |
| A2 | Full-width HUD (experimental) | 0x14034E886 | 0x34DC86 | `F3 0F 10 05 ?? ?? ?? ?? F3 0F 11 45 28 C7 45 2C 00 00 87 44` | Width = W*1080/H. The effect on child elements is unpredictable. | [COR] experiment |
| A3 | Aspect source (Hor+ reference) | 0x14032AA70 | 0x329E70 | `48 89 5C 24 08 57 48 83 EC 30 0F 29 74 24 20 33 DB 0F 28 F1 48 8B F9 F3 0F 5E F2 39 59 2C 76 1F` | None | [COR] |
| A4 | UI canvas aspect test | **0x14034E82C** (not 0x14034E831) | 0x34DC2C | `F3 41 0F 5E C8 0F 2F 0D ?? ?? ?? ?? 72 62 41 0F 28 C0 F3 0F 5E 05` | None (reference) | [COR] |
| A5 | Fit/pillarbox at present | 0x1404552F2 | 0x4546F2 | `0F 28 C6 F3 0F 5C C5 0F 5A C8 0F 54 0D ?? ?? ?? ?? 66 0F 2F 0D ?? ?? ?? ?? 76 65 0F 2F F5 0F 28 E3 76 09` | None if render == backbuffer | [VER] |
| A6 | 1920 limit in the bloom | 0x1401AC696 and 0x1401ACFE0 | 0x1ABA96 / 0x1AC3E0 | `81 FB 80 07 00 00 76 26 ...` / `81 FD 80 07 00 00 76 26 ...` | Optional: raise the imm `0x780` (cmp and mov). Visual effect not tested. | limit [VER], patch [NV] |

### 3.4 Render pipeline / upscaler

*Historical:* the upscaler work moved to the separate OPWSUpscale mod. This table is kept as reverse-engineering
reference.

| ID | Function | VA | Offset | AOB | Use | Status |
|---|---|---|---|---|---|---|
| U1 | TAA call (gate) | gate 0x1401AFCA7; **CALL 0x1401AFCEF**; function 0x1401D0D70 | 0x1AF0A7 / 0x1AF0EF / 0x1D0170 | gate: `83 3D ?? ?? ?? ?? 02 75 ?? 0F B6 0D ?? ?? ?? ?? 8B C1 48 83 F0 01 48 8D 14 40 48 C1 E2 05 48 03 D6 48 8D 04 49 48 C1 E0 05`; function: `48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 48 89 4C 24 08 57 41 56 41 57 48 83 EC 40 0F B6 05 ?? ?? ?? ?? 4D 8B F9 34 01 4D 8B F0 0F B6 C8` | Replace with the FSR dispatch. R8 = colour; `[rsp+20]` = current velocity; output = `0x140A68318 + 0x60*byte[0x140A683D8]` (flip the index like the original). Reset at `0x140A685D0`. Make sure the half-width mode `0x140A65352 == 0` (gate at 0x1401AFCD3). | [COR] |
| U2 | Dynamic resolution controller | **0x1401AD410** | 0x1AC810 | `80 3D ?? ?? ?? ?? 00 75 ?? F3 0F 10 05 ?? ?? ?? ?? F3 0F 11 05 ?? ?? ?? ?? C3 8B 05 ?? ?? ?? ?? 0F 57 C0 F3 0F 10 0D ?? ?? ?? ??` | Pin `0x140A653A4` = FSR ratio. 11-byte patch: `C7 05 disp32 imm32; C3`. | [VER] |
| U3 | Tonemap / final composite | 0x1401DFC20 / 0x1401D0780 | 0x1DF020 / 0x1CFB80 | tonemap: `48 8B C4 4C 89 40 18 48 89 48 08 53 55 41 54 48 81 EC 80 00 00 00 48 89 70 20 4C 8D 25 ?? ?? ?? ?? C7 84 24 B0 00 00 00 00 00 00 00`; composite: `48 83 EC 38 F3 0F 10 05 ?? ?? ?? ?? F3 0F 10 0D ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 4C 8B 05 ?? ?? ?? ?? 0F 2F C1 41 0F 97 C1` | Scale 1.0 after FSR (`0x140A698A8`, `0x140A685DC/E0`). Bloom and sub-passes have caveats. | [VER] with caveats |
| U4 | Number of jitter phases | match 0x1401CFED6 -> imm8 at **0x1401CFEE6** | 0x1CF2D6 / 0x1CF2E6 | `8B 1D ?? ?? ?? ?? 0F 29 B4 24 B0 00 00 00 83 E3 07 0F 29 BC 24 A0 00 00 00` | `07` -> `0F` or `1F` (FSR Quality wants ~18 phases) | [VER] |
| U5 | Final blit (FSR1 EASU+RCAS) | 0x1401D0810 (AA=1: 0x1401D09F0) | 0x1CFC10 / 0x1CFDF0 | `48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 30 48 8B DA 45 0F B6 F1 48 8D 15 ?? ?? ?? ??` | Fast spatial upscale. The UI is not affected. | [VER] |
| U6 | RT (re)allocation | 0x1401ACE30 / 0x1401ACB10; UAV flag at 0x1401CFA38 | 0x1AC230 / 0x1ABF10 / 0x1CEE38 | `40 55 41 56 48 83 EC 48 39 0D ?? ?? ?? ?? 44 8B F2 8B E9 75 ?? 44 39 35 ?? ?? ?? ?? 0F 84 ?? ?? ?? ?? 48 89 5C 24 60 48 89 74 24 68` | Recreate the FSR context on resize. History with UAV: imm `02` -> `03`. | [VER] |
| U7 | Device and swapchain creation | 0x140455DE0 | 0x4551E0 | `40 55 56 57 48 8D AC 24 E0 FE FF FF 48 81 EC 20 02 00 00 48 C7 45 80 FE FF FF FF ...` | Prefer a proxy hook | [NV] |
| U8 / U9 | Motion blur / velocity producer | 0x1401DE4B0 / 0x1401DAB40 | 0x1DD8B0 / 0x1D9F40 | (see input data) | Turn MotionBlur off in FSR mode / observation hook | [NV] |

---

## 4. Recommended architecture

*Historical:* this is the original plan. The shipped mod uses no external libraries (it has its own pattern scanner,
ini parser, logger and patching code), and its ini keys differ from the ones in the table below. See `docs/technical.md`
and `dist/OPWSFix.ini` for the real keys.

**C++ ASI plugin** (layout similar to Lyall's OPPW4Fix): `OPWSFix.asi` + `OPWSFix.ini` + `OPWSFix.log`.

### Loader
- Ultimate ASI Loader x64 renamed to **`winmm.dll`** (alternative: `xinput9_1_0.dll`). Both are confirmed static
  imports.
- **`dinput8.dll` and `version.dll` do NOT work**: OPWS does not import them [VER], although other games often
  use these names.
- Leave `dxgi.dll` and `d3d11.dll` free for OptiScaler and ReShade.
- Do not use `steam_api64.dll` as a proxy name.

### Libraries
- safetyhook (inline and mid-hooks; allocates the trampoline within +/-2 GB and solves the rel32 problem the verification
  pointed out).
- Zydis.
- inipp.
- spdlog.
- MinHook or a vtable hook for Present/ResizeBuffers.
- FFX FSR 2.2 DX11 (community backend), or the 3.1 DX11 port.

### Safety
- At startup, check the version: exe hash or build 4402468.
- Every AOB must match **exactly once**. If it does not, log it and disable only that feature.
- All patches are reversible. Nothing is changed in the file on disk.
- No DRM/steam_api changes.

### Modules and what each hook does

| Module | Hooks / patches | INI |
|---|---|---|
| FrameRate | F1 (configurable value; 2..9 through the optional F6). F2 mid-hook with the measured dt. F3 when `Uncapped=1`. Own hybrid limiter replacing `Sleep(1)`. Optional: F5. | `TargetFPS=144`, `VariableTimestep=1`, `MinDt/MaxDt`, `Uncapped=0`, `PreciseLimiter=1` |
| Resolution | Generic R3 (aspect computed from the monitor or the INI, written to the double and the integer table). Optional: R1, R2, R4, R5 (custom list / DSR). | `CustomAspect=auto`, `ForceResolution=3440x1440`, `AllowExclusive=1` |
| Aspect | A1 always on. A2 behind an experimental flag. Optional: A6. Future: fill the side bars with black during FMV. | `FixEffectAspect=1`, `ExperimentalWideHUD=0`, `BloomWidthCap=1920` |
| Upscaler | U2 (fixed scale), U4 (phases), U1 (FSR dispatch), U3 (post at 1.0), U6 (recreation), Present/ResizeBuffers hook. | `Upscaler=off/fsr1/fsr2/fsr3/optiscaler`, `Quality=...`, `Sharpness=...` |
| Diagnostics | Overlay or log of dt, real fps, `get_delta_update_frames` (F8), scale, jitter indices. | `Verbose=0` |

### Coexistence with external tools
- **ReShade:** compatible. Avoid depth-based effects while FSR is active.
- **Special K:** conflicts on the swapchain hook and the limiter. Do not combine with F2/F3.
- **OptiScaler:** only makes sense as the FSR 3.1/4 "backend" through interop. In that case the mod has to emit an
  input that OptiScaler recognizes (NGX or FSR). This is still R&D.
- **AFMF 2 / Lossless Scaling:** work from the outside in borderless with VSync off. Do not combine AFMF with another
  FG.

---

## 5. Phased roadmap (MVP first)

*Historical:* the plan as written before the implementation. Phases 0 to 3 shipped in OPWSFix (phase 3 without F3
and without an uncapped mode). Phase 4 (A1) was not implemented. Phases 5a to 5c moved to OPWSUpscale.

### Phase 0: Infrastructure (1-2 days)
- ASI skeleton, AOB scanner, INI, log and version check. Backup of `setting.ini`.
- **Test:** the log shows the 20+ AOBs matching once each, and the game starts with no patch active.

### Phase 1 (MVP A): custom fixed FPS
- Items: F1 + precise limiter. VSYNC=0 and dynamic resolution OFF (`s` in the ini).
- **Tests:**
  - Time the same cutscene and a game timer (day/night cycle, skill cooldown) at 60 and at 144 FPS. The difference
    must be below 1%.
  - Check lip sync and audio in the in-engine cutscenes.
  - UI animation timing and menu tweens.
  - QTE and dodge windows in combat.
  - Jump and grapple (Gomu Gomu) physics and fall distance.
  - Climbing and swimming (stamina use per second).
  - Open and close the options menu to see whether `FrameRate` goes back to 0/1.
  - Frame time in RTSS/PresentMon: variance below 0.5 ms.

### Phase 2 (MVP B): 3440x1440 resolution
- Items: R3 (creates the menu entry). Fallback: R1 + ini `s100_03440_01440`. Optional: R2/R4 for exclusive.
- **Tests:**
  - The menu lists 3440x1440 and does not revert the choice.
  - The backbuffer is 3440x1440 (RenderDoc or overlay).
  - No black bars in 3D.
  - Mouse clicks hit the HUD (the mapping uses `0x14077DF10`).
  - Alt-tab and restart keep the setting.

### Phase 3: variable dt and uncapped mode
- Items: F2 (+ optional F3).
- **Tests:**
  - Force an FPS drop (s200 or another GPU load) and confirm that the timed speed does not change.
  - VRR at 100-165 Hz.
  - Loading spikes and alt-tab limited by `MaxDt`.
  - Repeat the combat and QTE test set.
  - Watch for jitter in physics, cloth and camera (the fps*2 subsystem is the biggest risk).

### Phase 4: 21:9 polish
- Items: A1. Check the side bars in FMV, fades, menus, loading screen, photo mode and world-to-HUD markers (the
  1920/1080 constants also appear in `FUN_1401B9AE1`, `FUN_1401DC9E0`, `FUN_14034D586`, not analysed yet).
  Optional: A6.
- **Tests:**
  - RenderDoc capture during an FMV (bar colour).
  - Orientation of trails and particles at 16:9 and at 21:9.
  - Minimap and objective icons aligned.

### Phase 5a: spatial upscaler (quick win)
- Items: U2 (fixed scale 0.67-0.77) + the game's TAA + U5 with FSR1 EASU+RCAS in place of the bilinear filter.
- **Tests:**
  - Compare sharpness with native.
  - Check the UV clamp (no blurred or repeated edges).
  - Check that the UI stays sharp.

### Phase 5b: temporal upscaler FSR 2.2 / 3.1 in DX11
1. Capture in RenderDoc to pin down the colour format, MV encoding and scale, reverse-Z and exposure.
2. U1 + U3 + U4 + U6. MotionBlur=0 in FSR mode.
- **Tests:**
  - Ghosting on particles and water.
  - Stability on camera cuts (reset).
  - Compare with the native TAA at 100%.
  - FPS gain in Quality and Balanced.

### Phase 5c: FSR 4 (R&D, GPU dependent)
- Items: bridge to OptiScaler (NGX/FSR input) or an own D3D11on12 interop.
- **Test:** RDNA3/RDNA4 only. Measure the interop cost (~10% expected).

### Frame Generation
- Out of native scope. Document the use of AFMF 2 / LSFG. R6 (flip model) only if needed for VRR or latency.

---

## 6. Open questions (at the time of the analysis; they needed the user or runtime tests)

1. ~~The GPU~~ **Answered:** the test system has an AMD Radeon RX 9070 XT (RDNA 4). FSR 4 is eligible by hardware; AFMF 2 is available for
   DX11.
2. **The monitor:** is it really 3440x1440? What refresh rate (144/165/175 Hz)? Does it have VRR? Is borderless
   (Window=1) or exclusive preferred?
3. Is dropping 4:3 support (an effect of R3) acceptable? The alternative is R5, which takes more work.
4. Which AngelScript scripts (inside the CPK) depend on `get_delta_update_frames()` or on integer frame counts?
   Extracting them with CPKLoader would help. Today this is in-game testing.
5. Identity of the subsystem created with rate fps*2 (`0x140334634`).
   *Historical:* answered later. It is the CRI ADX2 audio server frequency; the mod pins it to 120 Hz.
6. Motion vector encoding, per-object motion on skinned meshes and the real format of the TAA input colour (RGBA16F
   or R11G11B10). Needs RenderDoc.
7. Does the options menu rewrite `FrameRate` and `Resolution` when the values are outside the list? Does changing the
   resolution require a restart?
8. What shows in the side bars during FMVs and fades at 21:9? How does the `vw::EngineProxy` 2D layer behave (it
   expands instead of pillarboxing)?
9. The PCGamingWiki page could not be read (Cloudflare). Its "High frame rate" and "Ultra-widescreen" rows are worth
   checking by hand.
10. Windows 11 "Optimizations for windowed games" can promote the blt swapchain to flip in borderless and affect
    VRR/latency [INF]. Needs testing.

---

## 7. Executive summary

| Goal | Verdict | Effort |
|---|---|---|
| (a) More than 60 FPS | **Feasible with caveats**: the fixed cap is trivial (1 patch); the variable dt is needed for robustness | Low -> Medium |
| (b) 3440x1440 | **Feasible**: 1 data patch (R3) | Low |
| (c) 21:9 | **Feasible**: native Hor+, centred 16:9 HUD, 1 effects fix (A1). *Historical:* version 1.1.0 widens the HUD and menus (`WideUI`) | Low |
| (d) FSR 3 (upscaling) | **Feasible with caveats**: the pipeline has jitter, MVs and depth; there is no official DX11 backend | High |
| (d) FSR 3 (Frame Generation) | **Not feasible** natively in DX11; use AFMF/LSFG | - |
| (e) FSR 4 | **Feasible with strong caveats**: depends on an AMD GPU and on DX12 interop | Very high |

**Next step** (historical): implement Phases 0 and 1.

**Analysis files:** the working files of the analysis (a full `.text` disassembly, capstone helper scripts and the
independent verification scripts) are not part of the repository.
