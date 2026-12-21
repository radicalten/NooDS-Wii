#!/bin/bash
# usage: run2.sh <dol> [max_wall_s=900] [tail_lines=6]
# Stops early when: DONE seen, game exited (HCI_CMD_DISCONNECT), no progress for STALL_S (default 120s),
# Dolphin died, or max_wall_s reached. Always kills Dolphin by PID.
H=${HARNESS_DIR:?set HARNESS_DIR to the harness folder}; export MTOOLS_SKIP_CHECK=1
DOLPHIN=${DOLPHIN_NOGUI:?set DOLPHIN_NOGUI to the patched dolphin-emu-nogui binary}
NM=${NM:-/opt/devkitpro/devkitPPC/bin/powerpc-eabi-nm}
DOL=$1; T=${2:-900}; STALL_S=${STALL_S:-120}
[ -f "$DOL" ] || { echo "no such dol: $DOL"; exit 2; }
rm -f $H/bench_out.txt $H/o.log
E=${DOL%.dol}.elf
[ -f "$E" ] || { echo "no elf next to dol: $E"; exit 2; }
g(){ $NM -C "$E" | awk -v n="$1" '{ if ($3==n) print $1 }'; }
CUR=$(g "NoodsTestHarness::currentFrame"); MAX=$(g "NoodsTestHarness::maxFrames")
[ -n "$CUR" ] && [ -n "$MAX" ] || { echo "symbols not found in $E"; exit 2; }
printf "CUR=0x%s\nMAX=0x%s\nOOMREQ=0x%s\nOOMWHAT=0x%s\nOOMA1=0x%s\nOOMA2=0x%s\nHU=0x%s\nHA=0x%s\nHF=0x%s\nA2F=0x%s\nA2H=0x%s\nA2L=0x%s\nA1H=0x%s\nA1L=0x%s\nACC=0x%s\nPOOLP=0x%s\nPOOLW=0x%s\nBT9=0x%s\nEVC=0x%s\n" $CUR $MAX "$(g g_oomReq)" "$(g g_oomWhat)" "$(g g_oomA1)" "$(g g_oomA2)" "$(g g_heapUsed)" "$(g g_heapArena)" "$(g g_heapFree)" "$(g g_a2Free)" "$(g g_a2Hi)" "$(g g_a2Lo)" "$(g g_a1Hi)" "$(g g_a1Lo)" "$(g NoodsTestHarness::accumFrameUs)" "$(g ArmPpcJit::codePool)" "$(g ArmPpcJit::poolWordsUsed)" "$(g ArmPpcJit::blockTable)" "$(g g_evCnt)" > $H/syms.py
"$DOLPHIN" -u $H/udir -v OGL --script $H/bench.py -e "$DOL" > $H/o.log 2>&1 &
P=$!; start=$(date +%s); lastsz=-1; lastchg=$start; why="max wall ${T}s"
while :; do
  sleep 2; now=$(date +%s)
  grep -q DONE $H/bench_out.txt 2>/dev/null && { why=done; break; }
  grep -aq HCI_CMD_DISCONNECT $H/o.log 2>/dev/null && { why="GAME EXITED (see OOM probe)"; break; }
  kill -0 $P 2>/dev/null || { why="dolphin died"; break; }
  sz=$(stat -f %z $H/bench_out.txt 2>/dev/null || echo 0)
  [ "$sz" != "$lastsz" ] && { lastsz=$sz; lastchg=$now; }
  [ $((now-lastchg)) -ge $STALL_S ] && { why="no progress ${STALL_S}s"; break; }
  [ $((now-start)) -ge $T ] && break
done
kill $P 2>/dev/null; sleep 1; kill -9 $P 2>/dev/null
echo "== ended: $why after $((now-start))s"
tail -${3:-6} $H/bench_out.txt 2>/dev/null
for p in $(pgrep -f "^$DOLPHIN"); do echo "leftover $p"; kill -9 $p; done
