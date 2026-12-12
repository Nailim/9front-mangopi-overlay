/*
 * D1 TWI0 as #J bus "i2c1": header pins 3 (SDA, PG13) and 5 (SCL, PG12),
 * where a Raspberry Pi has its i2c1.  Polled, 100 kHz, 7-bit addresses.
 */
#include "u.h"
#include "../port/lib.h"
#include "mem.h"
#include "dat.h"
#include "fns.h"
#include "io.h"
#include "../port/i2c.h"



enum {
	/* TWI registers, word offsets */
	Data	= 0x08/4,
	Cntr	= 0x0c/4,
	Stat	= 0x10/4,
	Ccr	    = 0x14/4,
	Srst	= 0x18/4,
	Efr	    = 0x1c/4,

	/* Cntr */
	Aack	= 1<<2,			/* acknowledge the next byte received */
	Iflg	= 1<<3,			/* step done; write 1 to go on */
	Mstp	= 1<<4,
	Msta	= 1<<5,
	Busen	= 1<<6,

	/* Stat */
	Sstart	= 0x08,
	Srestart= 0x10,
	Saddrw	= 0x18,			/* address+write acked */
	Ssent	= 0x28,			/* data byte acked */
	Saddrr	= 0x40,			/* address+read acked */
	Srcvd	= 0x50,			/* byte received, we acked */
	Slast	= 0x58,			/* byte received, we did not ack */

	Clk100k	= 11<<3 | 1,		/* 24 MHz / 2 / 12 / 10 */

	/* CCU word offsets */
	Apb1clk	= 0x524/4,
	Twibgr	= 0x91c/4,

	/* PG_CFG1: PG12 and PG13 */
	Pgcfg1	= (0x120+4)/4,
};

static ulong *twi;

static void
twireset(void)
{
	int i;

	twi[Srst] = 1;
	for(i = 0; i < 1000 && (twi[Srst] & 1); i++)
		microdelay(1);
	twi[Efr] = 0;
	twi[Ccr] = Clk100k;
	twi[Cntr] = Busen;
}

/* start the next bus action and return the status it ends in */
static int
step(int bits)
{
	int i;

	twi[Cntr] = Busen|Iflg|bits;
	for(i = 0; i < 10000; i++){
		if(twi[Cntr] & Iflg)
			return twi[Stat];
		microdelay(1);
	}
	return -1;
}

static void
stop(void)
{
	int i;

	twi[Cntr] = Busen|Iflg|Mstp;
	for(i = 0; i < 10000; i++){
		if((twi[Cntr] & Mstp) == 0)
			return;
		microdelay(1);
	}
	twireset();
}

/*
 * pkt holds the address byte and olen-1 bytes to send; for a read,
 * ilen bytes are stored after them.  Returns the bytes transferred.
 */
static int
i2cio(I2Cdev *dev, uchar *pkt, int olen, int ilen)
{
	int o, i, rd;

	if(olen <= 0){		/* devi2c: abort */
		stop();
		return 0;
	}
	if(dev->a10)
		return -1;
	rd = pkt[0] & 1;
	o = 0;

	if(step(Msta) != Sstart)
		goto out;

	/* write phase; skipped by a read with no subaddress */
	if(!rd || olen > 1){
		twi[Data] = pkt[0] & ~1;
		if(step(0) != Saddrw)
			goto out;
		for(o = 1; o < olen; o++){
			twi[Data] = pkt[o];
			if(step(0) != Ssent)
				goto out;
		}
		if(!rd)
			goto out;
		if(step(Msta) != Srestart)
			goto out;
	}

	twi[Data] = pkt[0];
	if(step(0) != Saddrr)
		goto out;
	o = olen;
	for(i = 0; i < ilen; i++){
		if(step(i < ilen-1 ? Aack : 0) != (i < ilen-1 ? Srcvd : Slast))
			break;
		pkt[o++] = twi[Data];
	}
out:
	stop();
	return o;
}

static int
i2cinit(I2Cbus*)
{
	ulong *ccu, *pio;

	ccu = KADDR(PHYSCCU);
	pio = KADDR(PHYSPIO);
	twi = KADDR(PHYSTWI0);

	pio[Pgcfg1] = pio[Pgcfg1] & ~(0xff<<16) | 0x33<<16;	/* function 3 */

	ccu[Twibgr] &= ~(1<<16 | 1<<0);
	ccu[Twibgr] |= 1<<16;		/* reset released */
	ccu[Twibgr] |= 1<<0;		/* clock on */
	twireset();

	return 0;
}

void
i2csun20ilink(void)
{
	static I2Cbus bus = {"i2c1", 100000, nil, i2cinit, i2cio};

	addi2cbus(&bus);
}
