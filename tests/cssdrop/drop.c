#include <stdio.h>
#include <string.h>
#include <libwapcaplet/libwapcaplet.h>
#include <libcss/libcss.h>
static css_error res(void*p,const char*b,lwc_string*r,lwc_string**a){*a=lwc_string_ref(r);return CSS_OK;}
static void drop(const char*w){printf("   DROPPED %s\n",w);}
int main(void){static const char*T[]={"a{border:var(--w) solid var(--c)}","a{border:1px solid var(--c)}","a{border:var(--w,1px) solid red}","a{border-bottom:var(--b)}","a{border-top:0 solid var(--c,red)}",":root{--c:red}a{border:1px solid var(--c)}","a{border-color:var(--c)}","a{color:var(--c)}","a:not(.b){color:red}","a:not(.b,.c){color:red}","a:not(.b .c){color:red}","a:not(.b.c){color:red}","a:not([x=y]):not(:hover){color:red}","a:not(:first-child:last-child){color:red}","a:not(:is(.x,.y)){color:red}"};
css_dropped_hook=drop;for(size_t i=0;i<sizeof T/sizeof*T;i++){printf("%s\n",T[i]);css_stylesheet_params p;css_stylesheet*s;memset(&p,0,sizeof p);p.params_version=1;p.level=CSS_LEVEL_DEFAULT;p.charset="UTF-8";p.url="x";p.resolve=res;css_stylesheet_create(&p,&s);css_stylesheet_append_data(s,(void*)T[i],strlen(T[i]));css_stylesheet_data_done(s);css_stylesheet_destroy(s);}return 0;}
