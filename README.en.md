# BA Click FX

[中文](README.md) · [Documentation index](docs/README.md)

A KDE Plasma / KWin port of Blue Archive’s `FX_Touch`. Click to show a central disc, dissolving rings, and triangle particles. Hold a trigger button and move to draw a ribbon trail with particles along its path.

[Features](#features) · [Runtime requirements](#runtime-requirements) · [Install and enable](#install-and-enable) · [Configure](#configure)

![BA Click FX click and trail preview](preview/logo.gif)

## Features

- **Original particles and ribbon.** Uses the original particle textures and `Cylinder002` mesh with its UVs. The port follows the authored colors, brightness, sizes, rotation, lifetime, and UV animation of Ring, MeshTri, Ring3, Ring4, and TrailRenderer. [FX_Touch parity notes](docs/unity-parity.md)
- **Native GPU rendering.** C++ and OpenGL blend particles in a linear RGBA16F scene, reproduce Unity PPv2’s `MXFinalBloom`, and composite for SDR or HDR using KWin’s output color description.
- **Partial repaints and per-output buffers.** The renderer limits background import and compositing to affected regions and reuses buffers per display. On standard SDR outputs, Bloom processing can also be restricted to the affected region. [Rendering architecture](docs/architecture.md)
- **Configurable mouse triggers.** Select any combination of left, right, and middle buttons. Toggle click bursts and trails independently, or let the trail follow the pointer without holding a button.
- **Multi-monitor and HiDPI support.** Set a scale for each display. The effect samples the trail at presentation time on the display under the pointer. After crossing to another display, new trail segments and triangle particles use that display’s scale.
- **Live preview and diagnostics.** Preview changes in the settings page and inspect repaint outlines, per-stage CPU/GPU timings, or structured diagnostic reports.

## Runtime requirements

| Component | Requirement |
| --- | --- |
| Desktop | KDE Plasma 6 |
| KWin | 6.8 is the primary target, with compatibility for 6.6 and 6.7 |
| Graphics | KWin OpenGL compositing with shader and RGBA16F framebuffer support |

The native plugin is tied to the KWin version it was built against, and the factory IID includes the patch version. Use development packages that match your current session and rebuild the plugin after any KWin upgrade, including patch releases such as 6.8.1 → 6.8.2; otherwise KWin ignores the stale binary. CMake automatically refreshes the plugin metadata when the KWin development package version changes, without deleting the build directory.

## Install and enable

### Install build dependencies

Building from source requires a C++20 compiler, CMake 3.20+, ECM 6.22+, Qt 6.10+, KF6 6.22+, Gettext, OpenGL development files, and matching KWin development packages. Expand the command for your distribution.

<details>
<summary>Arch Linux</summary>

```bash
sudo pacman -S --needed base-devel cmake extra-cmake-modules kservice kwin libepoxy qt6-base \
  qt6-declarative vulkan-headers
```

</details>

<details>
<summary>Fedora</summary>

```bash
sudo dnf install -y cmake extra-cmake-modules gcc-c++ gettext kf6-kcmutils-devel kf6-ki18n-devel \
  kf6-kservice-devel kwin-devel libdrm-devel libepoxy-devel qt6-qtbase-devel qt6-qtdeclarative-devel \
  qt6-qttools-devel vulkan-headers
```

</details>

<details>
<summary>Kubuntu</summary>

```bash
sudo apt-get update
sudo apt-get install -y --no-install-recommends appstream ca-certificates cmake extra-cmake-modules \
  g++ gettext git kwin-dev libdrm-dev libepoxy-dev libkf6config-dev libkf6coreaddons-dev libkf6i18n-dev \
  libkf6kcmutils-dev libkf6service-dev libkf6windowsystem-dev ninja-build pkg-config qt6-base-dev \
  qt6-declarative-dev qt6-tools-dev libvulkan-dev
```

</details>

### Build and enable the effect

1. Run the installer from the source directory as your regular user. It requests administrator access during the system installation step.

   ```bash
   ./install-local.sh --system
   ```

2. Open **System Settings → Appearance & Style → Desktop Effects**, then find and enable **BA Click FX**. If it is missing after a first install or KWin upgrade, log out of Plasma and back in.

The installer also accepts `--user`, `--no-reload`, and `--help`. Set `JOBS=4` to choose the number of parallel build jobs.

**Toggle BA Click FX** has no default key binding. After installing, log out and back in.
Search for **BA Click FX** in the system **Shortcuts** settings to assign a shortcut that toggles the effect for the current session.

### Rebuild after a KWin upgrade (optional)

After an interactive system install, the installer offers to enable the Plasma login check. It defaults to off and skips the prompt if an autostart entry already exists. To enable it manually:

```bash
./scripts/rebuild-on-login.sh --enable
./scripts/rebuild-on-login.sh --check
```

This requires Qt 6's `qtplugininfo` and `qdbus`, `flock`, `kdialog`, and Polkit (`pkexec`). Keep the checkout,
build directory, and KWin development files that match the installed version. At login the script
checks the installed plugin's IID locally and builds only if it differs from the installed KWin
version. It verifies the new plugin before asking for permission to install it. After installation,
the script reloads the effect if enabled and verifies the running build. If the effect does not
appear, log out and back in to Plasma. Failure logs are saved alongside diagnostic reports in
`${XDG_CACHE_HOME:-~/.cache}/ba-click-fx/diagnostics/`. Use **View log** in the failure dialog to open the log.

Run the script with `--run` to check and rebuild immediately, or use `--disable` to turn off the
login check. This applies to system installs from source with their original build directory.
For package-managed installs, use the corresponding package manager to update the plugin.

## Configure

Click the settings button next to **BA Click FX** in **Desktop Effects**. Select **Apply** to save your changes.

| Tab | Controls |
| --- | --- |
| **Effects** | Click animations, trigger buttons, trail duration and width, always-on trails, and particles along the trail |
| **Appearance** | Animation speed, effect frame rate, desktop smoothness protection, background sampling, battery settings, overall size, and per-display scaling |
| **Where to show** | Desktop-only mode, fullscreen suppression, and app exclusions |
| **Diagnostics** | Log level, repaint-region outlines, and reports |

Click animations, trails, and distance particles are enabled by default, with the left button as the only trigger. Fullscreen suppression is off by default. Each newly pressed selected button plays one click burst. Selected buttons share a trail until the last one is released. **Always show trail** works with all trigger buttons cleared. Context menus and middle-click paste continue to work.

Trail duration follows the animation speed and width follows the effect size by default. You can set independent multipliers of **0.20–5.00** for duration and **0.05–5.00** for width. **1.00** uses the original duration of about 300 ms or the original width. Changes apply to the next stroke, and click and distance particles use their own settings. When a custom-width trail crosses displays, each new point uses the logical height of its display.

With per-display scaling enabled, each display uses its own scale. Displays without a saved value default to `1.00`.

The effect follows KWin's presentation cadence on the display under the pointer by default. Select 30, 60, 120, or a custom 15–360 FPS to reduce effect-driven repaints on high-refresh displays. KWin controls display refresh, vertical sync, and variable refresh rate.

By default, particles and glow blend with the desktop in linear light using the original material rules. The result uses the game's SDR range before conversion to the display gamut. On HDR displays the effect uses the display's SDR reference white, and existing HDR desktop details show through the particles. Blue light may appear paler over white windows.

Under **Appearance → Battery power**, you can apply an extra cap of 60 or 30 FPS and pause always-on trails. Both options are independent and off by default. The lower of the battery and regular frame rate limits applies. With always-on trails paused, dragging with a trigger button continues to produce trails. Reconnecting AC restores the regular settings. The effect reads power status from UPower.

Enable **Skip desktop background sampling** to calculate bloom from particles alone and overlay the effect as a transparent layer.

**Prioritize desktop smoothness** is off by default. The effect renders at the selected update rate, which may affect video and window animations under load. With this option enabled, the effect can briefly reuse its last frame or skip the current draw when the GPU is busy or a frame deadline is tight. It lowers the update rate only after consecutive missed updates on the display under the pointer. Both settings continue to record pointer motion for the trail.

With fullscreen suppression enabled, dragging into a fullscreen window stops emission and lets existing particles and trails fade. Leaving the window starts a new stroke at the current pointer position. To exclude an app, enable app exclusions under **Where to show** and use **Pick window…** to add it.

## Troubleshoot

Use the **Diagnostics** tab to copy status information or generate a report. To investigate rendering issues, temporarily raise the log level or enable repaint-region outlines. Turn outlines off when measuring performance.

```bash
journalctl --user --since=-2min -o cat QT_CATEGORY=kwin_effect_ba_click_fx
qdbus-qt6 org.kde.KWin /Effects debug kwin4_effect_ba_click_fx status
qdbus-qt6 org.kde.KWin /Effects debug kwin4_effect_ba_click_fx diagnostics
```

After rebuilding a plugin that KWin has already loaded, start a new KWin session to load the new code. For development, use the repository’s nested session script. [Testing and releases](docs/testing.md)

## Uninstall

```bash
./uninstall-local.sh --system
```

Use `--user` for a user installation. Settings are kept by default. Add `--purge-config` to remove them and clear the enabled state.

## Development docs

[Source layout](docs/architecture.md) · [Testing and releases](docs/testing.md) · [FX_Touch parity notes](docs/unity-parity.md) · [Roadmap](docs/roadmap.md)

## License

The project code is licensed under GNU GPL v3.0 or later. Blue Archive names, trademarks, and game-derived assets belong to their respective rights holders and are subject to their own terms. This is an unofficial implementation. [License](LICENSE)
