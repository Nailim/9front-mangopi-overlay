/*
 * D1 thermal sensor.  temp: "MILLIDEGREES raw COUNT cal 0xCAL" for the
 * CPU die sensor; fuse: the first 16 fuse words, to check where the
 * factory calibration is.  T = (2800 - count) / 14.85 degrees C.
 */
#include "u.h"
#include "../port/lib.h"
#include "mem.h"
#include "dat.h"
#include "fns.h"
#include "io.h"
#include "../port/error.h"

enum {
	/* THS registers, word offsets */
	Tctrl	= 0x00/4,
	Ten	= 0x04/4,
	Tper	= 0x08/4,
	Tints	= 0x20/4,
	Tfilter	= 0x30/4,
	Tcdata	= 0xa0/4,
	Tdata	= 0xc0/4,

	/* SID: fuse words are read directly here (offset checked with the fuse file) */
	Fuseoff	= 0x200/4,
	Calword	= 0x14/4,

	Thsbgr	= 0x9fc/4,		/* CCU: gate bit 0, reset bit 16 */

	Qdir = 0,
	Qtemp,
	Qfuse,
};

static Dirtab tempdir[] = {
	".",		{Qdir, 0, QTDIR},	0,	DMDIR|0555,
	"temp",		{Qtemp},		0,	0444,
	"fuse",		{Qfuse},		0,	0444,
};

static ulong *thsregs;
static ulong *sidregs;
static ulong calval;
static QLock templock;
static int thsup;

static long
tempmc(int raw)
{
	return 188552 - (long)raw*673/10;
}

static void
thshw(void)
{
	ulong *ccu;
	ulong w;
	long ft, sreg, cd;
	int i;

	ccu = KADDR(PHYSCCU);
	thsregs = KADDR(PHYSTHS);
	sidregs = KADDR(PHYSSID);

	ccu[Thsbgr] &= ~(1<<16 | 1<<0);
	ccu[Thsbgr] |= 1<<16;           /* reset released */
	ccu[Thsbgr] |= 1<<0;            /* clock on */

	thsregs[Tctrl] = 0x01df002f;
	thsregs[Tper] = 0x0003a000;
	thsregs[Tfilter] = 0x05;        /* filter on, average of 4 */

	w = sidregs[Fuseoff + Calword];
	ft = (w & 0xfff) * 100;         /* factory temperature, mC */
	sreg = (w >> 16) & 0xfff;       /* sensor count at that temperature */
	calval = 0x800;
	if(sreg != 0){
		cd = 0x800 - ((tempmc(sreg) - ft) * 10 / 673);
		if(cd > 0 && cd <= 0xfff)
			calval = cd;
	}
	thsregs[Tcdata] = calval;

	thsregs[Ten] = 1;
	for(i = 0; i < 100 && (thsregs[Tints] & 1) == 0; i++)
		microdelay(1000);
	thsup = 1;
}

static Chan*
tempattach(char *spec)
{
	qlock(&templock);
	if(!thsup)
		thshw();
	qunlock(&templock);
	return devattach('T', spec);
}

static Walkqid*
tempwalk(Chan *c, Chan *nc, char **name, int nname)
{
	return devwalk(c, nc, name, nname, tempdir, nelem(tempdir), devgen);
}

static int
tempstat(Chan *c, uchar *dp, int n)
{
	return devstat(c, dp, n, tempdir, nelem(tempdir), devgen);
}

static Chan*
tempopen(Chan *c, int omode)
{
	return devopen(c, omode, tempdir, nelem(tempdir), devgen);
}

static void
tempclose(Chan*)
{
}

static long
tempread(Chan *c, void *a, long n, vlong off)
{
	char buf[256], *s, *e, *sign;
	long mc;
	int i, raw;

	switch((ulong)c->qid.path){
	case Qdir:
		return devdirread(c, a, n, tempdir, nelem(tempdir), devgen);
	case Qtemp:
		raw = thsregs[Tdata] & 0xfff;
		mc = tempmc(raw);
		sign = mc < 0 ? "-" : "";
		if(mc < 0)
			mc = -mc;
		snprint(buf, sizeof buf, "%s%ld.%ld C %s%ld mC raw %d cal %#lux\n",
			sign, mc/1000, (mc%1000)/100, sign, mc, raw, calval);
		return readstr(off, a, n, buf);
	case Qfuse:
		s = buf;
		e = buf + sizeof buf;
		for(i = 0; i < 16; i++)
			s = seprint(s, e, "%2d %8.8lux\n", i, sidregs[Fuseoff + i]);
		return readstr(off, a, n, buf);
	}
	error(Egreg);
	// return 0;	// no return from error
}

static long
tempwrite(Chan*, void*, long, vlong)
{
	error(Eperm);
	// return 0;	// no return from error
}

Dev tempdevtab = {
	'T',
	"temp",

	devreset,
	devinit,
	devshutdown,
	tempattach,
	tempwalk,
	tempstat,
	tempopen,
	devcreate,
	tempclose,
	tempread,
	devbread,
	tempwrite,
	devbwrite,
	devremove,
	devwstat,
};
