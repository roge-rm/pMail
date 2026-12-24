#!/bin/sh
# Sets up the Windows CE 2.0 SH3 toolchain for `make CE=1`: the WCE200 SH compiler and
# linker from eMbedded Visual Tools 3.0 (disc 1) and the H/PC 2000 SDK headers (disc 2),
# pulled straight out of the ISOs into their own Wine prefix. No installer, so no CD key.
set -e
DL=${CE_DL:-/mnt/scratch/pMail/dl/evc3}
PREFIX=${CE_PREFIX:-/mnt/scratch/pMail/wine-evc3}
T=$PREFIX/drive_c/evc3
URL=https://archive.org/download/embedvt-3

mkdir -p "$DL"
for n in 1 2; do
    [ -s "$DL/EMBEDVT3_CD$n.iso" ] || curl -L -o "$DL/EMBEDVT3_CD$n.iso" "$URL/EMBEDVT3_CD$n.iso"
done
mkdir -p "$T"
7z x -y -o"$T/cd1" "$DL/EMBEDVT3_CD1.iso" 'WCE/WCE200/*' >/dev/null
# LINK's disassembler DLL needs the VC 5 C++ runtime, which is on the same disc.
7z e -y -o"$T/cd1/WCE/WCE200/BIN" "$DL/EMBEDVT3_CD1.iso" OS/SYSTEM/MSVCP50.DLL >/dev/null
7z x -y -o"$T/cd2" "$DL/EMBEDVT3_CD2.iso" 'HPC30SDK/INCLUDE/*' >/dev/null
# CabWiz and MAKECAB for `make CE=1 cab`.
7z x -y -o"$T/cd2" "$DL/EMBEDVT3_CD2.iso" 'HPC30SDK/APPINST/*' >/dev/null
WINEPREFIX=$PREFIX WINEDEBUG=-all wineboot -i >/dev/null 2>&1
WINEPREFIX=$PREFIX WINEDEBUG=-all wine 'C:\evc3\cd1\WCE\WCE200\BIN\SHCL.EXE' 2>&1 | head -1
# The ARM build for Pocket PC 2003 to WM 6.5 and H/PC 2000 (`make WM=1`, `make HPC=1`):
# the WCE300 ARM compiler (disc 1) and the Pocket PC SDK's headers, ARM libraries and
# CabWiz (disc 2). H/PC 2000 uses the H/PC 2000 headers above with the Pocket PC ARM
# libraries, as that SDK has none for ARM.
7z x -y -o"$T" "$DL/EMBEDVT3_CD1.iso" 'WCE/WCE300/BIN/*' >/dev/null
7z e -y -o"$T/WCE/WCE300/BIN" "$DL/EMBEDVT3_CD1.iso" OS/SYSTEM/MSVCP50.DLL >/dev/null
7z x -y -o"$T" "$DL/EMBEDVT3_CD2.iso" 'POCKTSDK/PROGRAM FILES/INCLUDE/*' \
    'POCKTSDK/PROGRAM FILES/LIB/ARM/*' \
    'POCKTSDK/PROGRAM FILES/SUPPORT/ACTIVESYNCSDK/WINDOWS CE APPLICATION INSTALLATION/CABWIZ/*' >/dev/null
WINEPREFIX=$PREFIX WINEDEBUG=-all wine 'C:\evc3\WCE\WCE300\BIN\CLARM.EXE' 2>&1 | head -1
