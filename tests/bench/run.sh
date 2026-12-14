#!/bin/bash
NSROOT=${NSROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}; case "$NSROOT" in */tests) NSROOT=${NSROOT%/tests};; esac; . "$NSROOT/scripts/settings.sh"
# run.sh LABEL [js|nojs] [site-filter-regex]   (env: SITES=file, KEEPCHOICES=1, TMO=secs)
# Loads each site in NetSurf on the TouchPad, records load time / memory / JS errors and a screenshot.
LABEL=$1; MODE=${2:-nojs}; FILTER=${3:-.}
OUT=$NSROOT/results/$LABEL
mkdir -p $OUT
S=${TMPDIR:-/tmp}
L=/media/internal/.netsurf/netsurf.log
CSV=$OUT/results.csv
[ -f $CSV ] || echo "id,name,url,status,ms,rss_kb,hwm_kb,jserrors,final_url,first_layout_ms" > $CSV
SITES=${SITES:-$NSROOT/tests/bench/sites.txt}
[ -n "$KEEPCHOICES" ] && RMCH=true || RMCH="rm -f /media/internal/.netsurf/Choices"
# fresh start with injection on
$NSROOT/tools/devclose >/dev/null
$NSROOT/tools/dev "touch /media/internal/.netsurf/debug-inject; $RMCH; luna-send -n 1 palm://com.palm.display/control/setState '{\"state\":\"on\"}' </dev/null >/dev/null; luna-send -n 1 palm://com.palm.display/control/setState '{\"state\":\"unlock\"}' </dev/null >/dev/null; luna-send -n 1 palm://com.palm.applicationManager/launch '{\"id\":\"com.radsurf.browser\",\"params\":{\"target\":\"about:blank\"}}' </dev/null >/dev/null"
sleep 10
if [ "$MODE" = js ]; then echo "js setPref enableJavascript true" | $NSROOT/tools/devinject; sleep 2; fi
PREV=about:blank
grep -E "$FILTER" $SITES | while read id name url; do
  $NSROOT/tools/dev "luna-send -n 1 palm://com.palm.display/control/setState '{\"state\":\"unlock\"}' </dev/null >/dev/null"
  $NSROOT/tools/dev "luna-send -n 1 palm://com.palm.display/control/setState '{\"state\":\"unlock\"}' </dev/null >/dev/null"
  start=$($NSROOT/tools/dev "wc -l < $L" | tr -d '\r ')
  echo "js navigate $url" | $NSROOT/tools/devinject
  t0=$(date +%s); status=TIMEOUT; line=""
  while [ $(( $(date +%s) - t0 )) -lt ${TMO:-150} ]; do
    sleep 3
    # a finished load of a *new* page (ignore stops reported for the old one)
    line=$($NSROOT/tools/dev "tail -n +$((start+1)) $L | grep '^BENCH done' | grep -v 'url=$PREV\$' | tail -1" | tr -d '\r')
    if [ -n "$line" ]; then
      # settle: wait until no further loads finish for 5s (redirects, frames)
      n0=0; while :; do sleep 5; n1=$($NSROOT/tools/dev "tail -n +$((start+1)) $L | grep -c '^BENCH done'" | tr -d '\r '); [ "$n1" = "$n0" ] && break; n0=$n1; [ $(( $(date +%s) - t0 )) -ge ${TMO:-150} ] && break; done
      line=$($NSROOT/tools/dev "tail -n +$((start+1)) $L | grep '^BENCH done' | tail -1" | tr -d '\r'); status=OK; break; fi
    alive() { $NSROOT/tools/dev "for p in \$(pidof netsurf); do grep -q \"^State:.*[RSD]\" /proc/\$p/status && echo up; done" 2>/dev/null | grep -q up; }
    alive || { sleep 3; alive; } || { status=CRASH; break; }
  done
  $NSROOT/tools/dev "tail -n +$((start+1)) $L | grep -E 'Uncaught error in JS|^JS console error|^JS console: .*(Error|Exception)'" > $OUT/$id-$name.jserrors.txt 2>/dev/null
  jse=$(grep -c . $OUT/$id-$name.jserrors.txt)
  ms=$(echo "$line" | grep -o 'ms=[0-9]*' | cut -d= -f2)
  rss=$(echo "$line" | grep -o 'rss=[0-9]*' | cut -d= -f2)
  hwm=$(echo "$line" | grep -o 'hwm=[0-9]*' | cut -d= -f2)
  fu=$(echo "$line" | sed -n 's/.*url=//p'); PREV=$fu
  fl=$($NSROOT/tools/dev "tail -n +$((start+1)) $L | grep '^TL first-layout' | head -1" | tr -d '\r' | awk '{print $3}')
  $NSROOT/tools/devshot2 $OUT/$id-$name.png 2>/dev/null
  echo "$id,$name,$url,$status,$ms,$rss,$hwm,$jse,$fu,$fl" | tee -a $CSV
  if [ $status = CRASH ]; then
    $NSROOT/tools/dev "tail -30 $L" > $OUT/$id-$name.crashlog.txt
    $NSROOT/tools/devclose >/dev/null
    $NSROOT/tools/dev "luna-send -n 1 palm://com.palm.applicationManager/launch '{\"id\":\"com.radsurf.browser\",\"params\":{\"target\":\"about:blank\"}}' </dev/null >/dev/null"; sleep 10
    if [ "$MODE" = js ]; then echo "js setPref enableJavascript true" | $NSROOT/tools/devinject; sleep 2; fi
  fi
done
