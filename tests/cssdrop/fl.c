#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <ctype.h>
#include "css/css_flatten.h"
static bool sup(const char*d,size_t l){return l<3||memcmp(d,"bad",3)!=0;}
static char *run(const char*in,size_t len,size_t step){struct css_flatten*f=css_flatten_create(sup);char*r=calloc(1,1);size_t rl=0;const char*o;long n;
 for(size_t i=0;i<=len;i+=step){if(i<len)n=css_flatten_chunk(f,in+i,len-i<step?len-i:step,&o);else break;if(n<0)abort();r=realloc(r,rl+n+1);if(n)memcpy(r+rl,o,n);rl+=n;}
 n=css_flatten_end(f,&o);r=realloc(r,rl+n+1);if(n)memcpy(r+rl,o,n);rl+=n;r[rl]=0;css_flatten_destroy(f);return r;}
static void sq(char*s){char*w=s;for(char*r=s;*r;r++)if(!isspace((unsigned char)*r))*w++=*r;*w=0;}
int main(int c,char**v){
 if(c>1){FILE*f=fopen(v[1],"rb");fseek(f,0,2);long n=ftell(f);rewind(f);char*b=malloc(n+1);fread(b,1,n,f);char*r=run(b,n,atoi(v[2]));fputs(r,stdout);free(r);free(b);return 0;}
 static const char*T[][2]={
 {"a{color:red}b{x:y}","a{color:red}b{x:y}"},
 {".a{color:red;&:hover{color:blue}}",".a{color:red;}.a:hover{color:blue}"},
 {".a{&:hover{color:blue}top:1px}",".a{}.a:hover{color:blue}.a{top:1px}"},
 {".a{.b{x:y}> .c{x:y}+ d{x:y}}",".a{}.a .b{x:y}.a> .c{x:y}.a + d{x:y}"},
 {".a,.b{& .c{x:y}}",".a,.b{}:is(.a,.b) .c{x:y}"},
 {".a,.b{.c,.d &{x:y}}",".a,.b{}:is(.a,.b) .c, .d .a, .d .b{x:y}"},
 {".a{.b{.c{x:y}p:q}r:s}",".a{}.a .b{}.a .b .c{x:y}.a .b{p:q}.a{r:s}"},
 {".a{x:y;@media (min-width:1px){p:q;.b{r:s}}t:u}",".a{x:y;}@media (min-width:1px){.a{p:q;}.a .b{r:s}}.a{t:u}"},
 {"@media print{.a{@media (min-width:1px){p:q}t:u}}","@media print{.a{}}@media print and (min-width:1px){.a{p:q}}@media print{.a{t:u}}"},
 {".a{@supports (bad:1){p:q;.z{x:y}}t:u}",".a{t:u}"},
 {".a{@supports (ok:1){p:q}t:u}",".a{}.a{p:q}.a{t:u}"},
 {".a{@layer x{p:q}}",".a{}.a{p:q}"},
 {".a{@container (width>1px){p:q;.b{x:y}}t:u}",".a{}@media(-ns-cq:0){.a{p:q;}.a .b{x:y}}.a{t:u}"},
 {"@container card (width>1px){.a{x:y}}","@media (-ns-cq:1){.a{x:y}}"},
 {"@media (min-width:1px){@container not (inline-size>2px){.a{x:y}}.b{p:q}}","@media (min-width:1px){}@media (min-width:1px) and (-ns-cq:2){.a{x:y}}@media (min-width:1px){.b{p:q}}"},
 {"@container style(--x:1){.a{x:y}}.b{p:q}",".b{p:q}"},
 {"@container card{.a{x:y}}","@media (-ns-cq:3){.a{x:y}}"},
 {".a{@apply foo;t:u}",".a{t:u}"},
 {".a{background:url(data:x;y{z}w);&.b{x:y}}",".a{background:url(data:x;y{z}w);}.a.b{x:y}"},
 {".a{content:\"{;&\";x:y}",".a{content:\"{;&\";x:y}"},
 {".a{--m:{x:y};t:u}",".a{--m:{x:y};t:u}"},
 {".a{/* c{ } */&:b{x:y}}",".a{}.a:b{x:y}"},
 {"@font-face{font-family:x;src:url(a)}@keyframes k{from{x:y}to{x:y}}.a{x:y}","@font-face{font-family:x;src:url(a)}@keyframes k{from{x:y}to{x:y}}.a{x:y}"},
 {"@import \"x\";.a{&.b{x:y}}","@import \"x\";.a{}.a.b{x:y}"},
 {"a:not(.b,.c){x:y}","a:not(.b):not(.c){x:y}"},
 {"a:not(.b.c){x:y}","a:not(.b),a:not(.c){x:y}"},
 {"a:not(.b):hover{x:y}","a:not(.b):hover{x:y}"},
 {"a:not(:is(.x,.y)) i{x:y}","a:not(.x):not(.y) i{x:y}"},
 {"a:not(.b .c),d{x:y}","d{x:y}"},
 {"a:has(b),d,e:has(> f){x:y}","a:has(b),d,e:has(>f){x:y}"},
 {"a:has(:is(.b,.c .d) .e, + f){x:y}","a:has(.b .e,.c .d .e,+f){x:y}"},
 {"a:has(> :not(.b,.c)) i{x:y}","a:has(>:not(.b):not(.c)) i{x:y}"},
 {"a:not(:has(:is(b,c))){x:y}","a:not(:has(b,c)){x:y}"},
 {".v:is(.a,p.b[c]) > i .x{p:q}",".v:is(.a,p.b[c]) > i .x{p:q}"},
 {":where(.a,.b) .c:is(.d,.e){p:q}",":where(.a,.b) .c.d, :where(.a,.b) .c.e{p:q}"},
 {":is(.a .b,.c) .x{p:q}",".a .b .x, .c .x{p:q}"},
 {":is(.a,.b::before) .x{p:q}",".a .x, .b::before .x{p:q}"},
 {"a:has(b:has(c)),d{x:y}","d{x:y}"},
 {":is(.p,.q):has(.b){x:y}",".p:has(.b),.q:has(.b){x:y}"},
 {".a{&:has(.b){x:y}}",".a{}.a:has(.b){x:y}"},
 {"@supports selector(:has(a)){.a{x:y}}",".a{x:y}"},
 {"a:has(b){x:y}","a:has(b){x:y}"},
 {":is(.a,.b):not(.c,[d=\"e,)\"]){x:y}",".a:not(.c):not([d=\"e,)\"]),.b:not(.c):not([d=\"e,)\"]){x:y}"},
 {".a\\:b{&:not(.w-1\\/2,.c){x:y}}",".a\\:b{}.a\\:b:not(.w-1\\/2):not(.c){x:y}"},
 {"@layer a{.a{&.b{x:y}}}.c{p:q}","@ns-layer 1;.a{}.a.b{x:y}@ns-layer 0;.c{p:q}"},
 {"@layer a , b;@layer b{.a{x:y}@layer c.d{.e{x:y}}.f{p:q}}.g{p:q}","@ns-layer 1;@ns-layer 2;@ns-layer 0;@ns-layer 2;.a{x:y}@ns-layer 3 2;@ns-layer 4 3;.e{x:y}@ns-layer 2;.f{p:q}@ns-layer 0;.g{p:q}"},
 {"@media (a) or (b){@layer a{.a{x:y}}.c{x:y}}","@media (a) or (b){}@ns-layer 1;@media (a) or (b){.a{x:y}}@ns-layer 0;@media (a) or (b){.c{x:y}}"},
 {"@layer a{@media print{.a{x:y}}}","@ns-layer 1;@media print{.a{x:y}}@ns-layer 0;"},
 {"@layer{.a{x:y}}","@ns-layer 5;.a{x:y}@ns-layer 0;"},
 {".a{color:red}}.b{&.c{x:y}}",".a{color:red}}.b{}.b.c{x:y}"},
 {".a{&:hover{x:y",".a{}.a:hover{x:y"},
 {"@media (min-width:1px){.a{.b &{x:y}}}","@media (min-width:1px){.a{}.b .a{x:y}}"},
 };
 int bad=0,n=sizeof T/sizeof*T;for(int i=0;i<n;i++){char w[600];strcpy(w,T[i][1]);sq(w);for(size_t st=1;st<400;st+=st<4?1:395){char*r=run(T[i][0],strlen(T[i][0]),st);char*q=strdup(r);sq(q);if(strcmp(q,w)){bad++;printf("BAD step %zu\n in  %s\n got %s\n want %s\n",st,T[i][0],r,T[i][1]);st=1000;}free(q);free(r);}}
 printf("flatten cases %d bad %d\n",n,bad);return 0;}
