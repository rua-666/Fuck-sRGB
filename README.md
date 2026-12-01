# Fuck sRGB

A Windows 11 tray utility that changes how supported SDR content is linearized when Windows HDR is active. It offers pure gamma 2.2 and 2.4 alongside the native behavior and a linear test mode.

## Why SDR shadows look gray in HDR mode

Windows HDR uses FP16 linear scRGB for desktop composition. An ordinary SDR surface submitted as full-range sRGB is decoded with the piecewise sRGB transfer function before blending. Windows also scales SDR content to the configured SDR reference white. After composition, the display pipeline converts the result to the output format, such as PQ over an HDR10 connection. [Microsoft's Advanced Color documentation](https://learn.microsoft.com/en-us/windows/win32/direct3darticles/high-dynamic-range)

For a viewer expecting a pure 2.2 or 2.4 response, the sRGB curve maps dark nonzero code values to more light. At 2% of the input code range, sRGB gives about 0.00155 of reference white and pure gamma 2.2 gives about 0.000183. This difference can make shadows look washed out even though both curves map code zero to black and code one to reference white. The DXGI label `RGB_FULL_G22_NONE_P709` is easy to misread. Microsoft specifies the piecewise sRGB curve for that color space. [DXGI color space definitions](https://learn.microsoft.com/en-us/windows/win32/api/dxgicommon/ne-dxgicommon-dxgi_color_space_type)

## Using the tray

Download the executable from GitHub Releases and run it. The program requests administrator access to inspect and patch the Desktop Window Manager (DWM). Right-click its tray icon to choose a mode. The menu also has a **Disable overlay planes** item and a **Start with Windows** item that registers a logon task.

| Mode | Behavior on supported paths |
| --- | --- |
| **Native** | Restores the original Windows and Edge behavior for each path. |
| **Gamma2.2** | Uses the pure power curve `x^2.2`. |
| **Gamma2.4** | Uses the pure power curve `x^2.4`. |
| **Linear** | Uses `x` directly. The conspicuous change in shadows makes it easy to identify content that goes through the patch. |
| **Exit** | Restores the original Windows behavior and closes the tray. |

The curve is only applied while at least one active display is in HDR mode. This allows mixed HDR and SDR desktop configurations, such as an HDR external monitor with an SDR laptop panel. The choice is stored per user, so it survives a restart; while every active display is in SDR the selection is kept but the native shaders stay in place, and it comes back when HDR returns. A mode change restarts DWM and can briefly blank the screen. Choosing **Native** or **Exit** restores the original shaders before the tray closes, and the tray skips that revert when Windows is shutting down.

Overlay planes stay in use unless **Disable overlay planes** is checked. Windows promotes eligible windows to hardware overlay planes to save power and memory bandwidth; a promoted window bypasses the patched shader, so with the item unchecked such a window keeps the native sRGB curve and flashes when focus moves between it and a composed window. The item is off by default, so the overlay planes, the lower power draw and that focus flash come together. Changing the item while a non-native mode is applied restarts DWM once, because DWM reads the setting when it starts. The choice is stored per user as `DisableOverlay`.

### Changes in 1.3.0

- **Window flashes on focus changes.** DWM promotes eligible windows to hardware overlay planes, which are scanned out directly and never run the patched composition shader. A promoted window kept the untouched sRGB curve while composed windows showed the selected gamma, so moving focus between them made a window flash brighter or darker. While a non-native mode is active the tray sets `HKLM\SOFTWARE\Microsoft\Windows\Dwm\OverlayTestMode` to `5`, which keeps every window on the composed path. Any previous value is backed up under `HKCU\Software\Fuck-sRGB` and put back as soon as the shaders return to native, including after a crash.
- **HDR changes are followed.** HDR state now comes from `DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2`, which distinguishes HDR from wide color gamut; the legacy query reports both as one flag and keeps saying "enabled" after HDR is switched off. The state only changes after the reading is stable across several polls, so a display renegotiation no longer makes the tray patch in a loop. Switching HDR off restores the native shaders and the overlay setting instead of leaving a power curve in the SDR pipeline.
- **Exiting restores native gamma.** **Exit** used to leave the patched shaders inside the running DWM until it restarted. The tray now reverts DWM first.

### Changes in 1.3.1

- **Switching HDR blanked the screen twice.** A mode change needs a DWM restart, so every HDR switch blanks the screen once for the display mode change and again when DWM restarts. The tray used to notice the change on its 2-second poll, so the desktop came back for up to two seconds before the second blank. A display-change notification now starts a 40 ms poll that confirms the new HDR state and restarts DWM at once, which puts the restart inside the blank the display switch already causes. On the test machine the display blank ended at 3.1 s and DWM came back at 3.8 s, instead of a separate blank arriving 2 s later. A restarted DWM needs about 0.8 s before it presents again, so the merged blank is longer than a plain HDR switch.
- **Start with Windows.** The menu registers the logon task `\Fuck-SRGB` with the highest privileges and an interactive token instead of a Run key, because the executable requires administrator rights and a Run entry would ask for consent at every logon. Starting the tray again after the executable moved updates the task path.

### Changes in 1.3.2

- **Overlay planes are the user's choice again.** 1.3.1 disabled them for as long as a non-native mode was live, which also gave up the power and latency advantage of hardware overlays, and on a laptop that cost is continuous. The behavior is now the menu item **Disable overlay planes**, unchecked by default; the tray only writes `OverlayTestMode` while the item is checked, and still backs up and restores any previous value. Toggling it while a mode is applied restarts DWM so the new setting takes effect.

### Changes in 1.3.3

- **Start with Windows failed silently from a labeled folder.** Windows applies the mandatory integrity label of the executable file when Task Scheduler starts a logon task, so a copy stored in a folder that carries a low label starts at low integrity even though the task asks for the highest privileges. Such a process cannot enable `SeDebugPrivilege` and never patches DWM, and `Shell_NotifyIcon` is refused so no tray icon appears; from the outside the login task simply does nothing. The tray now stops with an explanation when its own token is at low integrity, and turning **Start with Windows** on warns when the executable file carries a low label. Keep the executable in an ordinary folder such as `C:\Program Files\Fuck-sRGB`.

### Compatibility

| Component | Compatibility check |
| --- | --- |
| Windows 11 x64 DWM | Requires six verified SDR shaders. The scanner has been tested against `dwmcore.dll` **10.0.26100.7689**, **10.0.26100.9711** and **10.0.26100.9818**. |
| Microsoft Edge x64 | Requires an exact DLL SHA-256 match for **156.0.4314.50** or **156.0.4314.58**. |

The DWM check accepts relocated shaders whose contents match the six entries in the allow-list. Windows updates that replace a target shader can require a new signature. Edge compatibility applies to the additional browser patch.

## How it works

### Desktop Window Manager

The patch targets six allow-listed DXBC shaders for full-range BT.709/sRGB RGB input to scRGB, including the corresponding IA variants. The original shaders implement a piecewise curve with a linear toe and a 2.4-power branch. The patch changes the branch threshold, input offset, scale and exponent so positive SDR RGB values follow the selected power law. The shader's SDR white scaling remains in the path. BT.709 primaries and downstream composition, calibration and output conversion still have their original roles. Changing a per-channel transfer curve changes linear RGB values even with the same primaries.

At startup the program scans the read-only data section of the on-disk `dwmcore.dll`. It parses the DXBC library entries, matches the full SHA-256 of each target shader, and requires every target to appear exactly once. It then prepares the patch using the locations it found and recomputes the checksums for both the edited shaders and their enclosing libraries. When a mode changes, it checks the loaded libraries against this plan, restarts the current session's DWM, and briefly suspends the new instance while applying the verified edits to copy-on-write pages. It checks the resulting library hashes before resuming DWM. All writes target process memory.

### Microsoft Edge

Edge can linearize content in its own GPU process before handing a composed surface to DWM. For the two supported builds, the tray redirects verified Skia sRGB initialization sites to the selected transfer curve, updates the live canonical sRGB color-space object when present, and covers the sRGB branch of `SkColorSpace::MakeRGB`. The latter can be used with a separate gamut matrix, so changing the sRGB transfer function preserves the matrix used by that path. A browser-process edit selects an FP16/scRGB output path for the nominal SDR presentation cases it covers while Windows HDR is active. [Skia's color-space implementation](https://github.com/google/skia/blob/main/src/core/SkColorSpace.cpp)

The tray matches same-user browser and GPU processes, checks the exact build and expected instruction bytes, and verifies the writes. It can reapply the selected mode when an Edge GPU process is recreated. When HDR becomes inactive, the tray asks Edge to restore its native behavior. The program applies these changes in process memory while retaining the browser's hardware acceleration settings.

## Known limitations

- **Application-owned SDR linearization.** A player, image viewer, game, or color-managed renderer can decode SDR to linear light itself and submit an already-linear scRGB surface. It can also encode its result to PQ or combine SDR and HDR into a single surface. At that point DWM receives the submitted surface and its declared color space. Its pixels carry no reliable per-pixel record of the original SDR curve. For those paths, the change must happen in the application's own renderer or its settings before the content is combined. The Windows SDR brightness slider acts on reference-white scaling, a separate stage from the transfer curve. [Microsoft's guidance on matching SDR reference white](https://learn.microsoft.com/en-us/windows/win32/direct3darticles/high-dynamic-range#match-your-apps-reference-white-to-the-os-sdr-reference-white-level)
- **Exclusive fullscreen.** A game or application in true fullscreen exclusive mode can present frames directly to the display. If that presentation path bypasses the patched DWM conversion, the selected gamma mode may have no effect on the application. [Microsoft's guide to DXGI presentation modes](https://devblogs.microsoft.com/directx/dxgi-flip-model/)
- **Video and images depend on their rendering path.** A video codec or container tag alone is insufficient to predict whether a frame will follow the tray. In a controlled Edge test, limited-range BT.709 HEVC decoded through DXVA was reported as `GAMMA22`. A 32-step, losslessly encoded gray ramp gave a measured exponent of approximately **2.197** from the FP16 output, confirming that this path already uses pure gamma 2.2. The release preserves that behavior, including in **Linear** mode. Other videos, ICC-managed images, and surfaces submitted by an application may follow different paths. [Media Foundation transfer function definitions](https://learn.microsoft.com/en-us/windows/win32/api/mfobjects/ne-mfobjects-mfvideotransferfunction)
- **HDR validation has a defined scope.** The tested native scRGB and HDR10 color patches were bit-identical in FP16 desktop captures across the DWM curve changes. HDR-only Edge test pages were also bit-identical in the tested samples. Some mixed Edge pages that paired HDR video with SDR or wide-gamut images differed by up to three FP16 steps in the sampled HDR channels. The edits target SDR transfer branches. Changes in browser composition can still affect rounding.
- **Build and process lifetime.** An unsupported DLL build is skipped. If a page retains previously created color transforms, reload it after changing a mode. If DWM restarts independently, the tray notices the new compositor, reads its state and re-applies the stored mode; two consecutive failures stop the automatic retry and report the error instead of restarting DWM again.

## Building from source

Use an x64 MSVC developer command prompt with a recent Windows SDK. Run these commands from the directory containing `sdr-gamma-tray.cpp` and `sdr-gamma.rc`.

```bat
rc /nologo sdr-gamma.rc
cl /nologo /std:c++17 /W4 /O2 /utf-8 /EHsc /MT /Fe:Fuck-sRGB-1.3.3.exe sdr-gamma-tray.cpp sdr-gamma.res /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED /MANIFESTUAC:"level='requireAdministrator' uiAccess='false'" bcrypt.lib advapi32.lib user32.lib shell32.lib gdi32.lib taskschd.lib ole32.lib oleaut32.lib
```

The headers `tray-patch-plan.h` and `edge-gamma-plan.h` supply the DWM shader signatures and Edge patch data. The resource script embeds the icon, version metadata and upstream browser patch license notice.

## Acknowledgments

Thanks to [ledoge's `dwm_eotf`](https://github.com/ledoge/dwm_eotf) and [`dwm_eotf_rs`](https://github.com/SERGEYDJUM/dwm_eotf_rs) for the DWM shader-patching approach and the shader allow-list, and to [Browser Gamma Fix](https://github.com/mrsaliericz/browser-gamma-fix) for the foundation of the Edge runtime patch.

Developed by GPT.
