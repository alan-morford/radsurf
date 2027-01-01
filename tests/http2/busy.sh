# on the tablet: busy.sh BUILD ; requests from a busy page to a server that hangs up on slow clients; the CA file is put back
D=/media/internal/.netsurf; A=/media/cryptofs/apps/usr/palm/applications/com.radsurf.browser; T=/media/internal/tc_h2
[ -n "$(pidof netsurf)" ] && { echo "close RadSurf first"; exit 1; }
: > $D/netsurf.log
[ -e $T/ca.orig ] || cp $A/res/ca-bundle.crt $T/ca.orig
cp $T/$1 $A/netsurf || exit 1; chmod 755 $A/netsurf; echo "build $1 $(md5sum $A/netsurf | cut -c1-8)"
cat $T/ca.orig $T/t.crt > $A/res/ca-bundle.crt; cp $T/badh2 /tmp/badh2; chmod 755 /tmp/badh2
/tmp/badh2 8443 $T/t.crt $T/t.key hurry > $T/log </dev/null 2>&1 & B=$!
for s in on unlock; do luna-send -n 1 palm://com.palm.display/control/setState "{\"state\":\"$s\"}" </dev/null >/dev/null; done
luna-send -n 1 palm://com.palm.applicationManager/launch "{\"id\":\"com.radsurf.browser\",\"params\":{\"target\":\"file://$T/busy.html\"}}" </dev/null >/dev/null
n=0; while [ $n -lt 30 ]; do sleep 1; n=$((n+1)); grep -q "console: BUSY END" $D/netsurf.log && break; done
grep "console: BUSY\|hung up\|open failed\|page fetch\|HTTP/2" $D/netsurf.log | cut -c1-150; echo "server saw: $(tr '\n' ',' < $T/log)"
kill $B; cp $T/ca.orig $A/res/ca-bundle.crt; cmp $T/ca.orig $A/res/ca-bundle.crt && echo "ca restored"
