# Changelog

Notable changes in each release of the Linux port. Upstream's own changes are
in its release notes. Each release is built on the upstream release its tag
names (see [LINUX.md](LINUX.md#tracking-upstream)).

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [Unreleased]

### Changed

- The launcher's background follows the sun: dawn and dusk come at sunrise
  and sunset for your time zone, all year.

### Fixed

- Quit Game in the main menu goes back to the launcher instead of closing it.

## [linux-v0.3.3.1] - 2026-12-30

Built on upstream v0.3.3, like linux-v0.3.3.

### Fixed

- Cheats chosen in the launcher now take effect (also broken on Windows).
- Quit Game shows on the main menu with every copy of the disc.
- Shaders are compiled once, not at every start or after every update.

### Added

- Skip the intro: straight to the main menu (Settings > Fixes, Remastered).
- Menu music and sounds in the launcher.
- A Launcher settings tab: music, sounds, background, sandbox.
- A quiet terminal: logs go to `host.log` and `play.log`; `--verbose` prints
  them.

### Changed

- On/off settings are check boxes.
- Settings values line up neatly.
- The countdown and shader compiling screens share one layout.

## [linux-v0.3.3] - 2026-12-30

The first release, built on upstream v0.3.3: the game native on Linux
(DXVK on Vulkan, SDL2 sound and controllers), a launcher in the game window
made for controllers, one AppImage with your disc inside, a sandbox where the
kernel allows it, and a containerised build.

[Unreleased]: https://github.com/Phaeilo/bloodwake-linux/compare/linux-v0.3.3.1...HEAD
[linux-v0.3.3.1]: https://github.com/Phaeilo/bloodwake-linux/compare/linux-v0.3.3...linux-v0.3.3.1
[linux-v0.3.3]: https://github.com/Phaeilo/bloodwake-linux/releases/tag/linux-v0.3.3
