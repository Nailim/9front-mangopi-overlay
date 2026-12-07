#include "u.h"
#include "../port/lib.h"
#include "mem.h"
#include "dat.h"
#include "fns.h"
#include "io.h"
#include "../port/error.h"
#include "../port/audioif.h"

enum {
	/* CCU word indexes */
	PllAudio0	= 0x078/4,
	I2sClk		= 0xa10/4,		/* +n */
	I2sBgr		= 0xa20/4,

	PllEn		= 1<<31,
	PllLdo		= 1<<30,
	PllLockEn	= 1<<29,
	PllLock		= 1<<28,
	PllOut		= 1<<27,
	PllAudio0Val	= PllEn|PllLdo|PllOut | 0x14<<16 | 0x55<<8,
			/* 24 MHz * 86 / 21 / 4 = 24.5714 MHz at 1X */

	ClkGate		= 1<<31,		/* mux 0 = PLL_AUDIO0 1X, M=1, N=1 */

	/* I2S registers, byte offsets */
	Ctl		= 0x00,
	Fmt0		= 0x04,
	Fmt1		= 0x08,
	Fctl		= 0x14,
	Fsta		= 0x18,
	Txfifo		= 0x20,
	Clkd		= 0x24,
	Txcnt		= 0x28,
	Chcfg		= 0x30,
	Tx0chsel	= 0x34,
	Tx0chmap0	= 0x44,
	Tx0chmap1	= 0x48,

	Gen		= 1<<0,
	Txen		= 1<<2,
	LeftMode	= 1<<4,			/* MODE_SEL 01, offset 1 = I2S */
	Dout0En		= 1<<8,
	LrckOut		= 1<<17,
	BclkOut		= 1<<18,
	LrckInv		= 1<<19,		/* the HDMI core needs LRCK inverted */

	Ftx		= 1<<25,			/* flush TXFIFO */
	Txecnt		= 16,			/* FSTA TXE_CNT shift, 8 bits */

	Bdiv8		= 5<<4,			/* BCLK = MCLK/8 = 64 fs */
	Mdiv1		= 1,
	Period32	= 31<<8,		/* LRCK_PERIOD: 32 BCLKs per channel */
	Res16		= 3<<4,			/* 16-bit samples */
	Slot32		= 7,			/* 32-bit slots */

	PllAudio0Pat	= 0x178/4,
	PllSdm		= 1<<24,

	/* 24 MHz * 22.5792 (fractional) / 6 / 4 = 22.5792 MHz at 1X */
	PllAudio0Val441	= PllEn|PllLdo|PllOut|PllSdm | 5<<16 | 21<<8,
	Pat441		= 0xc001288d,
};

static int
audioclock(int n,  int hz)
{
	ulong *ccu;
	int i;

	ccu = KADDR(PHYSCCU);
	ccu[I2sClk+n] = 0;
	ccu[PllAudio0] = PllLdo;	/* PLL off while changing */
	ccu[PllAudio0Pat] = hz == 44100 ? Pat441 : 0;
	ccu[PllAudio0] = hz == 44100 ? PllAudio0Val441 : PllAudio0Val;
	ccu[PllAudio0] &= ~PllLockEn;
	ccu[PllAudio0] |= PllLockEn;
	for(i = 0; i < 100000; i++)
		if(ccu[PllAudio0] & PllLock)
			break;
	if(i == 100000){
		print("audio: PLL_AUDIO0 no lock, %#.8lux\n", ccu[PllAudio0]);
		return -1;
	}
	ccu[I2sClk+n] = ClkGate;
	ccu[I2sBgr] |= 1<<n | 1<<(16+n);	/* bus gate, reset released */
	return 0;
}

static void
i2sinit(ulong *r)
{
	r[Ctl/4] = LrckOut|BclkOut;	/* everything disabled, master */
	r[Fctl/4] |= Ftx;			/* flush */
	r[Txcnt/4] = 0;

	r[Clkd/4] = Bdiv8|Mdiv1;
	r[Fmt0/4] = LrckInv|Period32|Res16|Slot32;
	r[Fmt1/4] = 0x30;			/* reset value: MSB first, zero pad */
	r[Chcfg/4] = 1;				/* 2 slots between CPU and FIFO */
	r[Tx0chsel/4] = 1<<20 | 1<<16 | 3;	/* I2S offset 1, 2 slots, both on */
	r[Tx0chmap1/4] = 0x10;		/* slot 0 <- sample 0, slot 1 <- sample 1 */
	r[Tx0chmap0/4] = 0;

	r[Ctl/4] = LrckOut|BclkOut|Dout0En|LeftMode|Txen|Gen;
}



enum {
	Ista		= 0x0c,
	Intctl		= 0x1c,

	Txei		= 1<<4,			/* FIFO below trigger level (64) */
	Txflags		= 1<<5 | 1<<6,	/* overrun, underrun: W1C */

	Nring		= 32*1024,		/* power of 2, multiple of 4 */
};

typedef struct Ctlr Ctlr;
struct Ctlr
{
	Lock;					/* Intctl, ri */
	Rendez	rz;				/* writer sleeps here */
	Audio	*adev;
	ulong	*r;
	ulong	ri, wi;			/* free running byte counts */
	ulong	nintr, ndry;
	uchar	ring[Nring];
};

static Ctlr d1ctlr;

static void
d1intr(Ureg*, void *a)
{
	Ctlr *c;
	ulong *r;
	uchar *p;
	int space;

	c = a;
	r = c->r;
	ilock(c);
	c->nintr++;
	space = (r[Fsta/4] >> Txecnt) & 0xff;
	for(; space >= 2 && c->wi - c->ri >= 4; space -= 2){
		p = c->ring + c->ri % Nring;
		r[Txfifo/4] = (ulong)p[0]<<16 | (ulong)p[1]<<24;	/* left */
		r[Txfifo/4] = (ulong)p[2]<<16 | (ulong)p[3]<<24;	/* right */
		c->ri += 4;
	}
	if(c->wi - c->ri < 4){		/* ran dry: stop interrupting */
		r[Intctl/4] &= ~Txei;
		c->ndry++;
	}
	r[Ista/4] = Txflags;
	iunlock(c);
	wakeup(&c->rz);
}

static void
d1kick(Ctlr *c)
{
	ilock(c);
	if(c->wi - c->ri >= 4)
		c->r[Intctl/4] |= Txei;
	iunlock(c);
}

static int
room(void *a)
{
	Ctlr *c = a;

	return c->wi - c->ri < Nring;
}

static int
caughtup(void *a)
{
	Ctlr *c = a;

	return c->adev->delay <= 0 || c->wi - c->ri <= c->adev->delay*4;
}

static int
drained(void *a)
{
	Ctlr *c = a;

	return c->wi - c->ri < 4;
}

static long
d1write(Audio *adev, void *vp, long n, vlong)
{
	Ctlr *c;
	uchar *p, *e;
	long m, i;

	c = adev->ctlr;
	p = vp;
	e = p + n;
	while(p < e){
		m = Nring - (c->wi - c->ri);
		if(m == 0){
			sleep(&c->rz, room, c);
			continue;
		}
		i = c->wi % Nring;
		if(m > Nring - i)
			m = Nring - i;
		if(m > e - p)
			m = e - p;
		memmove(c->ring + i, p, m);
		c->wi += m;
		p += m;
		d1kick(c);
	}
	while(!caughtup(c))
		sleep(&c->rz, caughtup, c);
	return n;
}

static void
d1close(Audio *adev, int mode)
{
	static uchar zero[256];
	Ctlr *c;

	if(mode == OREAD)
		return;
	c = adev->ctlr;
	c->wi &= ~3;			/* drop a partial frame */
	d1write(adev, zero, sizeof zero, 0);	/* leave silence behind */
	while(!drained(c))
		sleep(&c->rz, drained, c);
}

static long
d1buffered(Audio *adev)
{
	Ctlr *c;

	c = adev->ctlr;
	return c->wi - c->ri;
}

static long
d1status(Audio *adev, void *a, long n, vlong)
{
	Ctlr *c;

	c = adev->ctlr;
	return snprint(a, n, "bufsize %6d buffered %6ld intr %lud dry %lud\n",
		Nring, d1buffered(adev), c->nintr, c->ndry);
}

static int
d1setrate(Ctlr *c, int hz)
{
	hdmiaudiostop();

	microdelay(1000);
	
	if(audioclock(2, hz) < 0)
		return -1;
	c->r[Intctl/4] = 0;
	i2sinit(c->r);			/* 1: LRCK inverted, as HDMI wants */
	hdmiaudio(hz);			/* after the I2S clocks run */
	d1kick(c);
	return 0;
}

static Volume d1vol[] = {
	"speed",	0,	0,	Absolute,	0,
	"delay",	1,	0,	Absolute,	0,
	0
};

static int
d1volget(Audio *adev, int x, int v[2])
{
	v[0] = x == 0 ? adev->speed : adev->delay;
	return 0;
}

static int
d1volset(Audio *adev, int x, int v[2])
{
	if(x == 1){
		adev->delay = v[0];
		return 0;
	}
	if(v[0] != 44100 && v[0] != 48000)
		error("audio: speed must be 44100 or 48000");
	if(v[0] != adev->speed){
		if(d1setrate(adev->ctlr, v[0]) < 0)
			error("audio: clock failed");
		adev->speed = v[0];
	}
	return 0;
}

static long
d1volread(Audio *adev, void *a, long n, vlong off)
{
	return genaudiovolread(adev, a, n, off, d1vol, d1volget, 0);
}

static long
d1volwrite(Audio *adev, void *a, long n, vlong off)
{
	return genaudiovolwrite(adev, a, n, off, d1vol, d1volset, 0);
}

static int
d1probe(Audio *adev)
{
	static int found;

	if(found)
		return -1;
	found = 1;

	d1ctlr.r = KADDR(PHYSI2S0 + 2*0x1000);
	d1ctlr.adev = adev;
	if(d1setrate(&d1ctlr, 44100) < 0)
		return -1;
	intrenable(I2S2IRQ, d1intr, &d1ctlr, 0, "audio");

	adev->ctlr = &d1ctlr;
	adev->speed = 44100;
	adev->write = d1write;
	adev->close = d1close;
	adev->buffered = d1buffered;
	adev->status = d1status;
	adev->volread = d1volread;
	adev->volwrite = d1volwrite;
	print("#A%d: d1 i2s2 hdmi\n", adev->ctlrno);
	return 0;
}

void
audiod1link(void)
{
	addaudiocard("d1hdmi", d1probe);
}
