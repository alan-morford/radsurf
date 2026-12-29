#!/bin/bash
# run-list.sh LABEL LISTFILE [MAX]: run-reftests.sh for the pairs in a file
# Runs WPT reftests (test/ref pairs from tests/wpt/reftests.txt whose
# path matches AREA-REGEX) on the TouchPad through the "reftests" debug
# injection; results in tests/wpt/results/LABEL.txt
LABEL=$1; AREA=${2:-.}; MAX=${3:-100000}
W=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd); NSROOT=${NSROOT:-${W%/tests/wpt}}; mkdir -p $W/results
L=/media/internal/.netsurf/netsurf.log
T=$(mktemp)
cat $AREA | head -n $MAX | awk '{print "http://127.0.0.1:8034/" $1 " http://127.0.0.1:8034/" $2}' > $T
N=$(wc -l < $T); echo "$N pairs"
$NSROOT/tools/devput $T /media/internal/.netsurf/rt.txt >/dev/null; rm -f $T
$NSROOT/tools/dev "for p in \$(pidof node); do grep -q wptsrv /proc/\$p/cmdline && kill \$p; done; sleep 1; (nohup node /media/internal/wptsrv.js /media/internal/.wpt 8034 > /tmp/wptsrv.log 2>&1 </dev/null &); sleep 2; wget -q -O /dev/null http://127.0.0.1:8034/css/reference/ref-filled-green-100px-square.xht && echo server-up; touch /media/internal/.netsurf/debug-inject; luna-send -n 1 palm://com.palm.display/control/setState '{\"state\":\"on\"}' </dev/null >/dev/null; luna-send -n 1 palm://com.palm.display/control/setState '{\"state\":\"unlock\"}' </dev/null >/dev/null"
sleep 2
start=$($NSROOT/tools/dev "wc -l < $L" | tr -dc 0-9)
printf 'js setPref enableJavascript true\nsleep 500\nreftests /media/internal/.netsurf/rt.txt\n' | $NSROOT/tools/devinject
t0=$(date +%s)
while :; do
  sleep 20
  $NSROOT/tools/dev "luna-send -n 1 palm://com.palm.display/control/setState '{\"state\":\"unlock\"}' </dev/null >/dev/null" >/dev/null
  out=$($NSROOT/tools/dev "tail -n +$((start+1)) $L | grep '^REFTEST '" | tr -d '\r')
  done_n=$(echo "$out" | grep -c '^REFTEST \(PASS\|FAIL\|TIMEOUT\)')
  echo "$out" | grep -q '^REFTEST END' && break
  alive=$($NSROOT/tools/dev "pidof netsurf" | tr -dc 0-9)
  if [ -z "$alive" ]; then echo "CRASH after $done_n"; break; fi
  [ $(( $(date +%s) - t0 )) -gt $(( N * 20 + 120 )) ] && { echo "overall timeout"; break; }
done
echo "$out" > $W/results/$LABEL.txt
grep -c "^REFTEST PASS" $W/results/$LABEL.txt | sed 's/^/pass /'
grep -c "^REFTEST FAIL\|^REFTEST TIMEOUT" $W/results/$LABEL.txt | sed 's/^/fail /'
