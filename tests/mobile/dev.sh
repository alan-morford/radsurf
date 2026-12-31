# dev.sh PART : runs on the tablet; prints ok/BAD lines (see run.sh)
D=/media/internal/.netsurf; L=$D/netsurf.log; V=/tmp/mobile-srv.log; W=/media/internal/tc_mob
awake() { for s in on unlock; do luna-send -n 1 palm://com.palm.display/control/setState "{\"state\":\"$s\"}" </dev/null >/dev/null; done; }
closeall() {
 for P in $(luna-send -n 1 palm://com.palm.applicationManager/running "{}" </dev/null | grep -o "\"com.radsurf.browser\", \"processid\": \"[0-9]*\"" | grep -o "[0-9]*\"$" | tr -d "\""); do luna-send -n 1 palm://com.palm.applicationManager/close "{\"processId\":\"$P\"}" </dev/null >/dev/null; done
 for i in 1 2 3 4 5 6; do pidof netsurf >/dev/null || break; sleep 1; done; kill -9 $(pidof netsurf) 2>/dev/null; sleep 1; }
launch() { awake; rm -f $D/inject; : > $L; luna-send -n 1 palm://com.palm.applicationManager/launch "{\"id\":\"com.radsurf.browser\",\"params\":{\"target\":\"about:blank\"$1}}" </dev/null >/dev/null; sleep 7; }
choices() { cat $W/Choices.base; printf 'http_proxy:1\nhttp_proxy_host:127.0.0.1\nhttp_proxy_port:8068\n'; [ "$1" = on ] && echo webos_mobile_ua:1; }
inj() { awake; printf '%s\n' "$@" > $D/inject.tmp; mv $D/inject.tmp $D/inject; }
pref() { [ -f $D/SiteUA ] || : > $D/SiteUA; inj "js setPref mobileSites $1"; sleep 2; }
# t NAME CMD EXPECT : the last page to run its script is "HOST/PATH KIND"
t() { g0=$(wc -l < $L); v0=$(wc -l < $V); inj "$2"; i=0; got=
 while [ $i -lt ${4:-8} ]; do sleep 1; i=$((i+1))
  got=$(tail -n +$((g0+1)) $L | grep "console: PAGE" | tail -1 | sed 's/.*PAGE \([^ ]*\) [0-9]* sent=\([a-z]*\) script=\([a-z]*\).*/\1 \2 \3/'); [ "$got" = "$3 ${3##* }" ] && break; done
 sleep 1; got=$(tail -n +$((g0+1)) $L | grep "console: PAGE" | tail -1 | sed 's/.*PAGE \([^ ]*\) [0-9]* sent=\([a-z]*\) script=\([a-z]*\).*/\1 \2 \3/')
 [ "$got" = "$3 ${3##* }" ] && echo "ok   $1" || echo "BAD  $1: wanted '$3', got '$got'"; }
n() { c=$(tail -n +$((v0+1)) $V | grep -v favicon | wc -l); [ $c -le $2 ] && echo "ok   $1 ($c)" || echo "BAD  $1: asked $c times"; }
f() { [ -f $D/SiteUA ] || : > $D/SiteUA; r=1; while read x; do [ "$x" = "$2" ] && r=0; done < $D/SiteUA; [ $r = $3 ] && echo "ok   $1" || echo "BAD  $1: $(cat $D/SiteUA | tr '\n' ' ')"; }
go="js navigate http:/"
closeall; for p in $(pidof node); do grep -q tc_mob /proc/$p/cmdline && kill $p; done
(nohup node $W/srv.js 8068 >/tmp/tc_msrv.out 2>&1 </dev/null &) ; rm -f $D/SiteUA; touch $D/debug-inject; choices off > $D/Choices; launch
case $1 in
1) t "desktop page" "$go/a.test/cache" "a.test/cache desktop"
 t "switch on, kept copy" "js siteMobile" "a.test/cache mobile"; f "choice saved" "+a.test" 0
 t "switch off again" "js siteMobile" "a.test/cache desktop"; f "choice dropped" "+a.test" 1
 t "kept copy" "$go/c.test/cache" "c.test/cache desktop"; pref true; t "another site" "$go/o.test/x" "o.test/x mobile"
 t "preference on, kept copy" "$go/c.test/cache" "c.test/cache mobile"
 t "same tag 1" "$go/c.test/etag" "c.test/etag mobile"; t "same tag 2" "js siteMobile" "c.test/etag desktop"; t "same tag 3" "js siteMobile" "c.test/etag mobile"; pref false
 t "m. address" "$go/m.d.test/story" "m.d.test/story desktop"; t "m. address left" "js siteMobile" "d.test/story desktop"
 t "en.m. address" "$go/en.m.w.test/s" "en.m.w.test/s desktop"; t "en.m. address left" "js siteMobile" "en.w.test/s desktop";;
2) pref true; t "sent to a mobile address" "$go/site.test/article" "m.site.test/mobile-article?id=7 mobile"; t "back to the desktop page" "js siteMobile" "site.test/article desktop"
 t "refused as webOS" "$go/r1.test/r403" "r1.test/r403 plain"; t "always refused" "$go/r2.test/all403" "r2.test/all403 plain"; n "asked no more than twice" 2
 t "loop on one address" "$go/l1.test/loop" "l1.test/loop plain"; t "script and server in circles" "$go/q.test/circle" "q.test/circle desktop" 15; n "circles end" 10
 t "a new chance after choosing" "js siteMobile" "q.test/circle desktop"
 t "redirect elsewhere" "$go/h1.test/to-other" "other.test/landed mobile"; t "frame" "$go/h2.test/frame" "other.test/inframe mobile"
 t "loop between two hosts" "$go/y.test/looph" "y.test/looph desktop" 15
 t "a bot check is not a refusal" "$go/cf.test/check" "cf.test/check mobile"; n "asked once" 1; pref false
 t "refused as desktop" "$go/r3.test/d403" "r3.test/d403 desktop"; n "asked twice" 2; t "stays so" "$go/r3.test/d403" "r3.test/d403 desktop"; n "asked once then" 1;;
3) t "one" "$go/i.test/cache" "i.test/cache desktop"; t "two" "$go/i.test/two" "i.test/two desktop"; t "switch" "js siteMobile" "i.test/two mobile"; t "back after switching" "jsexec history.back()" "i.test/cache mobile"
 inj "$go/j.test/slow"; sleep 1; t "switch while loading" "js siteMobile" "j.test/slow mobile"
 t "spotify" "$go/open.spotify.com/x" "open.spotify.com/x plain"; t "spotify desktop" "js siteMobile" "open.spotify.com/x desktop"
 # (soundcloud.com works the same way, but wants https once it was visited)
 # another window: a process that writes the same files
 echo "+z1.test" >> $D/SiteUA; t "choice of another window" "$go/z1.test/x" "z1.test/x mobile"
 t "own choice" "$go/z2.test/x" "z2.test/x desktop"; t "own choice on" "js siteMobile" "z2.test/x mobile"; f "both kept" "+z1.test" 0; f "both kept 2" "+z2.test" 0
 choices on > $D/Choices; inj "js cardHidden 0"; sleep 2; t "preference of another window" "$go/z3.test/x" "z3.test/x mobile";;
4) t "before" "$go/k.test/x" "k.test/x desktop"; t "choose" "js siteMobile" "k.test/x mobile"; closeall; launch
 t "after a restart" "$go/k.test/x" "k.test/x mobile"; closeall; launch ',"private":"1"'
 t "private card" "$go/p.test/x" "p.test/x desktop"; t "private choice" "js siteMobile" "p.test/x mobile"; t "private choice stays" "$go/p.test/two" "p.test/two mobile"; f "private choice not saved" "+p.test" 1; closeall; launch
 t "kept on disc" "$go/disc.test/cache" "disc.test/cache desktop"; closeall; choices on > $D/Choices; launch; t "kept on disc, preference changed" "$go/disc.test/cache" "disc.test/cache mobile";;
esac
pidof netsurf >/dev/null && echo "ok   still running" || echo "BAD  died"
closeall
