#!/bin/bash
# run-list2.sh LABEL LISTFILE NDUID...: run-list.sh with the list shared out
# among several tablets (every n-th pair); joined in results/LABEL.txt
L=$1; F=$2; shift 2; W=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd); n=$#; i=0; T=$(mktemp -d)
for d in "$@"; do i=$((i+1)); awk -v n=$n -v i=$i 'NR%n==i%n' "$F" > $T/$i
  NOVACOM_DEVICE=$d bash $W/run-list.sh $L-part$i $T/$i > $T/out$i 2>&1 & done; wait
cat $W/results/$L-part*.txt > $W/results/$L.txt; cat $T/out*; rm -rf $T
echo "total: pass $(grep -c '^REFTEST PASS' $W/results/$L.txt) other $(grep -c '^REFTEST FAIL\|^REFTEST TIMEOUT' $W/results/$L.txt)"
