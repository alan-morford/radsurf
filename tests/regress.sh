#!/bin/bash
NSROOT=${NSROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}; case "$NSROOT" in */tests) NSROOT=${NSROOT%/tests};; esac; . "$NSROOT/scripts/settings.sh"
# regress.sh : run the device JS regression pages and print their result lines
S=$NSROOT/tests/regress-pages
D=/media/internal/.netsurf/regress
$NSROOT/tools/dev "mkdir -p $D/lib" >/dev/null
for f in ev2 ev3 ce3 rm cb net ro; do $NSROOT/tools/devput $S/$f.html $D/$f.html >/dev/null 2>&1; done
for f in index.html lib/util.js lib/cyc-a.js lib/cyc-b.js lib/re.js lib/lazy.js lib/ext.js; do $NSROOT/tools/devput $S/mod/$f $D/$f >/dev/null 2>&1; done
{ echo "js setPref enableJavascript true"; echo "sleep 1000"
  for p in index ev2 ev3 ce3 rm cb ro net; do echo "js navigate file://$D/$p.html"; echo "sleep 9000"; done; } | $NSROOT/tools/devinject
timeout 150 bash -c 'until $NSROOT/tools/dev "grep -q \"NET DONE\" /media/internal/.netsurf/netsurf.log" 2>/dev/null; do sleep 5; done'
$NSROOT/tools/dev 'grep -E "JS console: (MOD|EV2|EV3|CE3|RM |CB |RO |NET )|Uncaught|ssert" /media/internal/.netsurf/netsurf.log; P=$(pidof netsurf); grep State /proc/$P/status' | cut -c1-260
