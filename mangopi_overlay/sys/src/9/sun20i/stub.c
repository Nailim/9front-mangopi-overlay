#include "u.h"
#include "../port/lib.h"
#include "mem.h"
#include "dat.h"
#include "fns.h"
#include "io.h"
#include "../port/error.h"
#include "pool.h"

int
isaconfig(char*, int, ISAConf*)
{
	return 0;
}

/* ../port/sysfile.c */
void
evenaddr(uintptr addr)
{
    if(addr & 3){
		postnote(up, 1, "sys: odd address", NDebug);
		error(Ebadarg);
	}
}

/* ../port/sysproc.c */
void
procfork(Proc*)
{
    /* stub: no arch-specific per-process state is copied at fork yet */
}


/* kernel */
void
dumpstack(void)
{
    /* no stack trace yet - must not panic, panic() calls this */
    // panic("dumpstack");
}
uvlong
fastticks(uvlong* hz)
{
    // panic("fastticks");
    if(hz != nil)
		*hz = TIMEBASEFREQ;
	return rdtime();
}

ulong
µs(void)
{
    panic("µs");
}


void
kprocchild(Proc *p, void (*entry)(void))
{
    p->sched.pc = (uintptr)entry;
	p->sched.sp = (uintptr)p - 16;		/* 16 clear bytes: a callee may spill its first arg to sp+8 */
	*(void**)p->sched.sp = kprocchild;	/* fake saved pc, for getcallerpc */
}


/* not used by anything yet */
void
callwithureg(void(*)(Ureg*))
{
    panic("callwithureg");
}
