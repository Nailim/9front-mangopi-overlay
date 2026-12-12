/*
 * D1 SPI1 master as #H: header pins 24 CS0 (PD10), 23 CLK (PD11),
 * 19 MOSI (PD12), 21 MISO (PD13).  Polled, byte mode, at most 64
 * bytes per transfer.
 *
 * spi1data: a write is one full-duplex transfer; a read returns the
 *	bytes received by the last write.
 * spi1ctl:  "mode 0..3", "speed hz", "cs 0"; a read shows the settings.
 */
#include "u.h"
#include "../port/lib.h"
#include "mem.h"
#include "dat.h"
#include "fns.h"
#include "io.h"
#include "../port/error.h"

enum {
	/* SPI registers, word offsets */
	Gcr	= 0x04/4,
	Tcr	= 0x08/4,
	Fcr	= 0x18/4,
	Fsr	= 0x1c/4,
	Mbc	= 0x30/4,
	Mtc	= 0x34/4,
	Bcc	= 0x38/4,
	Txd	= 0x200,		/* byte offsets */
	Rxd	= 0x300,

	/* Gcr */
	Srst	= 1<<31,
	Tpen	= 1<<7,
	Master	= 1<<1,
	Enable	= 1<<0,

	/* Tcr */
	Xch	= 1<<31,
	Ssctl	= 1<<3,			/* negate CS between bursts */
	Spol	= 1<<2,			/* CS active low */

	/* Fcr */
	Txrst	= 1<<31,
	Rxrst	= 1<<15,

	/* CCU word offsets */
	Spi1clk	= 0x944/4,
	Spibgr	= 0x96c/4,

	/* PD_CFG1: PD10..PD13 are bits 8..23 */
	Pdcfg1	= (0x90+4)/4,

	Fifo	= 64,
	Hosc	= 24000000,

	Qdir = 0,
	Qctl,
	Qdata,
};

static Dirtab spidir[] = {
	".",		{Qdir, 0, QTDIR},	0,	DMDIR|0555,
	"spi1ctl",	{Qctl},			0,	0660,
	"spi1data",	{Qdata},		0,	0660,
};

static ulong *spi;
static QLock spilock;
static int hwup;
static int mode, cs, divn, divm = 23;	/* default 1 MHz */
static uchar rx[Fifo];
static int nrx;

static int
speed(void)
{
	return Hosc / (divn * (divm + 1));
}

/* choose N (1,2,4,8) and M (0..15) for a rate at or below hz */
static void
setspeed(int hz)
{
	int want, n, m;

	if(hz <= 0)
		error(Ebadarg);
	want = (Hosc + hz - 1) / hz;
	for(n = 1; n <= 8; n *= 2){
		m = (want + n - 1) / n - 1;
		if(m <= 15){
			if(m < 0)
				m = 0;
			divn = n;
			divm = m;
			return;
		}
	}
	error("spi: speed too low");
}

static void
clockset(void)
{
	ulong *ccu;
	int sh;

	ccu = KADDR(PHYSCCU);
	sh = divn == 1 ? 0 : divn == 2 ? 1 : divn == 4 ? 2 : 3;
	ccu[Spi1clk] = 1<<31 | sh<<8 | divm;		/* HOSC */
}

static void
spihw(void)
{
	ulong *ccu, *pio;
	int i;

	ccu = KADDR(PHYSCCU);
	pio = KADDR(PHYSPIO);
	spi = KADDR(PHYSSPI1);

	pio[Pdcfg1] = pio[Pdcfg1] & ~(0xffff<<8) | 0x4444<<8;	/* function 4 */

	ccu[Spibgr] &= ~(1<<17 | 1<<1);
	clockset();
	ccu[Spibgr] |= 1<<17;		/* reset released */
	ccu[Spibgr] |= 1<<1;		/* clock on */

	spi[Gcr] = Srst;
	for(i = 0; i < 1000 && (spi[Gcr] & Srst); i++)
		microdelay(1);
	spi[Gcr] = Tpen|Master|Enable;
	hwup = 1;
}

static int
xfer(uchar *tx, int n)
{
	volatile uchar *txd, *rxd;
	int i, cnt;

	txd = (uchar*)spi + Txd;
	rxd = (uchar*)spi + Rxd;

	spi[Fcr] = Txrst|Rxrst;
	for(i = 0; i < 1000 && (spi[Fcr] & (Txrst|Rxrst)); i++)
		microdelay(1);
	spi[Tcr] = mode | Spol | Ssctl | cs<<4;
	spi[Mbc] = n;
	spi[Mtc] = n;
	spi[Bcc] = n;
	for(i = 0; i < n; i++)
		*txd = tx[i];
	spi[Tcr] |= Xch;
	for(i = 0; i < 20000 && (spi[Tcr] & Xch); i++)
		microdelay(10);
	if(spi[Tcr] & Xch)
		return -1;
	cnt = spi[Fsr] & 0xff;
	if(cnt > n)
		cnt = n;
	for(i = 0; i < cnt; i++)
		rx[i] = *rxd;
	return cnt;
}

static void
spicmd(Cmdbuf *cb)
{
	int v;

	if(cb->nf != 2)
		error(Ebadctl);
	v = strtol(cb->f[1], nil, 0);
	if(strcmp(cb->f[0], "mode") == 0){
		if(v < 0 || v > 3)
			error(Ebadarg);
		mode = (v&2) | (v&1);		/* bit1 CPOL, bit0 CPHA */
	}else if(strcmp(cb->f[0], "speed") == 0){
		setspeed(v);
		clockset();
	}else if(strcmp(cb->f[0], "cs") == 0){
		if(v != 0)
			error("spi: only cs 0 is wired");
		cs = v;
	}else
		error(Ebadctl);
}

static Chan*
spiattach(char *spec)
{
	qlock(&spilock);
	if(waserror()){
		qunlock(&spilock);
		nexterror();
	}
	if(!hwup){
		divn = 1;
		divm = 23;
		spihw();
	}
	poperror();
	qunlock(&spilock);
	return devattach('H', spec);
}

static Walkqid*
spiwalk(Chan *c, Chan *nc, char **name, int nname)
{
	return devwalk(c, nc, name, nname, spidir, nelem(spidir), devgen);
}

static int
spistat(Chan *c, uchar *dp, int n)
{
	return devstat(c, dp, n, spidir, nelem(spidir), devgen);
}

static Chan*
spiopen(Chan *c, int omode)
{
	return devopen(c, omode, spidir, nelem(spidir), devgen);
}

static void
spiclose(Chan*)
{
}

static long
spiread(Chan *c, void *a, long n, vlong off)
{
	char buf[64];
	long r;

	switch((ulong)c->qid.path){
	case Qdir:
		return devdirread(c, a, n, spidir, nelem(spidir), devgen);
	case Qctl:
		snprint(buf, sizeof buf, "mode %d speed %d cs %d\n", mode, speed(), cs);
		return readstr(off, a, n, buf);
	case Qdata:
		qlock(&spilock);
		r = nrx;
		if(off >= r)
			r = 0;
		else{
			r -= off;
			if(r > n)
				r = n;
			memmove(a, rx + off, r);
		}
		qunlock(&spilock);
		return r;
	}
	error(Egreg);
	// return 0;	// no return from error
}

static long
spiwrite(Chan *c, void *a, long n, vlong)
{
	Cmdbuf *cb;
	int r;

	switch((ulong)c->qid.path){
	case Qctl:
		cb = parsecmd(a, n);
		if(waserror()){
			free(cb);
			nexterror();
		}
		qlock(&spilock);
		if(waserror()){
			qunlock(&spilock);
			nexterror();
		}
		spicmd(cb);
		poperror();
		qunlock(&spilock);
		poperror();
		free(cb);
		return n;
	case Qdata:
		if(n <= 0 || n > Fifo)
			error("spi: transfer is 1 to 64 bytes");
		qlock(&spilock);
		if(waserror()){
			qunlock(&spilock);
			nexterror();
		}
		r = xfer(a, n);
		if(r < 0)
			error("spi: transfer timed out");
		nrx = r;
		poperror();
		qunlock(&spilock);
		return n;
	}
	error(Ebadusefd);
	// return 0;	// no return from error
}

Dev spidevtab = {
	'H',
	"spi",

	devreset,
	devinit,
	devshutdown,
	spiattach,
	spiwalk,
	spistat,
	spiopen,
	devcreate,
	spiclose,
	spiread,
	devbread,
	spiwrite,
	devbwrite,
	devremove,
	devwstat,
};
