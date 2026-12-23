#!/bin/sh
# Builds the ZScan PC renderer. Needs g++ (WinLibs on Windows) and a
# SquachWatch-CYD checkout for its sim shims: SQUACHWATCH=path/to/it.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
SW=${SQUACHWATCH:-$HERE/../../SquachWatch-CYD}
g++ -std=c++17 -O1 -Wall -Wno-unused-parameter -Wno-unused-function \
    -I"$HERE" -I"$SW/sim" -I"$HERE/../include" \
    -include "$HERE/zsim_shim.h" -include "$HERE/../include/cyd_user_setup.h" \
    -DFIRMWARE_VERSION='"1.1"' -DCYD=1 -DZS_SIM=1 -DZS_WIFIMAP=1 \
    "$HERE/zsim.cpp" "$HERE/wifimap_fake.cpp" "$HERE/../src/zs_ui.cpp" "$HERE/../src/zs_settings.cpp" "$HERE/../src/places.cpp" \
    -o "$HERE/zsim.exe"
echo "built $HERE/zsim.exe"
