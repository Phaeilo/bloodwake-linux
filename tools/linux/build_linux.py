#!/usr/bin/env python3
"""Blood Wake for Linux from your own disc (linux-port branch): the build in
build.sh's container (tools/linux/container/Containerfile).

    build_linux.py fetch --work DIR
        the toolkit at upstream's pinned commit into DIR (the one step with
        network; build.sh runs it once)
    build_linux.py build --disc PATH --work DIR --out DIR [--format appimage|tgz]
                         [--no-disc] [--jobs N] [--allow-unverified]
        everything else, offline

The disc steps are upstream's own (tools/build_from_disc.py, imported, never
changed): what --disc is (a folder, an XISO or a full disc image), its files
against fingerprints/retail.json, the pipeline at the pinned toolkit, the
generated C against fingerprints/generated.json. Then CMake and Ninja, and
the package: an AppImage (default) or a .tgz of the same folder. The game's
disc goes inside unless --no-disc (then the launcher's folder, or --disc).

What it makes holds code translated from your disc: it is yours alone, not
to be shared (LEGAL.md).
"""

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tarfile
import time
from types import SimpleNamespace

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(REPO, "tools"))
import build_from_disc as bfd
import bw_icon

PREFIX = "/opt/bw"  # the container's libraries (Containerfile)
RUNTIME = os.path.join(PREFIX, "appimage", "runtime-x86_64")
IMGUI = os.path.join(PREFIX, "src", "imgui")
APP = "bloodwake"
ICON_SIZES = (16, 32, 48, 64, 128, 256)
PIPE_RECORD = "bw_linux_pipeline.json"  # in the work folder: what gen/ was made from

# Upstream's progress bar has no Linux steps: theirs end at "stage", ours too.
bfd.SPAN.update({"build": (63, 85), "stage": (85, 88), "package": (88, 99)})

DESKTOP = """[Desktop Entry]
Type=Application
Name=Blood Wake
Comment=Blood Wake, recompiled for Linux from your own disc
Exec=bloodwake
Icon=bloodwake
Terminal=false
Categories=Game;ActionGame;
"""


def sha256_file(path: str) -> str:
    return bfd.sha256_file(path)


def version() -> str:
    v = os.environ.get("BW_BUILD_VERSION", "").strip()
    if v:
        return v
    try:
        return (
            subprocess.run(
                [
                    "git",
                    "-C",
                    REPO,
                    "describe",
                    "--tags",
                    "--match",
                    "linux-*",
                    "--always",
                    "--dirty",
                ],
                capture_output=True,
                text=True,
                check=True,
            ).stdout.strip()
            or "unknown"
        )
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


# ---- the steps ----------------------------------------------------------------


def fetch(work: str, prog: bfd.Progress) -> None:
    """The toolkit's archive into work/toolkit (upstream's download, SHA-256 checked)."""
    os.makedirs(work, exist_ok=True)
    bfd.get_toolkit(SimpleNamespace(toolkit=None), work, prog)


def toolkit_offline(work: str, prog: bfd.Progress) -> str:
    zpath = os.path.join(work, "toolkit", f"xboxrecomp-{bfd.TOOLKIT_COMMIT}.zip")
    if not os.path.isfile(zpath):
        raise bfd.Fail(
            bfd.EXIT_DEP,
            "toolkit",
            f"The toolkit isn't fetched yet ({zpath}): "
            "build.sh fetches it first, with network.",
        )
    # The folder of the last build, if its files are still the pinned ones
    # (checked file by file against its marker): kept as it is, so its
    # timestamps don't change and only what changed is compiled again.
    # Else a fresh copy from the archive.
    tk = os.path.join(work, "toolkit", "xboxrecomp")
    if os.path.isfile(os.path.join(tk, bfd.TOOLKIT_MARKER)):
        try:
            return bfd.get_toolkit(SimpleNamespace(toolkit=tk), work, prog)
        except bfd.Fail:
            pass
    return bfd.get_toolkit(SimpleNamespace(toolkit=None), work, prog)


def pipeline(tk: str, game_dir: str, work: str, prog: bfd.Progress, allow: bool) -> str:
    """The generated C, made again only when the XBE or the pipeline's inputs
    changed (a record beside it), then checked against the fingerprints."""
    gen = os.path.join(work, "gen")
    xbe_dir = os.path.join(work, "xbe")
    os.makedirs(xbe_dir, exist_ok=True)
    xbe = os.path.join(xbe_dir, "default.xbe")
    shutil.copy2(
        next(p for r, p in bfd.folder_files(game_dir) if r.lower() == "default.xbe"),
        xbe,
    )
    want = {
        "xbe": sha256_file(xbe),
        "inputs": bfd.gen_inputs(REPO),
        "toolkit": bfd.TOOLKIT_COMMIT,
    }
    rec = os.path.join(work, PIPE_RECORD)
    have = None
    try:
        with open(rec, encoding="utf-8") as f:
            have = json.load(f)
    except (OSError, ValueError):
        pass
    if have == want and os.path.isdir(gen):
        prog(
            "pipeline",
            1,
            "the translated code is up to date (same disc, same pipeline)",
        )
    else:
        if os.path.exists(rec):
            os.remove(rec)
        bfd.run_pipeline(REPO, tk, xbe, gen, work, prog)
        with open(rec, "w", encoding="utf-8") as f:
            json.dump(want, f, indent=1)
    verify(gen, work, prog, allow)
    return gen


def verify(gen: str, work: str, prog: bfd.Progress, allow: bool) -> None:
    """The generated C against fingerprints/generated.json. Those were made on
    Windows, where the pipeline writes CRLF line endings; here it writes LF.
    So each file is hashed with CRLF first: the same code then matches. If it
    doesn't, upstream's own check says what differs (and --allow-unverified
    goes on as there)."""
    ref = bfd.load_json(
        os.path.join(bfd.FINGERPRINTS, "generated.json"), "fingerprints/generated.json"
    )
    got = []
    for name in sorted(os.listdir(gen)):
        p = os.path.join(gen, name)
        if name in bfd.GEN_SKIP or not os.path.isfile(p):
            continue
        with open(p, "rb") as f:
            data = f.read().replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
        got.append((name, hashlib.sha256(data).hexdigest()))
    total = bfd.total_digest(got)
    if total == ref.get("total_sha256"):
        prog(
            "verify",
            1,
            f"the generated code matches upstream's ({len(got)} files, SHA-256 {total[:12]}..., "
            "compared with Windows line endings)",
        )
        return
    bfd.verify_gen(REPO, gen, prog, allow, os.path.join(work, "logs"))


def build(tk: str, gen: str, work: str, jobs: int, prog: bfd.Progress) -> str:
    """CMake (configured once) and Ninja; the executable finds its libraries
    in ../lib (the AppImage's and the .tgz's layout)."""
    bdir = os.path.join(work, "build")
    logs = os.path.join(work, "logs")
    os.makedirs(logs, exist_ok=True)
    env = dict(os.environ, BW_BUILD_VERSION=version())
    if not os.path.isfile(os.path.join(bdir, "build.ninja")):
        prog("build", 0, "configuring")
        cmd = [
            "cmake",
            "-S",
            REPO,
            "-B",
            bdir,
            "-G",
            "Ninja",
            "-DCMAKE_BUILD_TYPE=Release",
            "-DXBOXRECOMP_DIR=" + tk,
            "-DBW_GEN_DIR=" + gen,
            "-DFETCHCONTENT_SOURCE_DIR_IMGUI=" + IMGUI,
            "-DCMAKE_PREFIX_PATH=" + PREFIX,
            "-DCMAKE_EXE_LINKER_FLAGS=-static-libstdc++ -static-libgcc",
            "-DCMAKE_BUILD_WITH_INSTALL_RPATH=ON",
            "-DCMAKE_INSTALL_RPATH=$ORIGIN/../lib",
        ]
        if bfd.run_logged(cmd, os.path.join(logs, "configure.log"), env=env) != 0:
            raise bfd.Fail(
                bfd.EXIT_BUILD,
                "build",
                "CMake failed. Log: {}\n{}".format(
                    os.path.join(logs, "configure.log"),
                    bfd.tail(os.path.join(logs, "configure.log")),
                ),
            )
    prog(
        "build", 0.05, "compiling (the first time 10 to 30 minutes, then what changed)"
    )
    t0 = time.time()
    log = os.path.join(logs, "build.log")

    def tick() -> None:
        prog("build", 0.5, f"compiling ({time.time() - t0:.0f} s)")

    if (
        bfd.run_logged(["ninja", "-C", bdir, "-j", str(jobs)], log, env=env, tick=tick)
        != 0
    ):
        raise bfd.Fail(
            bfd.EXIT_BUILD, "build", f"The build failed. Log: {log}\n{bfd.tail(log)}"
        )
    exe = os.path.join(bdir, APP)
    prog("build", 1, f"built in {time.time() - t0:.0f} s")
    return exe


def bundled_libs(exe: str) -> list[str]:
    """The libraries the executable loads from the container's /opt/bw (SDL2,
    DXVK, vkd3d): those go with it. The rest (glibc, Vulkan's loader, the
    drivers, X11, sound) are the player's own."""
    env = dict(os.environ, LD_LIBRARY_PATH=os.path.join(PREFIX, "lib"))
    out = subprocess.run(
        ["ldd", exe], capture_output=True, text=True, env=env, check=True
    ).stdout
    libs = []
    for line in out.splitlines():
        parts = line.split("=>")
        if len(parts) == 2:
            path = parts[1].strip().split(" (")[0]
            if path.startswith(PREFIX + "/"):
                libs.append(path)
            elif path.startswith("not found"):
                raise bfd.Fail(
                    bfd.EXIT_BUILD, "stage", f"ldd: {parts[0].strip()} is not found"
                )
    return libs


def stage(
    exe: str, game_dir: str, work: str, with_disc: bool, prog: bfd.Progress
) -> str:
    """The AppDir: usr/bin, usr/lib, usr/share (the disc, the icon, the
    .desktop file), AppRun."""
    appdir = os.path.join(work, "AppDir")
    if os.path.isdir(appdir):
        shutil.rmtree(appdir)
    usr = os.path.join(appdir, "usr")
    for d in ("bin", "lib", "share/applications", "share/bloodwake"):
        os.makedirs(os.path.join(usr, d), exist_ok=True)
    shutil.copy2(exe, os.path.join(usr, "bin", APP))
    subprocess.run(
        ["strip", "--strip-debug", os.path.join(usr, "bin", APP)], check=True
    )
    seen = set()
    todo = bundled_libs(exe)
    while todo:  # and what those load from /opt/bw in turn
        lib = todo.pop()
        name = os.path.basename(lib)
        if name in seen:
            continue
        seen.add(name)
        dest = os.path.join(usr, "lib", name)
        shutil.copy2(os.path.realpath(lib), dest)
        # Each finds the others beside it: a RUNPATH isn't inherited, so the
        # executable's ../lib alone misses what a library loads in turn.
        subprocess.run(["patchelf", "--set-rpath", "$ORIGIN", dest], check=True)
        # patchelf rewrites the file, which dates it now: give it back the
        # date it was built with. The shader cache is tagged with the
        # compiler's (vkd3d-utils') size and date, and so is the warm-up's
        # record, so a new date on every package made each new AppImage throw
        # the cache away and compile every shader again.
        st = os.stat(os.path.realpath(lib))
        os.utime(dest, ns=(st.st_atime_ns, st.st_mtime_ns))
        todo.extend(bundled_libs(dest))
    for n in ICON_SIZES:
        d = os.path.join(usr, "share", "icons", "hicolor", f"{n}x{n}", "apps")
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, APP + ".png"), "wb") as f:
            f.write(bw_icon.png(n, n, bw_icon.draw_icon(n).rgba8()))
    with open(
        os.path.join(usr, "share", "applications", APP + ".desktop"),
        "w",
        encoding="utf-8",
    ) as f:
        f.write(DESKTOP)
    shutil.copy2(
        os.path.join(usr, "share", "applications", APP + ".desktop"),
        os.path.join(appdir, APP + ".desktop"),
    )
    shutil.copy2(
        os.path.join(usr, "share", "icons", "hicolor", "256x256", "apps", APP + ".png"),
        os.path.join(appdir, APP + ".png"),
    )
    os.symlink(APP + ".png", os.path.join(appdir, ".DirIcon"))
    os.symlink("usr/bin/" + APP, os.path.join(appdir, "AppRun"))
    for name in (
        "LEGAL.md",
        "NOTICE.md",
        "CREDITS.md",
        "LICENSE",
        "LINUX.md",
        "README.md",
    ):
        src = os.path.join(REPO, name)
        if os.path.isfile(src):
            shutil.copy2(src, os.path.join(usr, "share", "bloodwake", name))
    # The licences: this project's, the launcher's font, and the bundled
    # parts' (SDL2, DXVK, vkd3d, Dear ImGui, the AppImage runtime).
    lic = os.path.join(usr, "share", "bloodwake", "licenses")
    shutil.copytree(os.path.join(PREFIX, "share", "licenses"), lic)
    shutil.copytree(
        os.path.join(REPO, "LICENSES"), os.path.join(lic, "bloodwake-recomp")
    )
    shutil.copy2(
        os.path.join(REPO, "src", "linux", "fonts", "OFL.txt"),
        os.path.join(lic, "LibreFranklin-OFL.txt"),
    )
    if with_disc:
        shutil.copytree(game_dir, os.path.join(usr, "share", "bloodwake", "disc"))
    prog(
        "stage",
        1,
        f"staged {appdir} ({len(seen)} libraries{', the disc' if with_disc else ''})",
    )
    return appdir


def package(appdir: str, out: str, fmt: str, prog: bfd.Progress) -> str:
    os.makedirs(out, exist_ok=True)
    ver = version()
    if fmt == "tgz":
        top = f"BloodWake-{ver}"
        path = os.path.join(out, top + "-x86_64.tgz")
        prog("package", 0, f"writing {path}")
        with tarfile.open(path + ".part", "w:gz", compresslevel=6) as tf:
            tf.add(appdir, arcname=top)
            info = tarfile.TarInfo(top + "/" + APP)  # the start: ./bloodwake
            info.type = tarfile.SYMTYPE
            info.linkname = "usr/bin/" + APP
            tf.addfile(info)
    else:
        path = os.path.join(out, f"BloodWake-{ver}-x86_64.AppImage")
        img = os.path.join(os.path.dirname(appdir), "AppDir.squashfs")
        prog("package", 0, f"compressing (zstd) into {path}")
        if os.path.exists(img):
            os.remove(img)
        subprocess.run(
            [
                "mksquashfs",
                appdir,
                img,
                "-root-owned",
                "-noappend",
                "-quiet",
                "-comp",
                "zstd",
                "-Xcompression-level",
                "19",
                "-b",
                "1M",
            ],
            check=True,
        )
        with open(path + ".part", "wb") as o:
            for part in (RUNTIME, img):
                with open(part, "rb") as i:
                    shutil.copyfileobj(i, o, 1 << 20)
        os.chmod(path + ".part", 0o755)
        os.remove(img)
    os.replace(path + ".part", path)
    prog("package", 1, f"{path} ({os.path.getsize(path) / 1e6:.0f} MB)")
    return path


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    sub = ap.add_subparsers(dest="cmd", required=True)
    f = sub.add_parser("fetch", help="the toolkit (network)")
    f.add_argument("--work", required=True)
    b = sub.add_parser("build", help="everything else (offline)")
    b.add_argument(
        "--disc",
        required=True,
        help="a folder of the disc's files, an XISO or a full disc image",
    )
    b.add_argument(
        "--work", required=True, help="the build's own folder (kept between builds)"
    )
    b.add_argument("--out", required=True, help="where the package goes")
    b.add_argument("--format", choices=("appimage", "tgz"), default="appimage")
    b.add_argument(
        "--no-disc", action="store_true", help="leave the disc out of the package"
    )
    b.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    b.add_argument(
        "--allow-unverified",
        action="store_true",
        help="build a copy that isn't the recognised retail one (recorded as such)",
    )
    a = ap.parse_args(argv)
    prog = bfd.Progress(False)
    work = os.path.abspath(a.work)
    try:
        if a.cmd == "fetch":
            fetch(work, prog)
            return bfd.EXIT_OK
        t0 = time.time()
        for n in bfd.check_python():
            prog("identify", 0, n)
        retail = bfd.Retail(
            bfd.load_json(
                os.path.join(bfd.FINGERPRINTS, "retail.json"),
                "fingerprints/retail.json",
            )
        )
        kind, src = bfd.identify(a.disc)
        tk = toolkit_offline(work, prog)
        game_dir = os.path.join(work, "disc")
        if os.path.isdir(game_dir):
            shutil.rmtree(game_dir)  # copied afresh: the check hashes as it copies
        opts = SimpleNamespace(allow_unverified=a.allow_unverified, check_only=False)
        disc = bfd.check_disc(opts, kind, src, tk, game_dir, retail, prog)
        if disc["verdict"] != bfd.VERIFIED:
            prog(
                "fingerprint",
                1,
                "building an unverified copy, as --allow-unverified says",
            )
        gen = pipeline(tk, game_dir, work, prog, a.allow_unverified)
        exe = build(tk, gen, work, a.jobs, prog)
        appdir = stage(exe, game_dir, work, not a.no_disc, prog)
        path = package(appdir, os.path.abspath(a.out), a.format, prog)
        prog(
            "done",
            1,
            f"Blood Wake is built: {path} ({(time.time() - t0) / 60:.0f} min). It holds code "
            "translated from your disc: yours alone, not to be shared.",
        )
        return bfd.EXIT_OK
    except bfd.Fail as e:
        prog(e.step, 0, e.msg, error=True, exit=e.code)
        return e.code
    except (OSError, subprocess.CalledProcessError) as e:
        prog("done", 0, f"Error: {e}", error=True, exit=bfd.EXIT_IO)
        return bfd.EXIT_IO


if __name__ == "__main__":
    sys.exit(main())
