#!/bin/sh
# Build the BadgeCade app: BadgeCade.3dsx and BadgeCade.cia (devkitPro's devkitarm image, makerom,
# bannertool), plus the little updater it carries inside (romfs/updater.cia).
#   ./bump-version.sh patch|minor|major; ./build.sh
#   Version is major.minor.patch: major resets minor and patch; minor resets patch.
set -e
cd "$(dirname "$0")"
VERSION=${1:-$(sed -n 's/^APP_VERSION ?= //p' Makefile)}
case "$VERSION" in
  *[!0-9.]*|.*|*..*|*.) echo "Version must be major.minor.patch (for example 1.0.13): $VERSION" >&2; exit 1 ;;
esac
OLD_IFS=$IFS
IFS=.
set -- $VERSION
IFS=$OLD_IFS
if [ "$#" -ne 3 ]; then echo "Version must be major.minor.patch (for example 1.0.13): $VERSION" >&2; exit 1; fi
MAJOR=$1; MINOR=$2; MICRO=$3
if [ "$MAJOR" -gt 63 ] || [ "$MINOR" -gt 63 ] || [ "$MICRO" -gt 15 ]; then
  echo "3DS title versions allow major/minor 0-63 and patch 0-15: $VERSION" >&2
  exit 1
fi
TITLE_VERSION=$(( (MAJOR << 10) | (MINOR << 4) | MICRO ))
T=${TOOLS_3DS:-/opt/badgecade/tools-3ds}  # makerom/makerom and bannertool/bannertool-1.2.3-linux/bannertool
BT=$T/bannertool/bannertool-1.2.3-linux/bannertool
mkdir -p build-meta
# The animated HOME Menu banner (tools/make_banner.py makes meta/banner.cgfx): refuse one
# HOME Menu would freeze on (data not 128-byte aligned, as in 1.1.0-1.4.0) or spin.
python3 tools/make_banner.py --check meta/banner.cgfx
$BT makebanner -ci meta/banner.cgfx -a meta/banner.wav -o build-meta/banner.bnr
$BT makesmdh -s "BadgeCade" -l "BadgeCade setup and helper" -p "BadgeCade" -i meta/icon.png -f visible,allow3d,extendedbanner -o build-meta/icon.icn
# the app's icon also in its romfs: it makes its SpotPass extdata with it (source/notify.c)
mkdir -p romfs
cp build-meta/icon.icn romfs/icon.smdh
# Keep the temporary installer off the HOME Menu; it is only launched by the app during updates.
$BT makesmdh -s "BadgeCade updater" -l "Updates the BadgeCade app" -p "BadgeCade" -i meta/icon.png -o build-meta/updater-icon.icn
# 1. the updater (its own title: it replaces the app while the app is closed)
docker run --rm -v "$PWD":/src -w /src -e EXTRA_CFLAGS="${EXTRA_CFLAGS:-}" devkitpro/devkitarm sh -c 'make -f Makefile.updater clean >/dev/null; make -f Makefile.updater -j4 APP_VERSION=updater EXTRA_CFLAGS="$EXTRA_CFLAGS" && chown -R 0:0 /src'
mkdir -p romfs
# The updater's version follows only the updater itself (its code and files), not the app's: the app skips
# reinstalling an updater that is already there in this version (it took ~20 s of every update on a 3DS)
UPDATER_VERSION=$(( 0x$(cat updater/* Makefile.updater meta/updater.rsf meta/icon.png build-meta/banner.bnr | sha256sum | cut -c1-4) | 1 ))
$T/makerom/makerom -f cia -o romfs/updater.cia -elf BadgeCadeUpdater.elf -rsf meta/updater.rsf -icon build-meta/updater-icon.icn -banner build-meta/banner.bnr \
  -exefslogo -target t -ver "$UPDATER_VERSION"
python3 tools/set_title_version.py "$UPDATER_VERSION" romfs/updater.cia
# 2. the app (a clean build every time: the version is compiled into several files)
docker run --rm -v "$PWD":/src -w /src -e APP_VERSION="$VERSION" -e UNSTABLE="${UNSTABLE:-0}" -e EXTRA_CFLAGS="${EXTRA_CFLAGS:-}" devkitpro/devkitarm sh -c 'make clean >/dev/null; make -j4 APP_VERSION=$APP_VERSION UNSTABLE=$UNSTABLE EXTRA_CFLAGS="$EXTRA_CFLAGS" && chown -R 0:0 /src'
$T/makerom/makerom -f cia -o BadgeCade.cia -elf BadgeCade.elf -rsf meta/app.rsf -icon build-meta/icon.icn -banner build-meta/banner.bnr \
  -exefslogo -target t -ver "$TITLE_VERSION"
# Makerom 0.19.0 ignores the minor component of -ver. Write the packed title
# version into each CIA's TMD, then verify it before shipping. This changes only
# the metadata field used by AM for update ordering; content hashes are untouched.
python3 tools/set_title_version.py "$TITLE_VERSION" BadgeCade.cia
ls -la BadgeCade.3dsx BadgeCade.cia romfs/updater.cia
