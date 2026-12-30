# The Linux port: technical notes

## How it runs

Upstream's Direct3D 11 back end runs through DXVK on Vulkan; a Win32
compatibility layer (`src/linux/`) stands in for the rest of Windows.

A plain start of `bloodwake` is the **play host** (`src/linux/bw_host_linux.c`).
Blood Wake reboots itself between the title, the attract demo and a match, and
the port ends the process at each reboot, so the host runs no game itself: it
owns the one window, the keyboard, mouse, controllers and sound device, and runs
each boot as a child process of the same executable. A boot draws into the
host's window, plays through its sound device and takes its input from it,
through a socket pair and shared memory (`src/linux/bw_remote.h`); the reboot
request is handed over in memory, never on disk. A boot is not trusted: every
message and shared-memory index is checked.

**Frames** go to the host as shared GPU images (`src/linux/bw_remote_dmabuf.c`,
`bw_host_dmabuf.c`): the boot makes three linear images on DXVK's Vulkan
device, exports their memory as dma-bufs and hands the descriptors over the
socket once; Present copies the frame into one on the GPU, signals a fence and
goes on, and a thread tells the host once the fence is reached. The host
imports each image through EGL into a texture of its SDL renderer (OpenGL on
EGL, X11 included) and draws it: no copy, and nothing waits on the game's
thread. Where either side can't (DXVK unpatched, a driver without dma-buf
export or import, `BW_DMABUF=0`), frames go through shared memory: the boot
waits for the GPU, reads the frame back and the host uploads it again, which
costs 9–10 ms a frame at 1440p and 18 ms at 4K (Radeon 780M). `BW_FRAMESTAT=1`
logs what the frame path costs, per 600 frames, on both sides.

The **launcher screen** (`src/linux/bw_launcher.cpp`, Dear ImGui) is drawn by the
host before the game and after it. Its settings list is built from the game's
own table (`src/bw_settings.c`), its keys list from `src/bw_keys.c`; it writes
`settings.ini`, which the game reads.

- **Its own settings** (the Launcher tab, `src/linux/bw_settings_linux.inc`):
  the menu music (the game's `music/Screens.wav`) and the menu sounds (from
  `audio/screensounds_english.pak`), both read from the disc and mixed into
  the host's sound (`src/linux/bw_launcher_sound.c`); the background (by the
  sun, or night, dawn, day or dusk); and the sandbox. By the sun, dawn and
  dusk follow sunrise and sunset at the time zone's city
  (`src/linux/bw_launcher_sun.c`, from tzdata's `zone1970.tab`);
  `BW_LAUNCHER_LATLON=<lat>,<lon>` sets the place. F3 flips the music and
  F2 steps the background, both saved like the rows. `BW_LAUNCHER_SOUND=0`
  silences the launcher whatever the settings say.
- **Compiling shaders** (`src/linux/bw_warmup.c`): upstream's warm-up scenes,
  played as hidden boots before a game when the settings the pixel shaders
  depend on have no record in the shader cache (`warmup.ini`). B or Esc skips
  (and records that); `--warm-up` runs it alone; `BW_WARMUP=0` never by itself.
  The cache holds D3D bytecode, which no driver update changes (the drivers'
  own caches see to theirs); it and the record are keyed by vkd3d's file too,
  so a package with another shader compiler compiles afresh.
- **Start record and safe mode:** a boot tells the host when the game reaches
  its title; the host keeps `start_state.ini`. After two starts that didn't,
  Play asks about safe mode: Original, windowed, nothing extra
  (`settings_safe.ini`). `--safe` forces it; `BW_TEST_FAILSTART=1` tests it.
- **Quit hold:** Back+Start or Esc for `BW_QUIT_HOLD_MS` (1500; 0 off).
  It ends the game and goes back to the launcher screen, as Remastered's
  Quit Game does; closing the window ends both.
- **One game at a time:** `session.lock` in the runtime folder; a second start
  raises the window. `--allow-multiple` lifts it.
- **Sandbox** (`src/linux/bw_sandbox.c`): each process restricts itself as it
  starts, with Landlock (files, devices, network, UNIX and abstract sockets,
  signals) and a seccomp filter (no network sockets, ptrace, namespaces,
  mounts, keyrings, io_uring). A boot may use the GPU, the disc and the game's
  folders; the host also the desktop's display and sound sockets and the
  controllers, and it restricts itself once its window and sound are open, so
  the sandbox can never keep it from starting. The boots are started by a
  small helper the host forks before that (`src/linux/bw_spawner.c`), so a
  boot is never inside the host's sandbox, only its own; the helper runs only
  the game's executable, with its own environment but for the game's
  variables. What the kernel lacks is left out and logged (`[SANDBOX]`
  lines). A boot that stops before the title gets
  one more try without its sandbox; if that reaches the title, Settings >
  Launcher > Sandbox is turned off and the launcher says so. `--no-sandbox` or
  `BW_SANDBOX=0` turns it off, `BW_SANDBOX=1` forces it;
  `BW_SANDBOX_RO`/`BW_SANDBOX_RW` add folders; `BW_TEST_SANDBOX=1` logs what it
  refuses, `=fail` tests the fallback.
- **Build info** (`src/linux/bw_build_info.c`): `git describe`, commit, build
  time, compiler and library versions (`src/linux/build_info.cmake`, each
  build). `--version` prints it; `host.log` and each `play.log` start with
  it; the launcher shows the version in its corner.
- **Logs**: the game's boots write `play.log`, the host (settings, window,
  sandbox, launcher) `host.log`, both in `$XDG_STATE_HOME/bloodwake` with the
  last two of each kept. The terminal only says where they are, and once more
  if the game ends with an error; `--verbose` or `BW_VERBOSE=1` prints the
  host's log there instead.
- `BW_HOST=0` runs a single boot with no host (diagnostics);
  `BW_LAUNCHER_TIME=night|dawn|day|dusk|<hour>` pins the launcher's background.

## Building

`build.sh` runs `tools/linux/build_linux.py` in a container (podman, rootless,
or docker) made from `tools/linux/container/Containerfile`: Ubuntu 22.04
(glibc 2.35, so the result runs on the distros of 2022 on), gcc 12, and pinned
builds of SDL2, DXVK-native 3.2.1, vkd3d, Dear ImGui, the AppImage runtime
and Python 3.13. DXVK carries one patch (`tools/linux/patches/`): its device
enables dma-buf export where the driver supports it, for the shared frames. The image is named by a hash of what it is built from and
made once, with network; the toolkit is fetched once (upstream's pinned
commit, SHA-256 checked). The build itself runs with no network.

The disc steps are upstream's own `tools/build_from_disc.py`, imported as it
is: what the disc is, its files against `fingerprints/retail.json`, the
pipeline, the generated C against `fingerprints/generated.json` (hashed with
Windows line endings, as upstream's were made). The generated C is made again
only when the XBE or the pipeline's inputs change. Then CMake and Ninja
(libstdc++ linked in, `RUNPATH $ORIGIN/../lib`), and the package: `usr/bin`,
`usr/lib` (SDL2, DXVK, vkd3d; the rest is the player's: glibc, Vulkan's loader
and drivers, the desktop and sound libraries, all loaded at run time),
`usr/share/bloodwake/disc`, the icon (upstream's `tools/bw_icon.py`) and
`.desktop` file, squashed (zstd) behind the static type-2 runtime (no
libfuse2 needed). The disc a package carries is used when none is named
(`--disc`, `BW_GAME_DIR`, `[game] disc`). Everything goes to `build-linux/`,
which upstream's `.gitignore` keeps out of git.

## Third-party parts

Upstream's are in `NOTICE.md`. The Linux port adds:

| Part | Where | Licence |
|---|---|---|
| Libre Franklin (weights 500, 700, 900), the launcher's typeface, unchanged | `src/linux/fonts/` | SIL Open Font License 1.1 (`src/linux/fonts/OFL.txt`) |
| [Dear ImGui](https://github.com/ocornut/imgui) 1.92.5 and its SDL2 back ends, the launcher | fetched when building | MIT |
| [SDL2](https://libsdl.org) 2.32.10 | built in the toolchain image, in the package | zlib |
| [DXVK](https://github.com/doitsujin/dxvk) 3.2.1 (D3D11, DXGI), with one patch (`tools/linux/patches/`) | built in the toolchain image, in the package | zlib |
| [libdisplay-info](https://gitlab.freedesktop.org/emersion/libdisplay-info) and [dxbc-spirv](https://github.com/doitsujin/dxbc-spirv), DXVK's subprojects | built into DXVK's libraries | MIT |
| [vkd3d](https://gitlab.winehq.org/wine/vkd3d) (vkd3d-shader, -utils) | built in the toolchain image, in the package | LGPL-2.1-or-later |
| The [AppImage runtime](https://github.com/AppImage/type2-runtime) | fetched, at the front of the AppImage | MIT |
| Vulkan headers, meson, uv, Python and the Ubuntu toolchain | build only, not in the package | their own |

A package carries every one of these licences in `usr/share/bloodwake/licenses`.

## Files

| Folder | What |
|---|---|
| `$XDG_CONFIG_HOME/bloodwake` | `settings.ini`, `start_state.ini`, `settings_safe.ini` |
| `$XDG_DATA_HOME/bloodwake` | saved games (`saves/<edition>`): only what can't be rebuilt |
| `$XDG_CACHE_HOME/bloodwake` | disc caches, `shaders/` (with `warmup.ini`), `dxvk/`: safe to delete |
| `$XDG_STATE_HOME/bloodwake` | the boots' working folder: `play.log`, `host.log` (and the last two of each), `warmup.log` |
| `$XDG_RUNTIME_DIR/bloodwake` | `session.lock` |

## Tracking upstream

This fork is never merged into upstream (Windows-only). A port release is a
short series of commits on one upstream release, `linux-v0.3.3` on `v0.3.3`.
To keep moving it onto a newer release cheap:

- **Upstream's files stay as they are**, but for short hooks, all of them in
  one commit (the first of the series): `CMakeLists.txt` includes
  `src/linux/linux.cmake` and nothing else, and the sources call or include
  Linux code under `#if !defined(_WIN32)`. Code that needs a file's statics
  lives in `src/linux/*.inc`, included by that file. Where DXVK-native or Linux
  differ from Windows, the compat layer (`src/linux/include`, the Win32 and
  DXVK stand-ins) acts as Windows does rather than upstream's code changing.
- **The toolkit's patches:** `src/toolkit_patches` is upstream's. Linux's own
  are copies under `src/linux/toolkit_patches`, of upstream's carried copy
  where it has one, else of the toolkit's original; `linux.cmake` checks each
  base's hash and stops the build when one changes.
  `tools/linux/carried_diffs.py` writes the `.diff` beside each, checks them
  (`--check`), and remerges a copy onto its changed base (`remerge`).
- **Upstream's Windows-only tools** are kept as they are and not used here:
  `tools/launcher.pyw`, `tools/play.py`, `tools/bw_warmup.py`, `play.cmd`,
  `Blood Wake.cmd`, `installer/`. Linux tools are new files (`tools/linux/`).
- **`README.md` is this fork's own:** on a rebase, keep ours.
- **DXVK's patch** (`tools/linux/patches/dxvk-dmabuf-export.patch`) is
  checked again when the pinned DXVK changes; if it doesn't apply, the image
  doesn't build.

The branch is a short series by topic: the hooks in upstream's files, the
compat layer and toolkit patches, the game on Linux, the play host, the
launcher screen, the documents, the build. Changes after a published
release go on top as commits of their own (a published release's history
isn't rewritten); they are listed in [LINUX-CHANGELOG.md](LINUX-CHANGELOG.md).
Onto a new release:

```
git rebase --onto <release> <old base> linux-port   # conflicts: the hooks, README.md
tools/linux/carried_diffs.py --check                # a changed base: remerge it
```

then build, and run a boot to the title. With `git config rerere.enabled true`
a conflict resolved once is resolved again by itself. A new release may pin
another toolkit commit: `build.sh` fetches it by itself.

A port release is tagged with the upstream release it's built on, with a
prefix: `linux-v0.3.3` is built on `v0.3.3`, and further port releases on the
same upstream release add a number: `linux-v0.3.3.1`, `linux-v0.3.3.2`. The
version a build names itself with is `git describe` of those tags
(`linux-v0.3.3.1-2-g<commit>` between releases).
