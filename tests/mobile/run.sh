#!/bin/bash
# run.sh [PARTS] : the mobile / desktop site switch, pass or fail, on the
# tablet with the installed build (about 6 minutes; the parts share one
# browser, so they run one after the other).  Back up the user's data first
# (Choices, SiteUA, URLs, private): this writes SiteUA and Choices.
H=$(cd "$(dirname "$0")" && pwd); W=/media/internal/tc_mob; D=/media/internal/.netsurf
~/bin/dev "mkdir -p $W; [ -f $W/Choices.base ] || grep -v 'http_proxy\|webos_mobile_ua' $D/Choices > $W/Choices.base"
for f in srv.js dev.sh; do ~/bin/devput $H/$f $W/$f; done
for p in ${1:-1 2 3 4}; do
  ~/bin/dev "(nohup sh $W/dev.sh $p > $W/out$p 2>&1 </dev/null; echo DONE >> $W/out$p) >/dev/null 2>&1 &"
  timeout 240 bash -c "until ~/bin/dev 'tail -1 $W/out$p' 2>/dev/null | grep -q DONE; do sleep 4; done"
  echo "== part $p"; ~/bin/dev "cat $W/out$p" | tr -d '\r' | grep -v DONE
done | tee /tmp/mobile-run.txt
echo "passed $(grep -c '^ok' /tmp/mobile-run.txt), failed $(grep -c '^BAD' /tmp/mobile-run.txt)"
~/bin/dev "cp $W/Choices.base $D/Choices; rm -f $D/SiteUA; for p in \$(pidof node); do grep -q tc_mob /proc/\$p/cmdline && kill \$p; done"
