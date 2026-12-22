N=${NSROOT:-$HOME/ns}/netsurf-all-3.11; cd $(dirname $0)
F="-O1 -g -fsanitize=address,undefined -D_GNU_SOURCE -DWITHOUT_ICONV_FILTER -w -fcommon -I$N/libcss/include -I$N/libcss/src -I$N/libparserutils/include -I$N/libparserutils/src -I$N/libwapcaplet/include"
for f in $(find $N/libcss/src $N/libparserutils/src $N/libwapcaplet/src -name '*.c' ! -name css_property_parser_gen.c ! -name '*.bak'); do
 o=obj/$(echo $f | md5sum | cut -c1-12).o; [ $o -nt $f ] || echo "gcc $F -c $f -o $o || echo FAIL $f"
done | xargs -P$(nproc) -I{} sh -c "{}"
gcc $F "$1" obj/*.o -lm -o "$2"
