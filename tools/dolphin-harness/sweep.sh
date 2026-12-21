#!/bin/bash
# usage: sweep.sh <name> [make vars...]   builds G2_SCRIPTED_INPUT=1 variant, runs 2 times, prints core ms/f for f1400-2000
H=${HARNESS_DIR:?}; R=${NOODS_DIR:?}; export DEVKITPRO=/opt/devkitpro MTOOLS_SKIP_CHECK=1
name=$1; shift
cd $R && make -j8 G2_SCRIPTED_INPUT=1 EXTRA_DEFS="-DSWEEP_${name}=1" "$@" > $H/variants/$name.build.log 2>&1 || { echo "$name: BUILD FAILED"; exit 1; }
cp $R/NooDS-Wii.dol $H/variants/$name.dol; cp $R/NooDS-Wii.elf $H/variants/$name.elf
cd $H
printf 'sd:/mkds.nds\nFPS_LIMITER=0\nMAX_FRAMES=2200\nNO_CKPT_HASH=1\nTHREADED_3D=0\nINPUT_A_REPEAT_FROM=300\nINPUT_A_REPEAT_TO=3200\n' > autoboot.txt; mcopy -o -i sd5.raw autoboot.txt ::/autoboot.txt
for i in 1 2; do
  ./run2.sh $H/variants/$name.dol 600 1 > /dev/null
  echo -n "$name run$i: "; python3 -I $R/tools/dolphin-harness/analyze.py bench_out.txt 1150 1500 1400 2150 | tr '\n' ' '
done

# determinism check against base: combined hashes at checkpoints
printf 'sd:/mkds.nds\nFPS_LIMITER=0\nMAX_FRAMES=3200\nCHECKPOINTS=600,1000,1400,1600,2000,2400,3200\nTHREADED_3D=0\nINPUT_A_REPEAT_FROM=300\nINPUT_A_REPEAT_TO=3200\n' > autoboot.txt; mcopy -o -i sd5.raw autoboot.txt ::/autoboot.txt; mdel -i sd5.raw ::/g2_state.log 2>/dev/null
./run2.sh $H/variants/$name.dol 600 1 > /dev/null 2>&1; mcopy -o -i sd5.raw ::/g2_state.log g2_$name.log 2>/dev/null
echo "$name hashes: $(grep -a FB_HASH g2_$name.log | sed 's/.*combined=//' | cut -c1-6 | tr '\n' ' ')"
