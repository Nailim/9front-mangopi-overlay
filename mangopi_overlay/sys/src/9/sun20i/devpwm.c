/*
 * D1 PWM on fixed pins: pwm2 = DS2 LED (PD18, channel 2),
 * pwm0 = header pin 12 (PB5, channel 0).
 * 
 * The channel's clock is the 24 MHz oscillator, divided only by the 
 * channel prescaler (1..256), so periods run from 83 ns 
 * (one 24 MHz clock is 41.7 ns, so a period needs at least 2) up to 0.7 s.
 *
 * Each file takes: "period NS", "duty NS", "enable", "disable";
 * a read shows the settings.  Writing PD18 with #G takes the LED
 * back from the PWM.
 */
#include "u.h"
#include "../port/lib.h"
#include "mem.h"
#include "dat.h"
#include "fns.h"
#include "io.h"
#include "../port/error.h"

enum {
	/* PWM registers, word offsets */
	Pper	= 0x80/4,	/* enable bits */
	Pcgr	= 0x40/4,	/* clock gating bits */
	Pccr	= 0x20/4,	/* pair clock config, + pair */
	Pcr	= 0x100/4,		/* + ch*8 */
	Ppr	= 0x104/4,		/* + ch*8 */

	/* Pcr */
	Acthigh	= 1<<8,
	Busy	= 1<<11,

	/* CCU */
	Pwmbgr	= 0x7ac/4,	/* gate bit 0, reset bit 16 */

	Pwmclk	= 24,		/* clocks per microsecond */
	Maxcnt	= 65536,
	Maxdiv	= 256,

	Fpwm	= 5,
	Foff	= 0xf,

	Qdir	= 0,
};

typedef struct Chan_ Chan_;
struct Chan_
{
	char	*name;
	int	ch;
	char	port;
	int	pin;
	int	func;
	vlong	period;		/* ns */
	vlong	duty;		/* ns */
	int	on;
};

static Chan_ chans[] = {
	{"pwm2", 2, 'D', 18, 5, 1000000, 0, 0},		/* DS2 LED */
	{"pwm0", 0, 'B', 5, 5, 1000000, 0, 0},		/* header pin 12 */
};

static Dirtab pwmdir[1+nelem(chans)];

static QLock pwmlock;
static ulong *pwm;
static int hwup;

static void
pinfunc(Chan_ *c, int f)
{
	ulong *r;
	int i, sh;

	r = (ulong*)KADDR(PHYSPIO + (c->port - 'A')*0x30);
	i = c->pin/8;
	sh = (c->pin%8)*4;
	r[i] = r[i] & ~(0xf<<sh) | f<<sh;
}

/* program prescaler, period and duty from the stored nanoseconds */
static void
apply(Chan_ *c)
{
	vlong t, cyc, act;
	int k, i;
	ulong *pcr, *ppr;

	t = c->period * Pwmclk / 1000;		/* 24 MHz clocks */
	if(t < 2)
		error("pwm: period too short");
	k = (t + Maxcnt - 1) / Maxcnt;
	if(k > Maxdiv)
		error("pwm: period too long");
	cyc = t / k;
	act = c->duty * Pwmclk / 1000 / k;
	if(act > cyc)
		act = cyc;

	pcr = pwm + Pcr + c->ch*8;
	ppr = pwm + Ppr + c->ch*8;
	for(i = 0; i < 1000 && (*pcr & Busy); i++)
		microdelay(1);
	*pcr = Acthigh | (k-1);
	*ppr = (cyc-1)<<16 | act;
}

static void
setenable(Chan_ *c, int on)
{
	if(on){
		apply(c);
		pwm[Pcgr] |= 1<<c->ch;
		pwm[Pper] |= 1<<c->ch;
		pinfunc(c, c->func);
	}else{
		pwm[Pper] &= ~(1<<c->ch);
		pinfunc(c, Foff);
	}
	c->on = on;
}

static void
pwmhw(void)
{
	ulong *ccu;
	int i;

	ccu = KADDR(PHYSCCU);
	pwm = KADDR(PHYSPWM);

	ccu[Pwmbgr] &= ~(1<<16 | 1<<0);
	ccu[Pwmbgr] |= 1<<16;		/* reset released */
	ccu[Pwmbgr] |= 1<<0;		/* clock on */
	for(i = 0; i < 4; i++)
		pwm[Pccr+i] = 0;		/* HOSC, no divide */
	hwup = 1;
}

static void
pwmcmd(Chan_ *c, Cmdbuf *cb)
{
	vlong v;

	if(cb->nf == 1){
		if(strcmp(cb->f[0], "enable") == 0)
			setenable(c, 1);
		else if(strcmp(cb->f[0], "disable") == 0)
			setenable(c, 0);
		else
			error(Ebadctl);
		return;
	}
	if(cb->nf != 2)
		error(Ebadctl);
	v = strtoul(cb->f[1], nil, 0);
	if(v < 0 || v > 2000000000LL)
		error(Ebadarg);
	if(strcmp(cb->f[0], "period") == 0){
		c->period = v;
	}else if(strcmp(cb->f[0], "duty") == 0){
		if(v > c->period)
			error("pwm: duty longer than period");
		c->duty = v;
	}else
		error(Ebadctl);
	if(c->on)
		apply(c);
}

static void
pwminit(void)
{
	int i;

	strcpy(pwmdir[0].name, ".");
	pwmdir[0].qid.path = Qdir;
	pwmdir[0].qid.type = QTDIR;
	pwmdir[0].perm = DMDIR|0555;
	for(i = 0; i < nelem(chans); i++){
		strncpy(pwmdir[1+i].name, chans[i].name, KNAMELEN-1);
		pwmdir[1+i].qid.path = 1+i;
		pwmdir[1+i].perm = 0660;
	}
}

static Chan*
pwmattach(char *spec)
{
	qlock(&pwmlock);
	if(!hwup)
		pwmhw();
	qunlock(&pwmlock);
	return devattach('W', spec);
}

static Walkqid*
pwmwalk(Chan *c, Chan *nc, char **name, int nname)
{
	return devwalk(c, nc, name, nname, pwmdir, nelem(pwmdir), devgen);
}

static int
pwmstat(Chan *c, uchar *dp, int n)
{
	return devstat(c, dp, n, pwmdir, nelem(pwmdir), devgen);
}

static Chan*
pwmopen(Chan *c, int omode)
{
	return devopen(c, omode, pwmdir, nelem(pwmdir), devgen);
}

static void
pwmclose(Chan*)
{
}

static long
pwmread(Chan *c, void *a, long n, vlong off)
{
	char buf[96];
	Chan_ *p;

	if((ulong)c->qid.path == Qdir)
		return devdirread(c, a, n, pwmdir, nelem(pwmdir), devgen);
	p = &chans[(ulong)c->qid.path - 1];
	qlock(&pwmlock);
	snprint(buf, sizeof buf, "period %lld duty %lld %s\n", p->period,
		p->duty, p->on ? "enabled" : "disabled");
	qunlock(&pwmlock);
	return readstr(off, a, n, buf);
}

static long
pwmwrite(Chan *c, void *a, long n, vlong)
{
	Cmdbuf *cb;
	Chan_ *p;

	if((ulong)c->qid.path == Qdir)
		error(Eisdir);
	p = &chans[(ulong)c->qid.path - 1];
	cb = parsecmd(a, n);
	if(waserror()){
		free(cb);
		nexterror();
	}
	qlock(&pwmlock);
	if(waserror()){
		qunlock(&pwmlock);
		nexterror();
	}
	pwmcmd(p, cb);
	poperror();
	qunlock(&pwmlock);
	poperror();
	free(cb);
	return n;
}

Dev pwmdevtab = {
	'W',
	"pwm",

	devreset,
	pwminit,
	devshutdown,
	pwmattach,
	pwmwalk,
	pwmstat,
	pwmopen,
	devcreate,
	pwmclose,
	pwmread,
	devbread,
	pwmwrite,
	devbwrite,
	devremove,
	devwstat,
};
