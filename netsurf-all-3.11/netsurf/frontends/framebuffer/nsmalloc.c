/*
 * Process-wide allocator for the webOS build: Doug Lea's dlmalloc 2.8.6
 * (dlmalloc.inc, MIT-0) with inline spin locks.
 *
 * The webOS jail preloads libptmalloc3, which takes a pthread mutex on
 * every call (through the kernel's atomic helper on this glibc): about a
 * quarter of the CPU on script-heavy pages.  Symbols defined by the
 * executable come first in the lookup scope, so these replace it for the
 * whole process, the libraries and other threads included.
 */

#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wcast-align"
#pragma GCC diagnostic ignored "-Wmissing-prototypes"
#pragma GCC diagnostic ignored "-Wmissing-declarations"
#pragma GCC diagnostic ignored "-Wstrict-prototypes"
#pragma GCC diagnostic ignored "-Wold-style-definition"
#pragma GCC diagnostic ignored "-Wredundant-decls"
#pragma GCC diagnostic ignored "-Wnested-externs"
#pragma GCC diagnostic ignored "-Wpointer-arith"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wcast-qual"
#pragma GCC diagnostic ignored "-Wbad-function-cast"
#pragma GCC diagnostic ignored "-Wundef"

/* GCC folds dlcalloc's malloc + memset(0) into a call to calloc, which is
 * dlcalloc itself: an endless loop.  Nor may it turn loops into memset or
 * memcpy calls (harmless, but keep the allocator self-contained). */
#pragma GCC optimize ("no-optimize-strlen", "no-tree-loop-distribute-patterns")

#define USE_LOCKS 1
#define USE_SPIN_LOCKS 1
#define HAVE_MORECORE 0			/* mmap only: no sbrk interplay */
#define DEFAULT_GRANULARITY ((size_t) 128U * 1024U)
#define MAX_RELEASE_CHECK_RATE 255	/* return empty segments sooner */
#define DEFAULT_MMAP_THRESHOLD ((size_t) 256U * 1024U)
#define DEFAULT_TRIM_THRESHOLD ((size_t) 2U * 1024U * 1024U)
#define MALLOC_FAILURE_ACTION errno = ENOMEM;
#define ABORT_ON_ASSERT_FAILURE 1

#include "dlmalloc.inc"
