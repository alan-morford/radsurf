#!/bin/bash
# regress.sh : run the device JS regression pages and print their result lines
S=$HOME/ns/tests/regress-pages
D=/media/internal/.netsurf/regress
~/bin/dev "mkdir -p $D/lib" >/dev/null
for f in ev2 ev3 ce3 rm cb net ro; do ~/bin/devput $S/$f.html $D/$f.html >/dev/null 2>&1; done
for f in index.html lib/util.js lib/cyc-a.js lib/cyc-b.js lib/re.js lib/lazy.js lib/ext.js; do ~/bin/devput $S/mod/$f $D/$f >/dev/null 2>&1; done
# a sleeping display hides the card, which slows page scripts down
~/bin/dev "for s in on unlock; do luna-send -n 1 palm://com.palm.display/control/setState '{\"state\":\"'\$s'\"}' </dev/null >/dev/null; done"; sleep 3
# only this run's part of the log counts
n0=$(~/bin/dev "wc -l < /media/internal/.netsurf/netsurf.log" | tr -dc 0-9)
{ echo "js setPref enableJavascript true"; echo "sleep 1000"
  for p in index ev2 ev3 ce3 rm cb ro net; do echo "js navigate file://$D/$p.html"; echo "sleep 9000"; done; } | ~/bin/devinject
timeout 150 bash -c 'until ~/bin/dev "tail -n +$(('$n0'+1)) /media/internal/.netsurf/netsurf.log | grep -q \"NET DONE\"" 2>/dev/null; do sleep 5; done'
~/bin/dev 'tail -n +'$((n0+1))' /media/internal/.netsurf/netsurf.log | grep -E "JS console: (MOD|EV2|EV3|CE3|RM |CB |RO |NET )|Uncaught|ssert"; P=$(pidof netsurf); grep State /proc/$P/status' | cut -c1-260
