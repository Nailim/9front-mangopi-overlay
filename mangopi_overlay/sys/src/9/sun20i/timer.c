#include "u.h"
#include "../port/lib.h"
#include "mem.h"
#include "dat.h"
#include "fns.h"
#include "io.h"

/*
 * Allwinner D1 timer0: the kernel clock tick (HZ).
 * Only timer0 is used; the other timers are untouched.
 */

enum {
	ModeContinuous	= 0<<7,
	ModeSingle	= 1<<7,		/* count down once and stop, vs auto-reload */
	Div1		= 0<<4,
	SrcHosc		= 1<<2,		/* 24MHz - matches TIMEBASEFREQ */
	Reload		= 1<<1,
	Enable		= 1<<0,

	Timer0Irq	= 1<<0,
};

enum {
	MinPeriod	= TIMEBASEFREQ/(100*HZ),	/* 100us - don't livelock */
	MaxPeriod	= TIMEBASEFREQ/HZ,			/* one tick, 10ms */
};

typedef struct Timerregs Timerregs;
struct Timerregs
{
	ulong	irqen;
	ulong	irqsta;
	uchar	pad[8];
	ulong	ctl0;
	ulong	intv0;
	ulong	cur0;
	uchar	pad0[4];
	ulong	ctl1;
	ulong	intv1;
	ulong	cur1;
};

/*
 * Measure the cycle counter against the 24MHz timebase rather than trusting a constant.
 */
static void
cyclefreqinit(void)
{
	uvlong tstart, tend, c0, c1;

	tstart = rdtime();
	do {
		c0 = rdcycle();
	} while(rdtime() == tstart);	/* align to a timebase tick */

	tend = tstart + TIMEBASEFREQ/100;	/* 10ms */
	do {
		c1 = rdcycle();
	} while(rdtime() < tend);

	m->cyclefreq = (c1 - c0) * 100;
	m->cpuhz = m->cyclefreq;
	m->cpumhz = (m->cyclefreq + 500000) / 1000000;
}

uvlong
fastticks(uvlong* hz)
{
    if(hz != nil)
		*hz = TIMEBASEFREQ;
	return rdtime();
}

/* 24 MHz timebase: 24 ticks per µs. Truncates like the other ports (~71 min wrap). */
ulong
µs(void)
{
	return fastticks(nil) / (TIMEBASEFREQ/1000000);
}

void
timer0init(ulong ticks)
{
	Timerregs *tr = (Timerregs*)KADDR(PHYSTIMER);

	tr->intv0 = ticks;
	tr->ctl0 = ModeContinuous|Div1|SrcHosc|Reload|Enable;
	tr->irqen |= Timer0Irq;

	cyclefreqinit();

	plicenable(TIMER0IRQ, 1);
}

void
timer0ack(void)
{
	Timerregs *tr = (Timerregs*)KADDR(PHYSTIMER);
	ulong sta;

	tr->irqsta = Timer0Irq;
	sta = tr->irqsta;	/* readback - forces the clear to fully take effect */
	USED(sta);
}

void
timer0set(ulong ticks)
{
	Timerregs *tr = (Timerregs*)KADDR(PHYSTIMER);

	tr->intv0 = ticks;
	tr->ctl0 = ModeSingle|Div1|SrcHosc|Reload|Enable;
}

void
timer0stop(void)
{
	Timerregs *tr = (Timerregs*)KADDR(PHYSTIMER);

	tr->irqen &= ~Timer0Irq;
	tr->ctl0 = 0;
	timer0ack();
}

void
timerset(uvlong when)
{
	vlong period;

	period = when - fastticks(nil);
	if(period < MinPeriod)
		period = MinPeriod;
	else if(period > MaxPeriod)
		period = MaxPeriod;

	timer0set(period);
}

ulong
perfticks(void)
{
	return rdtime();
}
