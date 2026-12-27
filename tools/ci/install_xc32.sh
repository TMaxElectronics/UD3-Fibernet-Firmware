#!/bin/sh
# Installs what the firmware build needs on a Linux build machine (GitHub Actions, see .github/workflows/build.yml):
# the XC32 compiler in its free mode and the device family pack, both from Microchip's public download sites, at the
# versions nbproject/configurations.xml asks for. No MPLAB X, no account, no licence file.
#
#   sudo sh tools/ci/install_xc32.sh <folder>      gives <folder>/xc32 and <folder>/dfp
#
# Downloads about 490 MB, needs about 8 GB while it runs, about 2.5 GB remain. Installing the compiler means accepting
# Microchip's licence agreement (it is in <folder>/xc32/MPLAB_XC32_Compiler_License.txt).
set -eu

XC32_URL=https://ww1.microchip.com/downloads/en/DeviceDoc/xc32-v2.41-full-install-linux-installer.run
XC32_SHA256=cf57d60654ce4c635031b7325476a30c4108c226e651d9f488d152d94e424adb
DFP_URL=https://packs.download.microchip.com/Microchip.PIC32MX_DFP.1.1.215.atpack
DFP_SHA256=4db1e989f852f60bda58bb3347192f7aa4616d933d6ab0b4b64e310052e60974
DEVICE=32MX270F256B

DEST=${1:?folder to install into}
mkdir -p "$DEST"
DEST=$(cd "$DEST" && pwd -P)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

fetch() {
    curl -fsSL --retry 3 -o "$2" "$1"
    echo "$3  $2" | sha256sum -c -
}

fetch "$DFP_URL" "$TMP/dfp.zip" "$DFP_SHA256"
mkdir -p "$DEST/dfp"
python3 -I -m zipfile -e "$TMP/dfp.zip" "$DEST/dfp"

fetch "$XC32_URL" "$TMP/xc32.run" "$XC32_SHA256"
chmod +x "$TMP/xc32.run"
# --netservername is required by the installer even in free mode, where it is not used
"$TMP/xc32.run" --mode unattended --unattendedmodeui none --netservername localhost --LicenseType FreeMode \
    --ModifyAll 0 --prefix "$DEST/xc32"

# 7.3 GB are too much for the build cache: leave out the other processor families, the documentation and the files of
# the other devices (this one's come from the pack; the linker still wants processor.o from here)
cd "$DEST/xc32"
rm -rf pic32c lib/gcc/pic32c docs examples pic32-libs
find pic32mx/include/proc -mindepth 1 ! -name 'ppic32*.h' -delete
find pic32mx/lib/proc -mindepth 1 -maxdepth 1 ! -name "$DEVICE" -exec rm -rf {} +
bin/xc32-gcc --version | head -n 1
