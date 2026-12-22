cd $(dirname $0); N=${NSROOT:-$HOME/ns}/netsurf-all-3.11; export ASAN_OPTIONS=detect_leaks=0; d=$1; D=$N/libcss/test/data
I="-w -fcommon -fsanitize=address,undefined -D_GNU_SOURCE -I$N/libcss/include -I$N/libcss/src -I$N/libcss/test -I$N/libparserutils/include -I$N/libwapcaplet/include"
for t in parse2-auto select; do gcc $I $N/libcss/test/$t.c $2/*.o -lm -o $d/$t 2>&1 | tail -5 & done; wait
for t in parse2-auto:parse2 select:select; do for f in $D/${t#*:}/*.dat; do echo "${t%:*} $f"; done; done | xargs -P$(nproc) -L1 sh -c 'o='$d'/$(basename $1).$0.out; timeout 50 '$d'/$0 $1 >$o 2>&1 && echo PASS $0 $(basename $1) || echo FAIL $0 $(basename $1)' | sort > $d/res
