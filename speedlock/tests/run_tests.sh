#!/bin/sh
# speedlock's arithmetic, resampler and follow of TE's undo on a computer (speedlock_core.h, the same text the pack
# compiles), then each planted mistake, which must fail:
#   sh speedlock/tests/run_tests.sh [TABLE.bin]
# TABLE.bin: TE's resampler table, 4,096 bytes read from your own unit's firmware (speedlock_test.cpp says where); keep
# it outside this repository. Without it the resampler's checks run on a stand-in table.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=$(mktemp -d)
c++ -O2 -std=c++17 -I "$HERE/.." -o "$WORK/speedlock_test" "$HERE/speedlock_test.cpp"
T=${1:-$WORK/none.bin}
"$WORK/speedlock_test" check "$T"
"$WORK/speedlock_test" recover
if "$WORK/speedlock_test" recover v5 > "$WORK/m.txt"; then echo "recover with speedlock 5's rule: NOT caught"; rm -rf "$WORK"; exit 1; fi
echo "recover with speedlock 5's rule: caught ($(tail -1 "$WORK/m.txt"))"
# mutate answers 0 when the planted mistake made the checks fail. Mistake 12 (a tape load not seen) is not caught by
# this model of TE's history (it never loads a tape after a lock), so it is not in the list: the emulator covers it.
for n in 2 3 4 6 9 10 13; do
  if ! "$WORK/speedlock_test" mutate "$T" $n > "$WORK/m.txt" 2>&1; then echo "mistake $n: NOT caught"; rm -rf "$WORK"; exit 1; fi
  echo "mistake $n: caught"
done
rm -rf "$WORK"
