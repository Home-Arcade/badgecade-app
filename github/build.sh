#!/bin/sh
# github/build.sh: BadgeCade-github.cia, the CIA people download from GitHub (github/main.c). Everything in it comes from
# this repository: the starter, the updater, and a plain icon and banner. Its version is 0.0.1, so any normal BadgeCade
# goes over it. Needs Docker, makerom and bannertool.
set -eu
cd "$(dirname "$0")/.."
T=${TOOLS_3DS:-/opt/badgecade/tools-3ds}  # makerom/makerom and bannertool/bannertool-1.2.3-linux/bannertool
BT=$T/bannertool/bannertool-1.2.3-linux/bannertool
B=build-github
rm -rf $B; mkdir -p $B/romfs
$BT makebanner -i meta/github/banner.png -a meta/github/banner.wav -o $B/banner.bnr
$BT makesmdh -s "BadgeCade" -l "BadgeCade setup and helper" -p "BadgeCade" -i meta/github/icon.png -f visible,allow3d -o $B/icon.icn
$BT makesmdh -s "BadgeCade updater" -l "Updates the BadgeCade app" -p "BadgeCade" -i meta/github/icon.png -o $B/updater.icn
docker run --rm -v "$PWD":/src -w /src "${DEVKIT:-devkitpro/devkitarm}" sh -c '
  set -e; make -f Makefile.updater clean >/dev/null; make -f Makefile.updater -j4 APP_VERSION=updater ICON=meta/github/icon.png >/dev/null
  mv BadgeCadeUpdater.elf build-github/updater.elf; make -f Makefile.updater clean >/dev/null
  P=$DEVKITPRO; A="-march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft"
  $DEVKITARM/bin/arm-none-eabi-gcc $A -O2 -Wall -Werror -mword-relocations -ffunction-sections -D__3DS__ -DAPP_VERSION=\"0.0.1\" -DAPP_UNSTABLE=0 \
    -Isource -I$P/libctru/include -I$P/portlibs/3ds/include github/main.c source/update.c source/log.c -specs=3dsx.specs -Wl,--gc-sections \
    -L$P/libctru/lib -L$P/portlibs/3ds/lib -lmbedcrypto -lctru -lm -o build-github/starter.elf
  chown -R 0:0 /src'
$T/makerom/makerom -f cia -o $B/romfs/updater.cia -elf $B/updater.elf -rsf meta/updater.rsf -icon $B/updater.icn -banner $B/banner.bnr -exefslogo -target t -ver 1
python3 tools/set_title_version.py 1 $B/romfs/updater.cia
sed 's#RootPath .*#RootPath                : build-github/romfs#' meta/app.rsf > $B/app.rsf
$T/makerom/makerom -f cia -o BadgeCade-github.cia -elf $B/starter.elf -rsf $B/app.rsf -icon $B/icon.icn -banner $B/banner.bnr -exefslogo -target t -ver 1
python3 tools/set_title_version.py 1 BadgeCade-github.cia
ls -l BadgeCade-github.cia
