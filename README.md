# Blood Wake Recomp for Linux

A native Linux port of [bloodwake-recomp](https://github.com/minimalice92/bloodwake-recomp),
the static recompilation of Blood Wake (Xbox, 2001).

![The launcher: the countdown, the menu, settings and key rebinding](docs/images/linux-launcher.jpg)

## Features

- Native: DXVK on Vulkan, SDL2 sound and controllers
- A launcher in the game window, made for controllers: settings, key
  rebinding, cheats, the game's own menu music
- One AppImage, disc included, for distros from 2022 on (SteamOS, Bazzite,
  Fedora, Arch, Ubuntu 22.04 and later)
- Sandboxed where the kernel allows: no access to your files or the network
- Settings, saves, caches and logs in the XDG base directories
- Built in a container: podman or docker, one command, nothing to install
- Upstream's own features: both editions, Remastered's graphics and fixes,
  every setting, shader warm-up, safe mode

## Not on Linux

- HDR and wide gamut
- VSync off (the window always syncs, without capping the game)
- Bug-report zip (attach `play.log` and `host.log` from
  `~/.local/state/bloodwake`)
- Windows Setup (use `build.sh`)
- Upstream's launcher (replaced by the in-game one)

## Building

You need your own Blood Wake disc (a folder of its files, an XISO or a full
image) and podman or docker.

```
./build.sh --disc <your disc folder or image>
```

This makes `build-linux/BloodWake-<version>-x86_64.AppImage`, disc inside. Run
it. `--tgz` makes a .tgz instead, `--no-disc` leaves the disc out, `--help`
lists the rest. The first build takes about half an hour and needs network
once; later ones take a minute or two, offline. A copy that isn't the known
retail disc needs `--allow-unverified`.

The package holds code translated from your disc: keep it to yourself.

## Notes

- Unofficial, free and non-commercial; nothing from the game is in this
  repository. Upstream's [LEGAL.md](LEGAL.md) applies.
- Blood Wake is by Stormfront Studios, published by Microsoft Game Studios.
  Credits: [CREDITS.md](CREDITS.md); licences: [NOTICE.md](NOTICE.md) and, for
  the Linux parts, [LINUX.md](LINUX.md#third-party-parts).
- What changed in each release: [LINUX-CHANGELOG.md](LINUX-CHANGELOG.md).
- How it works, where its files go, how it sits on upstream's code:
  [LINUX.md](LINUX.md). Upstream's `docs/` and `CONTRIBUTING.md` describe
  the Windows build.
- Questions and bug reports about the Linux port: open an issue here, not
  upstream.
