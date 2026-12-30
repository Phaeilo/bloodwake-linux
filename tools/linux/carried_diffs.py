#!/usr/bin/env python3
"""The Linux carried patches (src/linux/toolkit_patches): diffs, checks, remerges.

Each file under src/linux/toolkit_patches/<sub>/ is built on Linux in place of
its base (src/linux/linux.cmake):

  - upstream's carried copy src/toolkit_patches/<sub>/<name>, when upstream
    carries one (Linux changes on top of upstream's patch), or else
  - the toolkit's original <toolkit>/src/<sub>/<name>.

linux.cmake records each base's SHA-256 and stops the build when the base
changes (a rebase onto an upstream release that changed its copy, or a new
toolkit pin). The <name>.diff beside each copy is the exact change from its base.

    carried_diffs.py [--toolkit DIR]           write every .diff
    carried_diffs.py [--toolkit DIR] --check   exit 1 if a .diff or a hash is stale
    carried_diffs.py [--toolkit DIR] remerge FILE...
        a base changed: apply the copy's .diff to the new base (patch, with
        fuzz), write the copy, its .diff and the base's hash in linux.cmake.
        If a hunk doesn't apply, nothing changes: the partly merged file goes
        to FILE.merged and the hunk to FILE.rej, for a hand merge.
    carried_diffs.py [--toolkit DIR] record FILE...
        after a hand merge: write the copy's .diff and its base's hash.

The toolkit is the pinned xboxrecomp checkout: --toolkit, else $XBOXRECOMP_DIR,
else ../xboxrecomp beside the repository (CMake's default).
"""

import argparse
import difflib
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
LINUX = Path("src/linux/toolkit_patches")
UPSTREAM = Path("src/toolkit_patches")
CMAKE = REPO / "src/linux/linux.cmake"


def read_lf(p: Path) -> str:
    return p.read_bytes().decode("utf-8", "surrogateescape").replace("\r\n", "\n")


def sha(p: Path) -> str:
    """As CMake hashes a base: the text with LF line endings."""
    return hashlib.sha256(read_lf(p).encode("utf-8", "surrogateescape")).hexdigest()


def copies() -> list[Path]:
    """The carried files, relative to src/linux/toolkit_patches."""
    return sorted(
        p.relative_to(REPO / LINUX)
        for p in (REPO / LINUX).rglob("*")
        if p.is_file() and p.suffix not in (".diff", ".rej", ".merged", ".orig")
    )


def base_of(rel: Path, toolkit: Path) -> tuple[Path, str]:
    """The base file and its label in the .diff."""
    up = REPO / UPSTREAM / rel
    if up.exists():
        return up, str(UPSTREAM / rel)
    return toolkit / "src" / rel, f"xboxrecomp/src/{rel}"


def make_diff(rel: Path, toolkit: Path) -> str:
    base, label = base_of(rel, toolkit)
    a = read_lf(base).splitlines(keepends=True)
    b = read_lf(REPO / LINUX / rel).splitlines(keepends=True)
    out = []
    for line in difflib.unified_diff(a, b, label, str(LINUX / rel)):
        if not line.endswith("\n"):
            line += "\n\\ No newline at end of file\n"
        out.append(line)
    return "".join(out)


def recorded(rel: Path) -> str | None:
    m = re.search(
        rf'"src/{re.escape(str(rel))}"\s*"([0-9a-f]{{64}})"', CMAKE.read_text()
    )
    return m.group(1) if m else None


def record(rel: Path, digest: str) -> None:
    text = CMAKE.read_text()
    new, n = re.subn(
        rf'("src/{re.escape(str(rel))}"\s*")[0-9a-f]{{64}}"', rf'\g<1>{digest}"', text
    )
    if n != 1:
        sys.exit(f"{CMAKE}: no single entry for src/{rel}")
    CMAKE.write_text(new)


def remerge(rel: Path, toolkit: Path) -> bool:
    base, _ = base_of(rel, toolkit)
    diff = REPO / LINUX / f"{rel}.diff"
    target = REPO / LINUX / rel
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp) / rel.name
        shutil.copyfile(base, work)
        r = subprocess.run(
            [
                "patch",
                "--batch",
                "--fuzz=3",
                f"--reject-file={target}.rej",
                str(work),
                str(diff),
            ],
            check=False,
            capture_output=True,
            text=True,
        )
        print(r.stdout.strip())
        if r.returncode != 0:
            # Some hunks didn't apply: the copy, its .diff and its recorded
            # base stay as they were (the build keeps refusing the new base),
            # and the partly merged file goes beside it for a hand merge.
            merged = target.with_name(f"{target.name}.merged")
            shutil.copyfile(work, merged)
            print(
                f"{rel}: not merged; finish {merged} and the {target.name}.rej hunks by hand, "
                f"copy it over {target.name}, then run: carried_diffs.py record {rel}"
            )
            return False
        shutil.copyfile(work, target)
    diff.write_text(make_diff(rel, toolkit))
    record(rel, sha(base))
    return True


def main() -> None:
    ap = argparse.ArgumentParser(description=(__doc__ or "").strip().split("\n")[0])
    ap.add_argument(
        "--toolkit",
        type=Path,
        default=Path(os.environ.get("XBOXRECOMP_DIR", REPO.parent / "xboxrecomp")),
    )
    ap.add_argument("--check", action="store_true")
    ap.add_argument("command", nargs="?", choices=["remerge", "record"])
    ap.add_argument("files", nargs="*", type=Path)
    a = ap.parse_args()
    toolkit: Path = a.toolkit.resolve()
    if not (toolkit / "src").is_dir():
        sys.exit(f"no toolkit at {toolkit} (--toolkit or XBOXRECOMP_DIR)")

    if a.command == "remerge":
        ok = True
        for f in a.files:
            p = f.resolve()
            rel = p.relative_to(REPO / LINUX) if p.is_relative_to(REPO / LINUX) else f
            ok = remerge(rel, toolkit) and ok
        sys.exit(0 if ok else 1)
    if a.command == "record":
        for f in a.files:
            p = f.resolve()
            rel = p.relative_to(REPO / LINUX) if p.is_relative_to(REPO / LINUX) else f
            base, _ = base_of(rel, toolkit)
            (REPO / LINUX / f"{rel}.diff").write_text(make_diff(rel, toolkit))
            record(rel, sha(base))
            print(f"recorded {rel}: its .diff and its base's hash")
        sys.exit(0)

    stale = 0
    for rel in copies():
        base, label = base_of(rel, toolkit)
        want = recorded(rel)
        if want is None:
            print(f"not in linux.cmake: {rel}")
            stale += 1
        elif want != sha(base):
            print(f"base changed: {label} (remerge {LINUX / rel})")
            stale += 1
        diff = REPO / LINUX / f"{rel}.diff"
        text = make_diff(rel, toolkit)
        if not diff.exists() or diff.read_text() != text:
            if a.check:
                print(f"stale: {diff.relative_to(REPO)}")
                stale += 1
            else:
                diff.write_text(text)
                print(f"wrote {diff.relative_to(REPO)}")
    sys.exit(1 if a.check and stale else 0)


if __name__ == "__main__":
    main()
