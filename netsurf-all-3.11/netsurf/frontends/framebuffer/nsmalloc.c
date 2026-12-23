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

/*
 * malloc_trim() only gives back memory from the top of the heap: after a big
 * page is left, one small block up there kept tens of MB of free chunks
 * below it resident.  This drops the whole pages inside the large free
 * chunks; they stay part of the heap and read as zeroes when used again
 * (the allocator keeps nothing in the inside of a free chunk).
 * \param least  size of the free chunks worth a look, 12 kB or more
 * Returns the number of bytes dropped.
 */
size_t ns_malloc_release(size_t least);
size_t ns_malloc_release(size_t least)
{
	const size_t page = 4096;
	size_t dropped = 0;
	msegmentptr s;

	ensure_initialization();
	if (!is_initialized(gm) || PREACTION(gm))
		return 0;
	for (s = &gm->seg; s != 0; s = s->next) {
		mchunkptr q = align_as_chunk(s->base);
		while (segment_holds(s, q) && q != gm->top &&
		       q->head != FENCEPOST_HEAD) {
			size_t sz = chunksize(q);
			if (!is_inuse(q) && sz >= least) {
				/* past the free chunk's own links, up to
				 * the size kept in its last word */
				size_t a = ((size_t) q + sizeof(tchunk) +
						page - 1) & ~(page - 1);
				size_t b = ((size_t) q + sz) & ~(page - 1);
				if (b > a && madvise((void *) a, b - a,
						MADV_DONTNEED) == 0)
					dropped += b - a;
			}
			q = next_chunk(q);
		}
	}
	POSTACTION(gm);
	return dropped;
}
