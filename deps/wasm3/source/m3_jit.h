//
//  m3_jit.h
//
//  NetSurf: integer WebAssembly functions translated to ARM code when they are
//  first called.  See m3_jit.c.
//

#ifndef m3_jit_h
#define m3_jit_h

#include "m3_env.h"

d_m3BeginExternC

// set to leave everything to the interpreter
extern bool m3_jitDisabled;

// functions translated, and refused, so far
extern u32 m3_jitDone, m3_jitRefused;

// Called with a validated function: gives it native code, if it can be done.
bool m3Jit_Compile (IM3Function io_function);

// The module goes away.
void m3Jit_Free (IM3Module i_module);

d_m3EndExternC

#endif // m3_jit_h
