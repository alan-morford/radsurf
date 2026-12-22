#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "css/css_flatten.h"
static bool sup(const char*d,size_t l){return l&1;}
static char *run(const char*in,size_t len,size_t step,size_t*rlen){struct css_flatten*f=css_flatten_create(sup);char*r=malloc(1);size_t rl=0;const char*o;long n;
 for(size_t i=0;i<len;i+=step){n=css_flatten_chunk(f,in+i,len-i<step?len-i:step,&o);if(n<0)abort();r=realloc(r,rl+n+1);if(n)memcpy(r+rl,o,n);rl+=n;}
 n=css_flatten_end(f,&o);r=realloc(r,rl+n+1);if(n)memcpy(r+rl,o,n);rl+=n;css_flatten_destroy(f);*rlen=rl;return r;}
int main(int c,char**v){static const char*P[]={"{","}","{","}",";","&",".a",".b ",",",":not(",":is(",":has(",":has(> .a,",":not(:has(",":is(.a,",")","(","[x=\"","\"","'","@media ","@supports (a:b)","@layer x","@container y","@import z","/*","*/","\\","url(","--v:","color:red",">"," ","p:q;","::before","*","|","~","}","{"};
 srand(atoi(v[1]));time_t t=time(0);long k=0,diff=0;while(time(0)-t<12){char b[2000];size_t l=0;int n=rand()%60;while(n--){const char*p=P[rand()%(sizeof P/sizeof*P)];memcpy(b+l,p,strlen(p));l+=strlen(p);}
 size_t a1,a2;char*x=run(b,l,1+rand()%7,&a1),*y=run(b,l,l+1,&a2);if(a1!=a2||memcmp(x,y,a1)){if(!diff++)printf("chunk-dependent: %.*s\n 1:%.*s\n 2:%.*s\n",(int)l,b,(int)a1,x,(int)a2,y);}free(x);free(y);k++;}printf("%ld inputs, %ld chunk-dependent\n",k,diff);return 0;}
