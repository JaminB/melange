#!/bin/bash
# LocalNet pair: odd turns jetpack, even turns jetpack + parachute, posts on the owner
S=C:/Users/Jamin/AppData/Local/Temp/claude/s/343997517918/scratchpad/ai/re-flight; TAG=$1; OUT=$S/runs/net-$TAG; mkdir -p $OUT
PT=C:/Users/Jamin/Desktop/melange-wt-playtest/tools/playtest/pt.mjs; F=C:/Users/Jamin/Desktop/melange-wt-m21-re-flight/tools/re-flight
BUILD=$S/dist-va-reflight; FOLD="C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace"
j() { node -e "const s=require('fs').readFileSync(0,'utf8').trim().split('\n').pop();let j;try{j=JSON.parse(s)}catch(e){console.log('');process.exit(0)};const v=eval(process.argv[1]);console.log(typeof v==='object'?JSON.stringify(v):v)" "$1"; }
log() { echo "[$(date -u +%H:%M:%S)] $*"; }
end=$((SECONDS+14000)); L=""
while [ $SECONDS -lt $end ]; do
 R=$(node $PT lease --pair --wait 3600 --agent re-flight --purpose "re-flight LocalNet: jetpack + parachute by owner posts" --guards on,matchStarted,allowKills,freezeSec=200 --max-minutes 40 --timeout 540 2>/dev/null | tail -1)
 L=$(echo "$R" | j "j.ok?j.lease.id:''"); [ -n "$L" ] && break
done
[ -n "$L" ] || { log NOLEASE; exit 1; }
set -- $(echo "$R" | j "(j.lease.pair||j.lease.insts).join(' ')"); H=$1; J=$2; log "LEASE $L $H $J"; echo "$L $H $J" > $OUT/lease.txt
trap 'node $PT release --lease $L >/dev/null 2>&1; log RELEASED' EXIT
D=$(node $PT deploy --lease $L --build $BUILD --version "Melange 0.20.0" --mods "va-probe=C:/Users/Jamin/Desktop/melange-private/testmods/va-probe,va-kit=$S/kit-net,foldspace=$FOLD" --only va-probe,va-kit,foldspace --exempt va-probe --ini Testing.Enabled=1 --ini Wormsign.Record=0 --ini Rules.Dir=Melange/rules-re-flight --timeout 400 2>/dev/null | tail -1); log "deploy $(echo $D | cut -c1-200)"
[ "$(echo "$D" | j j.ok)" = true ] || exit 1
Fl=$(node $PT flow localnet --lease $L --run-id re-flight-$TAG --timeout 580 2>$OUT/flow.err | tail -1); log "flow $(echo $Fl | cut -c1-300)"
[ "$(echo "$Fl" | j j.ok)" = true ] || exit 1
A=0
for n in 1 2 3 4; do
 W=$(node $PT turn wait --lease $L --after $A --sec 150 --timeout 170 2>/dev/null | tail -1); X=$(echo "$W" | j j.local); T=$(echo "$W" | j j.turn)
 log "turn $T local $X $(echo $W | cut -c1-120)"; [ -n "$X" ] || break
 case $n in 1|3) Q="va.seq Input.FireUtil:1000@0,Input.Jetpack.Forward:600@300,Input.MoveLeft:500@400";; *) Q="va.seq Input.FireUtil:1000@0,Input.FireUtil:100@1900,Input.MoveLeft:1500@2600";; esac
 sleep 1; node $F/drv.mjs $L $X seq "$Q" | cut -c1-200; [ $n = 2 ] && { sleep 3; for I in $H $J; do node $PT grab --lease $L --inst $I --label re-flight-net$n-$I >/dev/null 2>&1; done; }
 for I in $H $J; do node $PT turn settle --lease $L --inst $I --turn $T --sec 120 --timeout 130 2>/dev/null | tail -1 | cut -c1-150; done
 A=$T
done
node $PT desync --lease $L --turns 3 --exempt va-probe > $OUT/desync.json 2>/dev/null; log "DESYNC $(tail -1 $OUT/desync.json | cut -c1-900)"
for I in $H $J; do cp C:/Users/Jamin/Desktop/WUMFix/testenv/$I/Melange/Melange.log $OUT/Melange-$I.log; done
node $PT collect --lease $L --scenario re-flight-$TAG --worktree C:/Users/Jamin/Desktop/melange-wt-m21-re-flight > $OUT/collect.json 2>/dev/null; log "collect $(tail -1 $OUT/collect.json | cut -c1-200)"
log NETDONE
