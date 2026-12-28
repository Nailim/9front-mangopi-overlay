/*
 * Allwinner SMHC - mmc0 - SD card slot (mmc1 - WiFi SDIO).
 *
 * Structure inspired by Richard Miller's bcm/emmc.c, registers
 * based on U-Boot's drivers/mmc/sunxi_mmc.{c,h}.
 */

#include "u.h"
#include "../port/lib.h"
#include "mem.h"
#include "dat.h"
#include "fns.h"
#include "io.h"
#include "../port/error.h"
#include "../port/sd.h"

enum {					/* registers, u32int indices */
	Gctrl		= 0x000/4,
	Clkcr		= 0x004/4,
	Timeout		= 0x008/4,
	Width		= 0x00c/4,
	Blksz		= 0x010/4,
	Bytecnt		= 0x014/4,
	Cmd		    = 0x018/4,
	Arg		    = 0x01c/4,
	Resp0		= 0x020/4,
	Resp1		= 0x024/4,
	Resp2		= 0x028/4,
	Resp3		= 0x02c/4,
	Imask		= 0x030/4,
	Rint		= 0x038/4,
	Status		= 0x03c/4,
	Sampdl		= 0x144/4,
	Fifo		= 0x200/4,
	Fifoth		= 0x040/4,
	Dmac		= 0x080/4,
	Dlba		= 0x084/4,
	Idst		= 0x088/4,
	Idie		= 0x08c/4,
};

enum {					/* Gctrl */
	Softreset	= 1<<0,
	Fiforeset	= 1<<1,
	Dmareset	= 1<<2,
	Gintenb 	= 1<<4,
	Ctrlreset	= Softreset|Fiforeset|Dmareset,
	Accessbyahb	= 1<<31,
};

enum {					/* Clkcr */
	Clkdivmask	= 0xff,
	Clkenable	= 1<<16,
};

enum {
	Dmaenable	= 1<<5,			/* Gctrl */

	Idmareset	= 1<<0,			/* Dmac */
	Idmafixburst	= 1<<1,
	Idmaenable	= 1<<7,

	Idtx		= 1<<0,			/* Idst */
	Idrx		= 1<<1,
	Idfatal		= 1<<2,
	Idunavail	= 1<<4,
	Idcarderr	= 1<<5,
	Iderr		= Idfatal|Idunavail|Idcarderr,

	Desown		= 1<<31,		/* descriptor word 0 */
	Deschain	= 1<<4,
	Desfirst	= 1<<3,
	Deslast		= 1<<2,
	Desnoint	= 1<<1,

	Fifothval	= 0x300F00F0,	/* burst 16, RX 15, TX 240 */
	Descsize	= 4096,
	Maxxfer		= 1<<20,
	Ndesc		= Maxxfer/Descsize,
};

enum {					/* Cmd */
	Respexpire	= 1<<6,
	Longresp	= 1<<7,
	Chkrespcrc	= 1<<8,
	Dataexpire	= 1<<9,
	Cmdwrite	= 1<<10,
	Autostop	= 1<<12,
	Waitpreover	= 1<<13,
	Sendinitseq	= 1<<15,
	Upclkonly	= 1<<21,
	Cmdstart	= 1<<31,
};

enum {					/* Rint */
	Commanddone	= 1<<2,
	Dataover	= 1<<3,
	Autocmddone	= 1<<14,
	Cardinsert	= 1<<30,

	Interr		= 1<<1 | 1<<6 | 1<<7 | 1<<8 | 1<<9
			| 1<<10 | 1<<11 | 1<<12 | 1<<13 | 1<<15,
};

enum {					/* Status */
	Fifoempty	= 1<<2,
	Fifofull	= 1<<3,
	Cardpresent	= 1<<8,
	Carddatabusy	= 1<<9,
};

enum {
	Caldlswen	= 1<<7,		/* Sampdl, D1 calibration */
};

typedef struct Desc Desc;
struct Desc {
	u32int	des0;
	u32int	des1;		/* buffer size */
	u32int	des2;		/* buffer physical address */
	u32int	des3;		/* next descriptor physical address */
};

static Desc *dlist;		/* uncached */
static uchar *bounce;	/* cacheable, CACHELINE aligned */
static Rendez rend;
static int useintr;
static int nintr;
static int usedma;
static int ndesc;		/* descriptors in this transfer */
static void *xbuf;		/* caller's buffer for this transfer */

static u32int *regs;

static int
updateclk(void)
{
	ulong now;

	regs[Cmd] = Cmdstart|Upclkonly|Waitpreover;
	coherence();
	for(now = m->ticks; regs[Cmd] & Cmdstart; )
		if((long)(m->ticks - now) > HZ)
			return -1;
	regs[Rint] = regs[Rint];	/* the update sets spurious irq bits */
	return 0;
}

static void
smhcclock(int hz)
{
	u32int v;

	v = regs[Clkcr] & ~Clkdivmask;
	regs[Clkcr] = v & ~Clkenable;
	coherence();
	updateclk();

	mmc0clock(hz);			/* CCU side */

	regs[Clkcr] = v & ~Clkenable;	/* internal divider 0 */
	regs[Sampdl] = Caldlswen;	    /* D1 uses delay calibration */
	coherence();
	regs[Clkcr] = v | Clkenable;
	coherence();
	updateclk();
}

static void
smhcintr(Ureg*, void*)
{
	nintr++;

	regs[Imask] = 0;		/* line drops; status bits stay for the waiter */
	regs[Idie] = 0;
	coherence();
	wakeup(&rend);
}

static int
smhcdone(void*)
{
	return (regs[Rint] & (Interr|Dataover|Autocmddone)) || (regs[Idst] & Iderr);
}

static int
smhcinit(SDio*)
{
	regs = KADDR(PHYSMMC0);
	mmc0enable();			/* AHB gate on, out of reset */

	regs[Gctrl] = Ctrlreset;
	coherence();
	delay(1);
	if(regs[Gctrl] & Ctrlreset)	/* reset bits self-clear */
		return -1;

	regs[Gctrl] = Accessbyahb;	/* FIFO access, not DMA */
	regs[Imask] = 0;
	regs[Rint] = ~0;
	regs[Timeout] = ~0;
	regs[Width] = 0;
	coherence();

	if(bounce == nil && getconf("*smhcpio") == nil){
		bounce = mallocalign(Maxxfer, CACHELINE, 0, 0);
		dlist = ucallocalign(Ndesc*sizeof(Desc), 16, 0);
		if(bounce == nil || dlist == nil)
			print("smhc: no dma buffers, using pio\n");
		else{
			usedma = 1;
			if(getconf("*smhcpoll") == nil){
				intrenable(MMC0IRQ, smhcintr, nil, 0, "smhc");
				useintr = 1;
			}
			print("smhc: dma, %d KB bounce buffer\n", Maxxfer/1024);
		}
	}

	return 0;
}

static void
smhcenable(SDio*)
{
	smhcclock(400000);		/* identification speed */
}

static int
smhcinquiry(SDio*, char *inquiry, int inqlen)
{
	return snprint(inquiry, inqlen, "Allwinner SMHC");
}

/*
 * Unwedge the controller: After a failed transfer, stop the card,
 * reset the controller, restore clock and bus width.
 */
static void
smhcrecover(int stop)
{
	u32int clk, width, samp;
	ulong now;

	clk = regs[Clkcr];
	width = regs[Width];
	samp = regs[Sampdl];

	regs[Gctrl] |= Fiforeset;
	if(stop){
		regs[Rint] = ~0;
		regs[Arg] = 0;
		coherence();
		regs[Cmd] = Cmdstart|Respexpire|Chkrespcrc|12;
		coherence();
		for(now = m->ticks; (regs[Rint] & (Commanddone|Interr)) == 0; )
			if((long)(m->ticks - now) > HZ/4)
				break;
		for(now = m->ticks; regs[Status] & Carddatabusy; )
			if((long)(m->ticks - now) > 2*HZ)
				break;
	}

	if(usedma){
		regs[Dmac] = Idmareset;
		regs[Idst] = ~0;
		regs[Idie] = 0;
	}

	regs[Gctrl] = Ctrlreset;
	coherence();
	for(now = m->ticks; regs[Gctrl] & Ctrlreset; )
		if((long)(m->ticks - now) > HZ/10)
			break;
	regs[Gctrl] = Accessbyahb;
	regs[Imask] = 0;
	regs[Timeout] = ~0;
	regs[Width] = width;
	regs[Sampdl] = samp;
	regs[Clkcr] = clk;
	coherence();
	updateclk();
	regs[Rint] = ~0;
}

static int
smhccmd(SDio*, SDiocmd *cmd, u32int arg, u32int *resp)
{
	u32int c, i;
	ulong now;

	/*
	 * Autostop issues CMD12 for us on multiblock transfers; sending
	 * it again confuses the controller (sunxi_mmc.c does the same).
	 */
	if(cmd->index == 12)
		return 0;

	c = Cmdstart | cmd->index;
	if(cmd->index == 0)
		c |= Sendinitseq;
	switch(cmd->resp){
	case 0:
		break;
	case 2:
		c |= Respexpire|Longresp|Chkrespcrc;
		break;
	case 3:			/* R3 carries no CRC */
		c |= Respexpire;
		break;
	default:
		c |= Respexpire|Chkrespcrc;
		break;
	}
	if(cmd->data){
		c |= Dataexpire|Waitpreover;
		if((cmd->data & 1) == 0)
			c |= Cmdwrite;
		if(cmd->data > 2)
			c |= Autostop;
	}

	/* the card may still be programming a previous write */
	for(now = m->ticks; regs[Status] & Carddatabusy; ){
		if((long)(m->ticks - now) > 5*HZ){
			print("smhc: %s card busy, status %ux\n", cmd->name, regs[Status]);
			smhcrecover(1);
			error(Eio);
		}
	}

	regs[Rint] = ~0;
	regs[Arg] = arg;
	coherence();
	regs[Cmd] = c;
	coherence();

	for(now = m->ticks;;){
		i = regs[Rint];
		if(i & (Commanddone|Interr))
			break;
		if((long)(m->ticks - now) > HZ){
			print("smhc: %s timeout rint %ux status %ux\n",
				cmd->name, i, regs[Status]);
			smhcrecover(cmd->data != 0);
			error(Eio);
		}
	}
	if(i & Interr){
		print("smhc: %s error rint %ux status %ux\n",
			cmd->name, i, regs[Status]);
		smhcrecover(cmd->data != 0);
		error(Eio);
	}

	switch(cmd->resp){
	case 0:
		resp[0] = 0;
		break;
	case 2:				/* no shifting - see file comment */
		resp[0] = regs[Resp0];
		resp[1] = regs[Resp1];
		resp[2] = regs[Resp2];
		resp[3] = regs[Resp3];
		break;
	default:
		resp[0] = regs[Resp0];
		break;
	}
	if(cmd->busy)
		for(now = m->ticks; regs[Status] & Carddatabusy; )
			if((long)(m->ticks - now) > 3*HZ){
				print("smhc: %s busy timeout status %ux\n",
					cmd->name, regs[Status]);
				smhcrecover(1);
				error(Eio);
			}
	return 0;
}

static void
smhciosetup(SDio*, int write, void *buf, int bsize, int bcount)
{
	int i, n, len, sz;
	uintptr pa;
	Desc *d;

	len = bsize * bcount;
	if(!usedma){
		if((uintptr)buf & 3){
			print("smhc: unaligned buffer %p\n", buf);
			error(Eio);			/* controller needs word alignment */
		}
		regs[Blksz] = bsize;
		regs[Bytecnt] = len;
		coherence();
		return;
	}
	if(len > Maxxfer || (len & 3) != 0){
		print("smhc: dma transfer of %d bytes unsupported\n", len);
		error(Eio);
	}
	xbuf = buf;
	if(write)
		memmove(bounce, buf, len);
	dcflush(bounce, len);		/* TX: data to RAM; RX: nothing dirty left */

	n = (len + Descsize-1) / Descsize;
	ndesc = n;
	pa = PADDR(bounce);
	for(i = 0; i < n; i++){
		d = &dlist[i];
		sz = len - i*Descsize;
		if(sz > Descsize)
			sz = Descsize;
		d->des0 = Desown|Deschain;
		if(i == 0)
			d->des0 |= Desfirst;
		if(i == n-1){
			d->des0 |= Deslast;
			d->des3 = 0;
		}else{
			d->des0 |= Desnoint;
			d->des3 = PADDR(&dlist[i+1]) >> 2;
		}
		d->des1 = sz;
		d->des2 = (pa + i*Descsize) >> 2;
	}
	coherence();

	regs[Gctrl] |= Dmareset;	/* self-clearing */
	regs[Dmac] = Idmareset;
	coherence();
	regs[Gctrl] = Dmaenable | (useintr ? Gintenb : 0);
	regs[Dmac] = Idmaenable|Idmafixburst;
	regs[Fifoth] = Fifothval;
	regs[Dlba] = PADDR(dlist) >> 2;
	regs[Idst] = ~0;
	regs[Idie] = 0;
	regs[Blksz] = bsize;
	regs[Bytecnt] = len;
	coherence();
}

/* does not return */
static void
smhcioerr(int write, char *why)
{
	print("smhc: %s %s rint %ux status %ux\n",
		write? "write": "read", why, regs[Rint], regs[Status]);
	smhcrecover(1);
	error(Eio);
}

static void
smhcdmaio(int write, int len)
{
	ulong now;
	u32int r, id;

	if(up != nil && useintr){
		if(waserror()){		/* note or kill: stop the transfer */
			regs[Imask] = 0;
			regs[Idie] = 0;
			smhcrecover(1);
			nexterror();
		}
		regs[Idie] = Iderr;
		regs[Imask] = Interr|Dataover|Autocmddone;
		coherence();
		tsleep(&rend, smhcdone, nil, 5000);
		poperror();
		if(!smhcdone(nil))
			print("smhc: no irq in 5 s, nintr %d\n", nintr);
	}

	for(now = m->ticks;;){
		r = regs[Rint];
		id = regs[Idst];
		if(r & Interr)
			smhcioerr(write, "dma data error");
		if(id & Iderr)
			smhcioerr(write, "dma error");
		if((r & (Dataover|Autocmddone)) && (dlist[ndesc-1].des0 & Desown) == 0)
			break;
		if((long)(m->ticks - now) > 5*HZ){
			smhcioerr(write, "dma timeout");
		}
	}
	regs[Imask] = 0;
	regs[Idie] 	= 0;
	regs[Idst] 	= ~0;
	if(!write){
		dcflush(bounce, len);	/* drop anything prefetched during the DMA */
		memmove(xbuf, bounce, len);
	}
}

static void
smhcio(SDio*, int write, uchar *buf, int len)
{
	u32int *p, *e;
	ulong now;

	if(usedma){
		smhcdmaio(write, len);
		return;
	}

	p = (u32int*)buf;
	e = p + len/4;
	for(now = m->ticks; p < e; ){
		if((long)(m->ticks - now) > 5*HZ)
			smhcioerr(write, "fifo timeout");
		if(regs[Rint] & Interr)
			smhcioerr(write, "fifo error");
		if(write){
			if((regs[Status] & Fifofull) == 0)
				regs[Fifo] = *p++;
		}else{
			if((regs[Status] & Fifoempty) == 0)
				*p++ = regs[Fifo];
		}
	}
	for(now = m->ticks;;){
		if(regs[Rint] & (Dataover|Autocmddone))
			break;
		if(regs[Rint] & Interr)
			smhcioerr(write, "data error");
		if((long)(m->ticks - now) > 5*HZ)
			smhcioerr(write, "data timeout");
	}
}

static void
smhcbus(SDio*, int width, int speed)
{
	switch(width){
	case 1:
		regs[Width] = 0;
		break;
	case 4:
		regs[Width] = 1;
		break;
	case 8:
		regs[Width] = 2;
		break;
	}
	if(speed)
		smhcclock(speed);
}

void
smhclink(void)
{
	static SDio io = {
		"smhc",
		smhcinit,
		smhcenable,
		smhcinquiry,
		smhccmd,
		smhciosetup,
		smhcio,
		smhcbus,
	};
	addmmcio(&io);
}
