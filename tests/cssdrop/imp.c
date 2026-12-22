/* declarations on stdin, one a line: prints those that parse alone but are
 * dropped with !important added */
#include <stdio.h>
#include <string.h>
#include <libwapcaplet/libwapcaplet.h>
#include <libcss/libcss.h>
static int n;
static css_error res(void*p,const char*b,lwc_string*r,lwc_string**a){*a=lwc_string_ref(r);return CSS_OK;}
static void drop(const char*w){n++;}
static int go(const char*d,const char*x){char t[9000];snprintf(t,sizeof t,"a{%s%s}",d,x);n=0;css_stylesheet_params p;css_stylesheet*s;memset(&p,0,sizeof p);p.params_version=1;p.level=CSS_LEVEL_DEFAULT;p.charset="UTF-8";p.url="x";p.resolve=res;css_stylesheet_create(&p,&s);css_stylesheet_append_data(s,(void*)t,strlen(t));css_stylesheet_data_done(s);css_stylesheet_destroy(s);return n;}
int main(void){char l[8000];int a=0,ok=0,bad=0;css_dropped_hook=drop;while(fgets(l,sizeof l,stdin)){l[strcspn(l,"\n")]=0;a++;if(go(l,""))continue;ok++;if(go(l," !important")||go(l,"!important")){bad++;printf("BAD %s\n",l);}}printf("%d declarations, %d parse, %d lost with !important\n",a,ok,bad);return 0;}
