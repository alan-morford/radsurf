#!/bin/bash
# run.sh [name...]: measure the layout pages in Chromium and RadSurf, show differences
D=$(dirname $(readlink -f $0)); O=${TMPDIR:-/tmp}/layout; mkdir -p $O; cd $D
N=${@:-img imgflex keyw flex pos text}
echo 'RUN()' > $O/run.js
for n in $N; do ( node ./chr.js file://$D/$n.html $O/run.js $O/$n.png 300 | grep '^LT' | awk '!/done/{l[$3]=$0;if($3>m)m=$3}END{for(i=0;i<=m;i++)print l[i]}' > $O/$n.c ) & done; wait
if [ -z "$NODEV" ]; then
~/bin/dev "mkdir -p /media/internal/.wpt/layout" >/dev/null
~/bin/devput i.png /media/internal/.wpt/layout/i.png >/dev/null 2>&1
for n in $N; do ~/bin/devput $n.html /media/internal/.wpt/layout/$n.html >/dev/null; done
{ printf "js setPref enableJavascript true\njs navigate http://127.0.0.1:8034/nothing.html\nsleep 7000\n"; for n in $N; do printf 'js setPref enableJavascript true\njs navigate http://127.0.0.1:8034/layout/%s.html\nsleep 3500\n' $n; done; } | ~/bin/devinject; true
~/bin/dev "true" >/dev/null; c=$(echo $N | wc -w); sleep $((c*5+9))
for k in 1 2 3; do ~/bin/dev "grep 'console: LT' /media/internal/.netsurf/netsurf.log > /tmp/lt.txt; wc -l < /tmp/lt.txt" >/dev/null; ~/bin/dev "cat /tmp/lt.txt" | tr -d "\r" | sed "s/^JS console: //" > $O/all.r; [ $(wc -l < $O/all.r) -gt 5 ] && break; sleep 1; done
for n in $N; do grep "^LT $n " $O/all.r | awk '!/done/{l[$3]=$0;if($3>m)m=$3}END{for(i=0;i<=m;i++)print l[i]}' > $O/$n.r; done
fi
python3 - $O $N <<'P'
import sys,re
O=sys.argv[1]; T=0
for n in sys.argv[2:]:
    src=[l[12:-7] for l in open(n+'.html') if l.startswith('<div class=c>')]; src=re.findall(r'<div class=c>(.*?)</div>(?=\n<div class=c>|\n\n?<script>)',open(n+'.html').read(),re.S)
    a=[l.split()[3:] for l in open(O+'/'+n+'.c') if 'done' not in l]; b=[l.split()[3:] for l in open(O+'/'+n+'.r')]
    bad=0
    for i,x in enumerate(a):
        y=b[i] if i<len(b) else ['missing']
        def nums(s): return [int(v) for v in re.findall(r'-?\d+',re.sub(r'^[A-Z]+\d?(?=\D)|^H\d','',s))] if s!='missing' else []
        ok=len(x)==len(y) and all(len(nums(p))==len(nums(q)) and all(abs(s-t)<=3 for s,t in zip(nums(p),nums(q))) for p,q in zip(x,y))
        if not ok:
            bad+=1; s=re.sub(r'data:[^"]*','data',src[i]).replace('\n','\\n')
            print('%s %d %s\n   C %s\n   R %s'%(n,i,s[:260],' '.join(x)[:200],' '.join(y)[:200]))
    T+=bad; print('== %s: %d of %d differ'%(n,bad,len(a)))
print('TOTAL',T)
P
