#!/usr/bin/env bash
# Older Linux base for the AppImage (docs/appimage.md, section
# "Older base"): Ubuntu 22.04 (glibc 2.35) as a folder, without sudo and
# without a container service — bubblewrap with its own user namespace
# (root only inside it).
#
#   bash tools/buildroot.sh build            create/update the base for building, path on stdout
#   bash tools/buildroot.sh run              slim base for checking (python3, curl, libasound2)
#   bash tools/buildroot.sh exec <kind> [--bind <path>]... -- <command>...
#                                            command in the base (network and /dev as outside)
#
# Location: ${UNIDAW_BUILDROOT:-~/.cache/dawd-buildroot}/ubuntu-22.04-<kind>
# (build ~0.8 GB, run ~0.1 GB). A second run changes nothing as long as
# the package list does not change.
set -euo pipefail

BASE_TAR=ubuntu-base-22.04.5-base-amd64.tar.gz
BASE_URL="https://cdimage.ubuntu.com/ubuntu-base/releases/22.04/release/$BASE_TAR"
BASE_SHA256=242cd8898b33ea806ef5f13b1076ed7c76f9f989d18384452f7166692438ff1a
STORE="${UNIDAW_BUILDROOT:-$HOME/.cache/dawd-buildroot}"

# g++-12: C++20 for dawd and JUCE 8; headers for JUCE (ALSA, JACK, X11,
# Freetype); git/dpkg/mksquashfs/curl for tools/build_appimage.sh
BUILD_PKGS="g++-12 gcc-12 make cmake git ca-certificates curl squashfs-tools binutils pkg-config file
libasound2-dev libjack-jackd2-dev libfreetype-dev libfontconfig1-dev libx11-dev libxrandr-dev
libxinerama-dev libxext-dev libxcursor-dev libxcomposite-dev"
# what tests/check_appimage.sh and the starter need on the target system;
# the AppImage brings everything else
RUN_PKGS="python3 curl libasound2"

die () { echo "buildroot: $*" >&2; exit 1; }
command -v bwrap >/dev/null || die "bwrap missing (package bubblewrap)"

# in_root <folder> [bwrap-options...] -- <command>...
in_root () {
    local root="$1"; shift
    local opts=()
    while [ "$1" != "--" ]; do opts+=("$1"); shift; done
    shift
    bwrap --unshare-user --uid 0 --gid 0 --bind "$root" / --dev /dev --proc /proc --tmpfs /tmp \
        --ro-bind /etc/resolv.conf /etc/resolv.conf --die-with-parent \
        --clearenv --setenv HOME /root --setenv PATH /usr/sbin:/usr/bin:/sbin:/bin \
        --setenv DEBIAN_FRONTEND noninteractive --setenv LANG C.UTF-8 \
        "${opts[@]}" "$@"
}

prepare () {   # prepare <kind> <packages>
    local root="$STORE/ubuntu-22.04-$1" pkgs
    pkgs="$(echo $2)"
    if [ -f "$root/.dawd-buildroot" ] && [ "$(cat "$root/.dawd-buildroot")" = "$pkgs" ]; then
        echo "$root"; return
    fi
    if [ ! -x "$root/usr/bin/apt-get" ]; then
        mkdir -p "$STORE/dl"
        if ! echo "$BASE_SHA256  $STORE/dl/$BASE_TAR" | sha256sum -c --quiet - 2>/dev/null; then
            curl -fsSL -o "$STORE/dl/$BASE_TAR.part" "$BASE_URL"
            echo "$BASE_SHA256  $STORE/dl/$BASE_TAR.part" | sha256sum -c --quiet - \
                || { rm -f "$STORE/dl/$BASE_TAR.part"; die "$BASE_TAR: SHA-256 does not match"; }
            mv "$STORE/dl/$BASE_TAR.part" "$STORE/dl/$BASE_TAR"
        fi
        rm -rf "$root.part"
        mkdir -p "$root.part"
        tar -xzf "$STORE/dl/$BASE_TAR" -C "$root.part" --exclude='dev/*'
        # apt runs as root in the namespace; its switch to _apt does not work there
        echo 'APT::Sandbox::User "root";' > "$root.part/etc/apt/apt.conf.d/00dawd-sandbox"
        mv "$root.part" "$root"
    fi
    # dpkg cannot chown to other users in the namespace (log file of
    # apt): the warning is harmless; an aborted run is finished with
    # --configure -a
    in_root "$root" -- /bin/bash -c "apt-get update -qq && apt-get install -y -qq --no-install-recommends $pkgs >/dev/null \
        || dpkg --configure -a; apt-get install -y -qq --no-install-recommends $pkgs >/dev/null; apt-get clean" >&2
    in_root "$root" -- /usr/bin/dpkg -s $pkgs >/dev/null || die "packages missing in $root"
    echo "$pkgs" > "$root/.dawd-buildroot"
    echo "$root"
}

case "${1:-}" in
    build) prepare build "$BUILD_PKGS" ;;
    run)   prepare run "$RUN_PKGS" ;;
    exec)
        kind="${2:-}"; shift 2 || die "usage: exec build|run [--bind <path>]... -- <command>"
        case "$kind" in
            build) root="$(prepare build "$BUILD_PKGS")" ;;
            run)   root="$(prepare run "$RUN_PKGS")" ;;
            *) die "usage: exec build|run [--bind <path>]... -- <command>" ;;
        esac
        binds=()
        while [ $# -gt 0 ] && [ "$1" != "--" ]; do
            [ "$1" = "--bind" ] && [ -n "${2:-}" ] || die "usage: exec build|run [--bind <path>]... -- <command>"
            binds+=(--bind "$2" "$2"); shift 2
        done
        [ "${1:-}" = "--" ] || die "usage: exec build|run [--bind <path>]... -- <command>"
        shift
        in_root "$root" "${binds[@]}" -- "$@" ;;
    *) die "usage: buildroot.sh build|run|exec" ;;
esac
