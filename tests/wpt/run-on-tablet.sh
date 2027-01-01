# run-on-tablet.sh DIR PARTSIZE : runs DIR/list.txt (test and reference address per line) on the tablet itself,
# in parts, and survives crashes and hangs; DIR/base.txt = tests that passed before (run again if they fail)
W=$1; PART=$2; D=/media/internal/.netsurf; L=$D/netsurf.log; A=palm://com.palm.applicationManager
say() { echo "$(date '+%m-%d %H:%M:%S') $*" >> $W/progress.txt; }
closeall() {
  for q in $(luna-send -n 1 $A/running '{}' </dev/null 2>/dev/null | grep -o '"com.radsurf.browser", "processid": "[0-9]*"' | grep -o '[0-9]*"$' | tr -d '"'); do
    luna-send -n 1 $A/close "{\"processId\":\"$q\"}" </dev/null >/dev/null 2>&1; done
  for i in 1 2 3 4 5 6; do pidof netsurf >/dev/null || break; sleep 1; done
  p=$(pidof netsurf); [ -n "$p" ] && kill -9 $p; sleep 1; }
screen() { luna-send -n 1 palm://com.palm.display/control/setState '{"state":"on"}' </dev/null >/dev/null 2>&1; luna-send -n 1 palm://com.palm.display/control/setState '{"state":"unlock"}' </dev/null >/dev/null 2>&1; }
server() { wget -q -O /dev/null http://127.0.0.1:8034/css/reference/ref-filled-green-100px-square.xht && return
  for p in $(pidof node); do grep -q wptsrv /proc/$p/cmdline && kill $p; done
  (nohup node /media/internal/wptsrv.js /media/internal/.wpt 8034 >/dev/null 2>&1 </dev/null &); sleep 3; say "server started"; }
# pass IN OUT : every pair of IN gets exactly one line in OUT
pass() {
  IN=$1; OUT=$2; N=$(wc -l < $IN); at=1; : > $OUT; bad=0; small=0
  while [ $at -le $N ]; do
    [ -e $W/stop ] && { say stopped; return 1; }
    server; closeall; rm -f $L $D/inject
    size=$PART; [ $small -gt 0 ] && { size=1; small=$((small-1)); }
    sed -n "$at,$((at+size-1))p" $IN > $D/rt.txt; n=$(wc -l < $D/rt.txt)
    screen; luna-send -n 1 $A/launch '{"id":"com.radsurf.browser"}' </dev/null >/dev/null 2>&1
    sleep 7
    printf 'js setPref enableJavascript true\nsleep 500\nreftests /media/internal/.netsurf/rt.txt\n' > $D/inject.tmp; mv $D/inject.tmp $D/inject
    last=-1; still=0; why=; pid=$(pidof netsurf); : > $W/part.txt
    while :; do
      [ $size = 1 ] && sleep 1 || sleep 4
      grep '^REFTEST ' $L > $W/new.txt 2>/dev/null
      [ "$(pidof netsurf)" != "$pid" ] && { why=CRASH; break; }
      mv $W/new.txt $W/part.txt; c=$(wc -l < $W/part.txt)
      grep -q '^REFTEST END' $W/part.txt && break
      if [ $c = $last ]; then still=$((still+1)); else still=0; last=$c; fi
      [ $((still % 4)) = 3 ] && screen
      [ $still -ge $((size == 1 ? 40 : 15)) ] && { why=HANG; break; }
      tick=$((tick+1)); [ $((tick % 5)) = 0 ] && screen
    done
    grep '^REFTEST \(PASS\|FAIL\|TIMEOUT\)' $W/part.txt > $W/good.txt; c=$(wc -l < $W/good.txt)
    cat $W/good.txt >> $OUT; at=$((at+c))
    if [ -n "$why" ]; then
      # after a crash go one by one for a while: that names the test
      if [ $why = CRASH ] && [ $size != 1 ]; then small=8; say "crash near $at, going one by one"
      elif [ $c = 0 ] && [ $bad -lt 2 ]; then bad=$((bad+1)); say "$why before any result at $at, try $bad"
      else bad=0; u=$(sed -n ${at}p $IN | awk '{print $1}'); echo "REFTEST $why 0 $u" >> $OUT; say "$why $u"; tail -60 $D/netsurf.crash.log > $W/log-$at.txt 2>/dev/null; at=$((at+1)); fi
    else bad=0; fi
    say "$OUT $((at-1))/$N pass $(grep -c ' PASS ' $OUT) battery $(cat /sys/devices/i2c-3/3-0031/getpercent)% mem $(awk '/MemFree/{print $2}' /proc/meminfo)"
  done; }
again() { grep "REFTEST \($1\)" $2 | awk '{print $4}' > $W/names.txt; awk 'NR==FNR{w[$1]=1;next} ($1 in w)' $W/names.txt $W/list.txt; }
say start; tick=0; touch $D/debug-inject
pass $W/list.txt $W/r1.txt && { again 'TIMEOUT\|CRASH\|HANG' $W/r1.txt > $W/l2.txt; grep 'REFTEST FAIL' $W/r1.txt | awk '{print $4}' > $W/f.txt; awk 'NR==FNR{b[$1]=1;next} ($1 in b)' $W/base.txt $W/f.txt > $W/f2.txt; awk 'NR==FNR{w[$1]=1;next} ($1 in w)' $W/f2.txt $W/list.txt >> $W/l2.txt; pass $W/l2.txt $W/r2.txt; } && {
again 'TIMEOUT\|CRASH\|HANG' $W/r2.txt > $W/l3.txt; [ -s $W/l3.txt ] && pass $W/l3.txt $W/r3.txt; }
closeall; say NIGHT-DONE
