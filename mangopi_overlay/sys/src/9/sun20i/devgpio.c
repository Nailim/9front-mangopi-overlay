/*
 * D1 GPIO - limited to the MQ-Pro header pins and the DS2 LED.
 * gpio reads one line per pin; gpioctl takes "PIN in|out|off",
 * "PIN 0|1" and "PIN pull up|down|none".
 */
#include "u.h"
#include "../port/lib.h"
#include "mem.h"
#include "dat.h"
#include "fns.h"
#include "io.h"
#include "../port/error.h"

enum {
	/* word offsets within a port's block */
	Cfg	= 0x00/4,		/* 4 bits per pin */
	Dat	= 0x10/4,
	Pull	= 0x24/4,		/* 2 bits per pin */

	Fin	= 0,
	Fout	= 1,
	Foff	= 0xf,

	Qdir	= 0,
	Qgpio,
	Qctl,
};

typedef struct Pin Pin;
struct Pin
{
	char	*name;
	char	port;
	int	bit;
	char	*where;		/* header pin number */
};

/* PB8 and PB9 are left out: serial console */
static Pin pins[] = {
	{"PG13", 'G', 13, "3"},		{"PG12", 'G', 12, "5"},
	{"PB7", 'B', 7, "7"},		{"PD21", 'D', 21, "11"},
	{"PB5", 'B', 5, "12"},		{"PD22", 'D', 22, "13"},
	{"PB0", 'B', 0, "15"},		{"PB1", 'B', 1, "16"},
	{"PD14", 'D', 14, "18"},	{"PD12", 'D', 12, "19"},
	{"PD13", 'D', 13, "21"},	{"PC1", 'C', 1, "22"},
	{"PD11", 'D', 11, "23"},	{"PD10", 'D', 10, "24"},
	{"PD15", 'D', 15, "26"},	{"PE17", 'E', 17, "27"},
	{"PE16", 'E', 16, "28"},	{"PB10", 'B', 10, "29"},
	{"PB11", 'B', 11, "31"},	{"PC0", 'C', 0, "32"},
	{"PB12", 'B', 12, "33"},	{"PB6", 'B', 6, "35"},
	{"PB2", 'B', 2, "36"},		{"PD17", 'D', 17, "37"},
	{"PB3", 'B', 3, "38"},		{"PB4", 'B', 4, "40"},
	{"PD18", 'D', 18, "led"},
};

static Dirtab gpiodir[] = {
	".",		{Qdir, 0, QTDIR},	0,	DMDIR|0555,
	"gpio",		{Qgpio},		0,	0444,
	"gpioctl",	{Qctl},			0,	0220,
};

static Lock gpiolock;

/* PB's block is at 0x30, each following port 0x30 further */
static ulong*
portregs(Pin *p)
{
	return (ulong*)KADDR(PHYSPIO + (p->port - 'A')*0x30);
}

static void
setfield(ulong *r, int i, int width, int v)
{
	int per, shift;

	per = 32/width;
	shift = (i % per)*width;
	lock(&gpiolock);
	r[i/per] = r[i/per] & ~(((1<<width)-1) << shift) | v << shift;
	unlock(&gpiolock);
}

static Pin*
findpin(char *s)
{
	int i;

	for(i = 0; i < nelem(pins); i++)
		if(cistrcmp(s, pins[i].name) == 0)
			return &pins[i];
	error("gpio: no such pin");
	// return nil;	// no return from error
}

static void
gpiocmd(Cmdbuf *cb)
{
	Pin *p;
	ulong *r;
	char *s;
	int v;

	if(cb->nf < 2)
		error(Ebadctl);
	p = findpin(cb->f[0]);
	r = portregs(p);
	s = cb->f[1];

	if(cb->nf == 3 && strcmp(s, "pull") == 0){
		if(strcmp(cb->f[2], "none") == 0)
			v = 0;
		else if(strcmp(cb->f[2], "up") == 0)
			v = 1;
		else if(strcmp(cb->f[2], "down") == 0)
			v = 2;
		else
			error(Ebadctl);
		setfield(r+Pull, p->bit, 2, v);
		return;
	}
	if(cb->nf != 2)
		error(Ebadctl);
	if(strcmp(s, "in") == 0)
		setfield(r+Cfg, p->bit, 4, Fin);
	else if(strcmp(s, "out") == 0)
		setfield(r+Cfg, p->bit, 4, Fout);
	else if(strcmp(s, "off") == 0)
		setfield(r+Cfg, p->bit, 4, Foff);
	else if(strcmp(s, "0") == 0)
		setfield(r+Dat, p->bit, 1, 0);
	else if(strcmp(s, "1") == 0)
		setfield(r+Dat, p->bit, 1, 1);
	else
		error(Ebadctl);
}

static void
gpiotext(char *s, char *e)
{
	Pin *p;
	ulong *r;
	int i, f;
	char *fn, buf[8];

	for(i = 0; i < nelem(pins); i++){
		p = &pins[i];
		r = portregs(p);
		f = (r[Cfg + p->bit/8] >> (p->bit%8)*4) & 0xf;
		if(f == Fin)
			fn = "in";
		else if(f == Fout)
			fn = "out";
		else if(f == Foff)
			fn = "off";
		else{
			snprint(buf, sizeof buf, "alt%d", f);
			fn = buf;
		}
		s = seprint(s, e, "%s %s %s %lud\n", p->name, p->where, fn,
			(r[Dat] >> p->bit) & 1);
	}
}

static Chan*
gpioattach(char *spec)
{
	return devattach('G', spec);
}

static Walkqid*
gpiowalk(Chan *c, Chan *nc, char **name, int nname)
{
	return devwalk(c, nc, name, nname, gpiodir, nelem(gpiodir), devgen);
}

static int
gpiostat(Chan *c, uchar *dp, int n)
{
	return devstat(c, dp, n, gpiodir, nelem(gpiodir), devgen);
}

static Chan*
gpioopen(Chan *c, int omode)
{
	return devopen(c, omode, gpiodir, nelem(gpiodir), devgen);
}

static void
gpioclose(Chan*)
{
}

static long
gpioread(Chan *c, void *a, long n, vlong off)
{
	char buf[1024];

	switch((ulong)c->qid.path){
	case Qdir:
		return devdirread(c, a, n, gpiodir, nelem(gpiodir), devgen);
	case Qgpio:
		gpiotext(buf, buf + sizeof buf);
		return readstr(off, a, n, buf);
	}
	error(Egreg);
	// return 0;	// no return from error
}

static long
gpiowrite(Chan *c, void *a, long n, vlong)
{
	Cmdbuf *cb;

	if((ulong)c->qid.path != Qctl)
		error(Ebadusefd);
	cb = parsecmd(a, n);
	if(waserror()){
		free(cb);
		nexterror();
	}
	gpiocmd(cb);
	poperror();
	free(cb);
	return n;
}

Dev gpiodevtab = {
	'G',
	"gpio",

	devreset,
	devinit,
	devshutdown,
	gpioattach,
	gpiowalk,
	gpiostat,
	gpioopen,
	devcreate,
	gpioclose,
	gpioread,
	devbread,
	gpiowrite,
	devbwrite,
	devremove,
	devwstat,
};
