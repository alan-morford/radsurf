# on the tablet: run.sh BUILD ; the CA file is put back at the end
D=/media/internal/.netsurf; A=/media/cryptofs/apps/usr/palm/applications/com.radsurf.browser; T=/media/internal/tc_h2
[ -e $T/ca.orig ] || cp $A/res/ca-bundle.crt $T/ca.orig
cp /media/internal/tc_h2/$1 $A/netsurf; chmod 755 $A/netsurf; md5sum $A/netsurf | cut -c1-8
cat $T/ca.orig $T/t.crt > $A/res/ca-bundle.crt; cp $T/badh2 /tmp/badh2; chmod 755 /tmp/badh2; /tmp/badh2 8443 $T/t.crt $T/t.key $3 > $T/log </dev/null 2>&1 & B=$!
touch $D/debug-inject; for s in on unlock; do luna-send -n 1 palm://com.palm.display/control/setState "{\"state\":\"$s\"}" </dev/null >/dev/null; done
luna-send -n 1 palm://com.palm.applicationManager/launch '{"id":"com.radsurf.browser","params":{"target":"https://localhost:8443/"}}' </dev/null >/dev/null; sleep 9
# (a form: must not be sent twice)
echo "jsfile /media/internal/tc_h2/post.js" > $D/inject.t; [ "$2" = post ] && mv $D/inject.t $D/inject && sleep 7
grep "HTTP/2\|open failed\|BENCH done\|LOAD" $D/netsurf.log | cut -c1-140; echo "server saw: $(cat $T/log | tr '\n' ',')"
kill $B; cp $T/ca.orig $A/res/ca-bundle.crt
