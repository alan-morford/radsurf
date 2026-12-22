#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <libwapcaplet/libwapcaplet.h>
#include <libcss/libcss.h>
static css_error res(void*p,const char*b,lwc_string*r,lwc_string**a){*a=lwc_string_ref(r);return CSS_OK;}
static void drop(const char*w){printf("%s\n",w);}
int main(int c,char**v){FILE*f=fopen(v[1],"rb");fseek(f,0,2);long n=ftell(f);rewind(f);char*b=malloc(n);fread(b,1,n,f);css_dropped_hook=drop;css_stylesheet_params p;css_stylesheet*s;memset(&p,0,sizeof p);p.params_version=1;p.level=CSS_LEVEL_DEFAULT;p.charset="UTF-8";p.url="x";p.resolve=res;css_stylesheet_create(&p,&s);clock_t t=clock();css_stylesheet_append_data(s,(void*)b,n);css_stylesheet_data_done(s);size_t z;css_stylesheet_size(s,&z);fprintf(stderr,"%s parse %ld ms (sanitized), sheet %zu KB\n",v[1],(long)((clock()-t)/1000),z/1024);return 0;}
