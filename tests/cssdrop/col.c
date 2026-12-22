#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <libwapcaplet/libwapcaplet.h>
#include <libcss/libcss.h>
#include "stylesheet.h"
#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
static css_error res(void*p,const char*b,lwc_string*r,lwc_string**a){*a=lwc_string_ref(r);return CSS_OK;}
static void drop(const char*w){printf("  dropped: %s\n",w);}
static css_stylesheet *mk(const char*t,bool inl){css_stylesheet_params p;css_stylesheet*s;memset(&p,0,sizeof p);
 p.params_version=CSS_STYLESHEET_PARAMS_VERSION_1;p.level=CSS_LEVEL_DEFAULT;p.charset="UTF-8";p.url="x";p.inline_style=inl;p.resolve=res;
 css_stylesheet_create(&p,&s);css_stylesheet_append_data(s,(const uint8_t*)t,strlen(t));css_stylesheet_data_done(s);return s;}
int main(void){
 static const struct{const char*c;uint32_t v;}T[]={
#define BAD 0xdeadbeef
 {"rgb(1,2,3)",0xff010203},{"rgba(255,0,0,.5)",0x7fff0000},{"rgb(0 0 0 / 50%)",0x80000000},{"rgb(0 0 0/.5)",0x80000000},
 {"rgb(255 0 128)",0xffff0080},{"rgb(100% 0% 50% / 1)",0xffff0080},{"rgb(1,2,3,.5)",0x80010203},{"rgba(1 2 3)",0xff010203},{"rgb(none 10 20)",0xff000a14},
 {"hsl(120 100% 25%)",0xff008000},{"hsl(120deg 100% 25% / .5)",0x80008000},{"hsl(0.5turn 100% 50%)",0xff00ffff},{"hsl(210 40 98)",0xfff8fafc},{"hsl(120deg, 100%, 25%)",0xff008000},
 {"hwb(120 0% 50%)",0xff008000},{"hwb(0 60% 60%)",0xff808080},
 {"lab(46.2775% -47.5621 48.5837)",0xff008000},{"lch(46.2775% 67.9892 134.3912)",0xff008000},{"lab(100% 0 0)",0xffffffff},
 {"oklab(51.975% -0.1403 0.10768)",0xff008000},{"oklch(51.975% 0.17686 142.495)",0xff008000},{"oklch(1 0 0)",0xffffffff},{"oklch(0.623 0.214 259.815)",0xff2b7fff},
 {"color(srgb 1 0 0.5)",0xffff0080},{"color(srgb-linear 0 0.21586 0)",0xff008000},{"color(display-p3 1 1 1)",0xffffffff},{"color(xyz 0.07719 0.15438 0.02573)",0xff008000},
 {"color-mix(in srgb, red, blue)",0xff800080},{"color-mix(in srgb, red 25%, blue)",0xff4000bf},{"color-mix(in srgb, red 50%, transparent)",0x80ff0000},
 {"color-mix(in oklab, #000 50%, transparent)",0x80000000},{"color-mix(in oklab, rgb(0 0 0 / 1) 5%, transparent)",0x0d000000},{"color-mix(in hsl, red, lime)",0xffffff00},{"color-mix(in srgb, red 20%, blue 20%)",0x66800080},
 {"color-mix(in lch, white, white)",0xffffffff},{"color-mix(in lab, white, black)",0xff777777},
 {"light-dark(#fff, #000)",0xffffffff},{"light-dark(rgb(1 2 3), color-mix(in srgb, red, blue))",0xff010203},
 {"rgb(1 2)",BAD},{"rgb(1, 2 3)",BAD},{"rgb(1 2 3",BAD},{"rgb(1 2 3 4)",BAD},{"hwb(1,2%,3%)",BAD},{"rgb(from red r g b)",BAD},{"color-mix(in srgb, currentColor, red)",BAD},{"color-mix(in foo, red, red)",BAD},{"rgb(1deg 2 3)",BAD},{"oklch(1 0 0) junk",BAD},{"rgb()",BAD},{"rgb(calc(1 + 1) 2 3)",0xff020203}};
 int bad=0;for(size_t i=0;i<sizeof T/sizeof*T;i++){char b[300];snprintf(b,300,"color: %s;",T[i].c);css_stylesheet*s=mk(b,true);
  css_rule_selector*r=(void*)s->rule_list;uint32_t g=BAD;if(r&&r->style&&r->style->used>=2)g=r->style->bytecode[1];
  int ok=1;for(int k=0;k<32;k+=8){int d=(int)(g>>k&255)-(int)(T[i].v>>k&255);if(d>1||d<-1)ok=0;}
  if(!ok){bad++;printf("BAD %s got %08x want %08x\n",T[i].c,g,T[i].v);}css_stylesheet_destroy(s);}
 printf("colour cases %zu, bad %d\n",sizeof T/sizeof*T,bad);
 css_dropped_hook=drop;
 css_stylesheet_destroy(mk("a:has(b){color:red} @container (min-width:1px){a{color:red}} a{filter:blur(1px);color:foo(1);text-overflow:ellipsis;&:hover{color:blue} width:3px} @media all{q{height:1px} q{&.y{width:2px}}} @supports (x:y){p{color:red}} a{b & {color:red} .x{color:red} height:1px} @keyframes z{from{top:0}} b{box-shadow:0 1px 2px rgb(0 0 0 / .5);background:linear-gradient(to right,oklch(1 0 0),rgb(1 2 3 / 5%));border:1px solid rgb(1 2 3)}",false));
 char deep[4000]="color:";for(int i=0;i<300;i++)strcat(deep,"light-dark(");css_stylesheet_destroy(mk(deep,true));return 0;}
