#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "wasm3.h"
#include "m3_env.h"
#include "m3_jit.h"
int main(int c,char**v){FILE*f=fopen(v[1],"rb");unsigned n,len,i;int only=c>3?atoi(v[3]):-1,bad=0,traps=0,calls=0;m3_jitDisabled=c>2&&v[2][0]=='i';
IM3Environment env=m3_NewEnvironment();fread(&n,4,1,f);struct timespec a,b;clock_gettime(CLOCK_MONOTONIC,&a);
for(i=0;i<n;i++){fread(&len,4,1,f);unsigned char*w=malloc(len);fread(w,len,1,f);int k,q;fscanf(f,"%d\n",&k);
 IM3Runtime rt=m3_NewRuntime(env,1<<20,0);IM3Module m;const char*e=m3_ParseModule(env,&m,w,len);if(!e)e=m3_LoadModule(rt,m);if(e){printf("%u load %s\n",i,e);return 1;}
 int stop=0;
 for(q=0;q<k;q++){char nm[4],want[200],got[200];int na,z;unsigned long long ar[8],r=0;const void*p[8];
  fscanf(f,"%1s %d",nm,&na);for(z=0;z<na;z++){fscanf(f,"%llx",&ar[z]);p[z]=&ar[z];}fscanf(f," = ");fgets(want,200,f);want[strcspn(want,"\n")]=0;
  if(stop||(only>=0&&only!=(int)i))continue;
  if(only>=0){printf("%s want %s\n",nm,want);fflush(stdout);}
  IM3Function fn=0;e=m3_FindFunction(&fn,rt,nm);if(!e)e=m3_Call(fn,na,p);calls++;
  if(!e){const void*o[1]={&r};e=m3_GetResults(fn,1,o);if(m3_GetRetType(fn,0)==c_m3Type_i32)r=(unsigned)r;sprintf(got,"%llx",r);}else{traps++;strcpy(got,"T");if(strncmp(e,"[trap]",6))printf("%u %s err %s\n",i,nm,e);}
  size_t sz;uint32_t h=0,*mm=(uint32_t*)m3_GetMemory(m,&sz,0);for(z=0;z<(int)sz/4;z++)h=h*31+mm[z];
  sprintf(got+strlen(got)," %x",h);for(z=0;z<4;z++)sprintf(got+strlen(got),",%llx",z<2?(unsigned long long)(unsigned)m->globals[z].i32Value:(unsigned long long)m->globals[z].i64Value);
  if(strcmp(got,want)){printf("%u %s got %s want %s\n",i,nm,got,want);bad++;stop=1;}}
 if(bad>12)break;
 m3_FreeRuntime(rt);free(w);}
clock_gettime(CLOCK_MONOTONIC,&b);
printf("modules %u calls %d traps %d bad %d native %u refused %u ms %ld\n",i,calls,traps,bad,m3_jitDone,m3_jitRefused,(b.tv_sec-a.tv_sec)*1000+(b.tv_nsec-a.tv_nsec)/1000000);return bad!=0;}
