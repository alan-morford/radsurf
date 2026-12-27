/*
 * Process-wide allocator for the webOS build: Doug Lea's dlmalloc 2.8.6
 * (dlmalloc.inc, MIT-0) with inline spin locks.
 *
 * The webOS jail preloads libptmalloc3, which takes a pthread mutex on
 * every call (through the kernel's atomic helper on this glibc): about a
 * quarter of the CPU on script-heavy pages.  Symbols defined by the
 * executable come first in the lookup scope, so these replace it for the
 * whole process, the libraries and other threads included.
 *
 * The locks cost a fifth of the time of scripts, and nearly everything is
 * allocated and freed by the main thread.  So that one has a heap to itself,
 * without a lock; the others (the resolver's, SDL's, PDL's) share a second,
 * locked one inside a range of addresses of its own.  What is freed by the
 * other side:
 *  - the main thread frees a block of the second heap itself, with its lock;
 *  - another thread puts a block of the main heap on a list, and the main
 *    thread frees it at its next malloc.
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
#pragma GCC diagnostic ignored "-Wunused-function"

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

#define MSPACES 1
#define USE_DL_PREFIX 1
#define DLMALLOC_EXPORT static

#include "dlmalloc.inc"

#include <pthread.h>
#include <sched.h>

#define NS_LIKELY(x) __builtin_expect(!!(x), 1)

/* The main thread is told by its stack: it is the highest thing in the
 * address space, and mmap() (where the other stacks come from) starts at
 * least 128 MB below the top. */
#define MAIN_STACK_ROOM ((size_t) 64U << 20)
static size_t main_low;		/* 0 until the first call, by the main thread */

#define TH_SIZE ((size_t) 32U << 20)
/* (no block is within TH_SIZE of this first value) */
static size_t th_base = (size_t) 0 - TH_SIZE;
static mspace th_heap;		/* the other threads' */
static int th_making;

struct ns_freed {
	struct ns_freed *next;
};
static struct ns_freed *volatile main_freed;	/* by other threads */

static inline __attribute__((always_inline)) size_t ns_sp(void)
{
#ifdef __arm__
	register size_t sp __asm__("sp");
	return sp;
#else
	return (size_t) __builtin_frame_address(0);
#endif
}

static __attribute__((noinline)) int ns_first_call(size_t sp)
{
	ensure_initialization();
	disable_lock(gm);
	main_low = sp - MAIN_STACK_ROOM;
	return 1;
}

static inline __attribute__((always_inline)) int ns_on_main(void)
{
	size_t sp = ns_sp();
	if (NS_LIKELY(main_low != 0))
		return sp >= main_low;
	return ns_first_call(sp);
}

static inline __attribute__((always_inline)) int ns_is_th(const void *p)
{
	return (size_t) p - th_base < TH_SIZE;
}

static mspace ns_th(void)
{
	mspace h = __atomic_load_n(&th_heap, __ATOMIC_ACQUIRE);

	if (h != 0)
		return h;
	while (__sync_lock_test_and_set(&th_making, 1))
		sched_yield();
	h = th_heap;
	if (h == 0) {
		void *a = mmap(0, TH_SIZE, PROT_READ | PROT_WRITE,
				MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE,
				-1, 0);
		if (a != MAP_FAILED) {
			h = create_mspace_with_base(a, TH_SIZE, 1);
			/* all of it stays in the range */
			mspace_track_large_chunks(h, 1);
			mspace_set_footprint_limit(h, TH_SIZE);
			__atomic_store_n(&th_base, (size_t) a,
					__ATOMIC_RELEASE);
			__atomic_store_n(&th_heap, h, __ATOMIC_RELEASE);
		}
	}
	__sync_lock_release(&th_making);
	return h;
}

static __attribute__((noinline)) void ns_free_listed(void)
{
	struct ns_freed *f = __atomic_exchange_n(&main_freed, NULL,
			__ATOMIC_ACQ_REL), *next;

	for (; f != NULL; f = next) {
		next = f->next;
		dlfree(f);
	}
}

/* free, when it is not the main thread's block freed by the main thread */
static __attribute__((noinline)) void ns_free_other(void *p, int on_main)
{
	struct ns_freed *f = p;

	if (p == NULL)
		return;
	if (ns_is_th(p)) {
		mspace_free(th_heap, p);
		return;
	}
	(void) on_main;
	f->next = main_freed;
	while (!__atomic_compare_exchange_n(&main_freed, &f->next, f, 0,
			__ATOMIC_RELEASE, __ATOMIC_RELAXED))
		;
}

static __attribute__((noinline)) void *ns_malloc_th(size_t n)
{
	mspace h = ns_th();
	return h != 0 ? mspace_malloc(h, n) : NULL;
}

void *malloc(size_t n)
{
	if (NS_LIKELY(ns_on_main())) {
		if (main_freed != NULL)
			ns_free_listed();
		return dlmalloc(n);
	}
	return ns_malloc_th(n);
}

void free(void *p)
{
	int m = ns_on_main();

	if (NS_LIKELY(m && !ns_is_th(p)))
		dlfree(p);
	else
		ns_free_other(p, m);
}

void *calloc(size_t n, size_t size)
{
	mspace h;

	if (NS_LIKELY(ns_on_main()))
		return dlcalloc(n, size);
	h = ns_th();
	return h != 0 ? mspace_calloc(h, n, size) : NULL;
}

void *realloc(void *p, size_t n)
{
	int m = ns_on_main();
	size_t had;
	void *q;

	if (NS_LIKELY(m && !ns_is_th(p)))
		return dlrealloc(p, n);
	if (p == NULL)
		return ns_malloc_th(n);
	if (!m && ns_is_th(p))
		return mspace_realloc(th_heap, p, n);
	/* a block of the other side: it moves to this one */
	q = malloc(n);
	if (q == NULL)
		return NULL;
	had = dlmalloc_usable_size(p);
	memcpy(q, p, had < n ? had : n);
	ns_free_other(p, m);
	return q;
}

void *memalign(size_t align, size_t n)
{
	mspace h;

	if (ns_on_main())
		return dlmemalign(align, n);
	h = ns_th();
	return h != 0 ? mspace_memalign(h, align, n) : NULL;
}

int posix_memalign(void **pp, size_t align, size_t n)
{
	void *p;

	if (align < sizeof(void *) || (align & (align - 1)) != 0)
		return EINVAL;
	p = memalign(align, n);
	if (p == NULL)
		return ENOMEM;
	*pp = p;
	return 0;
}

void *valloc(size_t n)
{
	return memalign(4096, n);
}

void *pvalloc(size_t n)
{
	return memalign(4096, (n + 4095) & ~(size_t) 4095);
}

size_t malloc_usable_size(void *p)
{
	return dlmalloc_usable_size(p);
}

/* (these are about the main thread's heap, and for it to call) */
struct mallinfo mallinfo(void)
{
	return dlmallinfo();
}

int malloc_trim(size_t pad)
{
	if (!ns_on_main())
		return 0;
	ns_free_listed();
	return dlmalloc_trim(pad);
}

int mallopt(int param, int value)
{
	return dlmallopt(param, value);
}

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
