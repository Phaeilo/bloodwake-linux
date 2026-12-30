#!/usr/bin/env bash
# Builds Blood Wake for Linux from your own disc (linux-port branch), in a
# container: podman (rootless) or docker. The result is an AppImage (or a
# .tgz) in build-linux/, with the disc inside unless --no-disc. That folder
# is one .gitignore keeps out of git (build-*/): what it holds is made from
# your disc.
#
#   ./build.sh --disc <folder|image.iso> [options]
#
# The toolchain image (tools/linux/container/Containerfile) is built the
# first time, with network, and the toolkit is fetched once; the build
# itself runs offline. Its files are kept in build-linux/cache for the next one.
# What it makes holds code translated from your disc: it is yours alone, not
# to be shared (LEGAL.md).
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: ./build.sh --disc <folder|image.iso> [options]

  --disc PATH          your Blood Wake disc: a folder of its files, an XISO or a full image
  --tgz                a .tgz instead of the AppImage
  --no-disc            leave the disc out (the game then asks for its folder)
  --out DIR            where the package goes (default: build-linux)
  --cache DIR          the build's own files, kept between builds (default: build-linux/cache)
  --engine NAME        podman or docker (default: podman if there, else docker)
  --jobs N             parallel compile jobs (default: all CPUs)
  --allow-unverified   build a copy that isn't the known retail disc
  --rebuild-image      build the toolchain image again
  -h, --help           this text
EOF
}

die() { echo "build.sh: $*" >&2; exit 1; }

repo=$(cd "$(dirname "$0")" && pwd)
disc="" format=appimage nodisc="" out="$repo/build-linux" cache="$repo/build-linux/cache"
engine="" jobs=$(nproc) unverified="" rebuild=""
while [ $# -gt 0 ]; do
    case "$1" in
        --disc) disc=${2:?--disc needs a path}; shift ;;
        --tgz) format=tgz ;;
        --no-disc) nodisc=--no-disc ;;
        --out) out=${2:?--out needs a folder}; shift ;;
        --cache) cache=${2:?--cache needs a folder}; shift ;;
        --engine) engine=${2:?--engine needs podman or docker}; shift ;;
        --jobs) jobs=${2:?--jobs needs a number}; shift ;;
        --allow-unverified) unverified=--allow-unverified ;;
        --rebuild-image) rebuild=1 ;;
        -h|--help) usage; exit 0 ;;
        *) usage >&2; die "unknown option: $1" ;;
    esac
    shift
done
[ -n "$disc" ] || { usage >&2; die "--disc is needed"; }
[ -e "$disc" ] || die "no such disc: $disc"
disc=$(realpath "$disc")

if [ -z "$engine" ]; then
    if command -v podman >/dev/null; then engine=podman
    elif command -v docker >/dev/null; then engine=docker
    else die "neither podman nor docker is installed"; fi
fi
command -v "$engine" >/dev/null || die "$engine is not installed"
case "$engine" in
    podman) user=(--userns=keep-id) ;;
    docker)
        # Rootless docker maps the container's root to you: run as that root,
        # so the build can write your folders. Rootful docker: run as you.
        if [[ $(docker info -f '{{.SecurityOptions}}' 2>/dev/null) == *rootless* ]]; then
            user=(--user 0:0)
        else
            user=(--user "$(id -u):$(id -g)")
        fi ;;
    *) die "--engine is podman or docker" ;;
esac

# The image is named by what it is built from, so a changed Containerfile
# (or Python package list, or patch) makes a new one.
cf="$repo/tools/linux/container/Containerfile"
tag=$(cat "$cf" "$repo/tools/requirements.txt" "$repo"/tools/linux/patches/*.patch | sha256sum | cut -c1-12)
image="localhost/bloodwake-build:$tag"
if [ -n "$rebuild" ] || ! "$engine" image inspect "$image" >/dev/null 2>&1; then
    echo "== The toolchain image ($image): once, with network (10 to 20 minutes)"
    "$engine" build -t "$image" -f "$cf" "$repo/tools"
fi

mkdir -p "$cache/home" "$out"
cache=$(realpath "$cache") out=$(realpath "$out")
# The version the build names itself with (git describe on this side: the
# container may not read the repository's git).
# The port's own tags first (linux-<upstream tag>), else upstream's.
version=$(git -C "$repo" describe --tags --match 'linux-*' --dirty 2>/dev/null \
          || git -C "$repo" describe --tags --always --dirty 2>/dev/null || true)
commit=$(git -C "$repo" rev-parse --short=12 HEAD 2>/dev/null || true)

if [ -d "$disc" ]; then
    disc_mount=(-v "$disc:/in/disc:ro,z") disc_in=/in/disc
else
    disc_mount=(-v "$disc:/in/$(basename "$disc"):ro,z") disc_in="/in/$(basename "$disc")"
fi
run=("$engine" run --rm "${user[@]}" -e HOME=/cache/home
     -e BW_BUILD_VERSION="$version" -e BW_BUILD_COMMIT="$commit"
     -e GIT_CONFIG_COUNT=1 -e GIT_CONFIG_KEY_0=safe.directory -e GIT_CONFIG_VALUE_0='*'
     -v "$repo:/src:ro,z" -v "$cache:/cache:z")
py=(python3 /src/tools/linux/build_linux.py)

# The toolkit upstream pins (tools/build_from_disc.py), fetched when it isn't
# here yet: a new release may pin another commit.
pin=$(sed -n 's/^TOOLKIT_COMMIT = "\([0-9a-f]*\)".*/\1/p' "$repo/tools/build_from_disc.py")
[ -n "$pin" ] || die "no TOOLKIT_COMMIT in tools/build_from_disc.py"
if [ ! -f "$cache/toolkit/xboxrecomp-$pin.zip" ]; then
    echo "== The toolkit (xboxrecomp at upstream's pinned commit): once, with network"
    "${run[@]}" "$image" "${py[@]}" fetch --work /cache
fi

echo "== The build (offline)"
"${run[@]}" --network=none "${disc_mount[@]}" -v "$out:/out:z" "$image" \
    "${py[@]}" build --disc "$disc_in" --work /cache --out /out --format "$format" \
    --jobs "$jobs" $nodisc $unverified
