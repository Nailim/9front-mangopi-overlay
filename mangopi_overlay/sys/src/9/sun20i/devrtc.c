/*
 * The D1 board has no battery-backed RTC.
 * Fake a crude one: a seconds counter seeded from the kernel
 * build time (kerndate) and advanced once a second.
 * Modelled on the fake RTC in blstuart's Raspberry Pi port (plan9.io contrib).
 * Not kept across reboots, bootrc reads #r/rtc into /dev/time.
 */
#include	"u.h"
#include	"../port/lib.h"
#include	"../port/error.h"
#include	"mem.h"
#include	"dat.h"
#include	"fns.h"

enum{
	Qdir = 0,
	Qrtc,
};

static Dirtab rtcdir[] = {
	".",	{Qdir, 0, QTDIR},	0,	0555,
	"rtc",	{Qrtc, 0},		0,	0664,
};

extern ulong kerndate;		/* generated into sun20i.c, see port/mkdevc */

static ulong rtcsecs;

static void
rtctick(void)
{
	rtcsecs++;
}

static void
rtcinit(void)
{
	rtcsecs = kerndate;
	addclock0link(rtctick, 1000);
}

static Chan*
rtcattach(char *spec)
{
	return devattach('r', spec);
}

static Walkqid*
rtcwalk(Chan *c, Chan *nc, char **name, int nname)
{
	return devwalk(c, nc, name, nname, rtcdir, nelem(rtcdir), devgen);
}

static int
rtcstat(Chan *c, uchar *dp, int n)
{
	return devstat(c, dp, n, rtcdir, nelem(rtcdir), devgen);
}

static Chan*
rtcopen(Chan *c, int omode)
{
	omode = openmode(omode);
	if((ulong)c->qid.path == Qrtc && omode != OREAD && strcmp(up->user, eve) != 0)
		error(Eperm);
	return devopen(c, omode, rtcdir, nelem(rtcdir), devgen);
}

static void
rtcclose(Chan*)
{
}

static long
rtcread(Chan *c, void *a, long n, vlong off)
{
	if(c->qid.type & QTDIR)
		return devdirread(c, a, n, rtcdir, nelem(rtcdir), devgen);
	if((ulong)c->qid.path == Qrtc)
		return readnum((ulong)off, a, n, rtcsecs, 12);
	error(Ebadarg);
	return 0;
}

static long
rtcwrite(Chan *c, void *a, long n, vlong)
{
	char b[13];
	ulong i;

	if((ulong)c->qid.path != Qrtc)
		error(Eperm);
	if(n <= 0 || n >= sizeof b)
		error(Ebadarg);
	memmove(b, a, n);
	b[n] = 0;
	i = strtoul(b, nil, 0);
	if(i == 0)
		error(Ebadarg);
	rtcsecs = i;
	return n;
}

Dev rtcdevtab = {
	'r',
	"rtc",

	devreset,
	rtcinit,
	devshutdown,
	rtcattach,
	rtcwalk,
	rtcstat,
	rtcopen,
	devcreate,
	rtcclose,
	rtcread,
	devbread,
	rtcwrite,
	devbwrite,
	devremove,
	devwstat,
};
