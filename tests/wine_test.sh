#!/bin/bash
# tests/wine_test.sh <work dir with fixture> <avatar.vrm> <new game dir>
R=$(cd "$(dirname "$0")/.." && pwd); G=$3; mkdir -p "$G/data" "$G/VRoidAvatar"; cp -r "$1/chara" "$1/chara_common" "$G/data/"; cp "$R/build/YakuzaKiwami.exe" "$R/build/dinput8.dll" "$G/"; [ -f "$2" ] && cp "$2" "$G/VRoidAvatar/"
cd "$G"; md5sum data/chara_common/* data/chara/w64/adv/*/* > before; for i in 1 2; do echo "-- run $i"; env -i HOME="$HOME" PATH=/usr/bin:/bin WINEPREFIX="$WINEPREFIX" WINEDEBUG=-all WINEDLLOVERRIDES="dinput8=n,b;mscoree,mshtml=" timeout 50 wine YakuzaKiwami.exe 2>/dev/null | tr -d '\r'; done
md5sum --quiet -c before && echo "game files untouched"; cmp got_other.par data/chara/w64/adv/c_cm_other/mesh.par && echo "other characters unchanged"; cat VRoidAvatar/log.txt; find VRoidAvatar/cache -type f | xargs ls -s
