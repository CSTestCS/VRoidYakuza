#!/bin/bash
# tests/run.sh <yk_gmd_io checkout> <avatar.vrm> <workdir>   Runs every format variant in parallel.
R=$(cd "$(dirname "$0")/.." && pwd); Y=$1; V=$2; W=$3
one() { n=$1; shift; mkdir -p "$W/$n"; ( python3 "$R/tests/fixture.py" "$W/$n" "$@" && "$R/build/convert_test" "$V" "$W/$n/chara_common/bone.par" "$W/$n" "$W/$n/chara/w64/adv/c_cm_kiryu/mesh.par" && timeout 100 python3 -W ignore "$R/tests/check.py" "$Y" "$W/$n" "$W/$n/out0.par" "$P" ) > "$W/$n/log" 2>&1 && echo "PASS $n $(tail -1 "$W/$n/log")" || { echo "FAIL $n"; tail -5 "$W/$n/log"; }; }
P="$W/preview.png" one be left=1 fwd=1 &
P=- one le_v2 be=0 ver=2 left=-1 fwd=1 & P=- one bothbe vbe=1 left=1 fwd=-1 ver=0 & P=- one rotated rot=1 left=-1 fwd=-1 &
wait
