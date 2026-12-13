/*
 * Loads and calls the ARM blob (see armlet.h and tools/armblob.py).
 * The image is copied whole into one non-movable chunk, which may be
 * over 64 KB, and every word listed in the 'armr' resources gets the
 * chunk's address added (little-endian, as the ARM reads it).
 */
#ifdef PM_ARM

#include <PalmOS.h>
#include "armlet.h"

/* Palm OS 5 calls not in the 4.0 SDK. */
typedef UInt32 NativeFuncType(const void *emul, void *userData, void *call68k);
UInt32 PceNativeCall(NativeFuncType *fn, void *userData) SYS_TRAP(0xA45A);
#define memNewChunkFlagAllowLarge  0x1000
#define processorARMIfNotZero      0x00F00000UL

static UInt8 *blob;      /* the image, 4-byte aligned inside raw */
static MemPtr raw;
static NativeFuncType *entry;
static UInt32 image, bss, nrel;
static UInt16 pieces;

Boolean
armlet_have(void)
{
	UInt32 rom = 0, cpu = 0;

	FtrGet(sysFtrCreator, sysFtrNumROMVersion, &rom);
	if (rom < sysMakeROMVersion(5, 0, 0, sysROMStageRelease, 0)) {
		return false;
	}
	FtrGet(sysFtrCreator, sysFtrNumProcessorID, &cpu);
	return (cpu & processorARMIfNotZero) != 0;
}

static UInt32
be32(const UInt8 *p)
{
	return ((UInt32)p[0] << 24) | ((UInt32)p[1] << 16) | ((UInt32)p[2] << 8) | p[3];
}

/* The resource's bytes copied to dst; its size, or 0 if it's missing. */
static UInt32
copy_res(DmResType type, UInt16 id, UInt8 *dst, UInt32 room)
{
	MemHandle h;
	UInt32 n;

	h = DmGetResource(type, id);
	if (h == NULL) {
		return 0;
	}
	n = MemHandleSize(h);
	if (n > room) {
		n = 0;
	} else {
		MemMove(dst, MemHandleLock(h), (Int32)n);
		MemHandleUnlock(h);
	}
	DmReleaseResource(h);
	return n;
}

static Err
relocate(UInt16 nrp)
{
	MemHandle h;
	const UInt8 *r;
	UInt8 *w;
	UInt32 n, i, off, v, base, done;
	UInt16 id;

	base = (UInt32)blob;
	done = 0;
	for (id = 1; id <= nrp; id ++) {
		h = DmGetResource(PM_ARM_REL_TYPE, id);
		if (h == NULL) {
			return dmErrResourceNotFound;
		}
		r = (const UInt8 *)MemHandleLock(h);
		n = MemHandleSize(h) / 4;
		for (i = 0; i < n; i ++) {
			off = be32(r + 4 * i);
			if (off + 4 > image) {
				break;
			}
			w = blob + off;
			v = (UInt32)w[0] | ((UInt32)w[1] << 8) | ((UInt32)w[2] << 16) | ((UInt32)w[3] << 24);
			v += base;
			w[0] = (UInt8)v;
			w[1] = (UInt8)(v >> 8);
			w[2] = (UInt8)(v >> 16);
			w[3] = (UInt8)(v >> 24);
		}
		MemHandleUnlock(h);
		DmReleaseResource(h);
		if (i < n) {
			return dmErrCorruptDatabase;
		}
		done += n;
	}
	return done == nrel ? 0 : dmErrCorruptDatabase;
}

Err
armlet_load(void)
{
	UInt8 hdr[28];
	UInt32 off, n, entry_off;
	UInt16 id, nrp;
	Err err;

	if (raw != NULL) {
		return 0;
	}
	if (!armlet_have()) {
		return sysErrNotAllowed;
	}
	if (copy_res(PM_ARM_HDR_TYPE, 0, hdr, sizeof hdr) != sizeof hdr
		|| be32(hdr) != PM_ARM_MAGIC) {
		return dmErrResourceNotFound;
	}
	image = be32(hdr + 4);
	bss = be32(hdr + 8);
	entry_off = be32(hdr + 12);
	pieces = (UInt16)be32(hdr + 16);
	nrel = be32(hdr + 20);
	nrp = (UInt16)be32(hdr + 24);
	if (entry_off >= image) {
		return dmErrCorruptDatabase;
	}
	/* Owner 0, as OS 5 stops on MemPtrOwner. The chunk outlives the app,
	   so armlet_free must run before it exits. */
	raw = MemChunkNew(0, image + bss + 3,
		memNewChunkFlagNonMovable | memNewChunkFlagAllowLarge);
	if (raw == NULL) {
		return memErrNotEnoughSpace;
	}
	blob = (UInt8 *)(((UInt32)raw + 3) & ~3UL);
	off = 0;
	for (id = 1; id <= pieces; id ++) {
		n = copy_res(PM_ARM_CODE_TYPE, id, blob + off, image - off);
		if (n == 0) {
			break;
		}
		off += n;
	}
	err = off == image ? relocate(nrp) : dmErrResourceNotFound;
	if (err != 0) {
		armlet_free();
		return err;
	}
	if (bss > 0) {
		MemSet(blob + image, (Int32)bss, 0);
	}
	entry = (NativeFuncType *)(blob + entry_off);
	return 0;
}

void
armlet_free(void)
{
	if (raw != NULL) {
		MemPtrFree(raw);
		raw = NULL;
		blob = NULL;
		entry = NULL;
	}
}

UInt32 armlet_image(void) { return image; }
UInt32 armlet_bss(void) { return bss; }
UInt32 armlet_relocs(void) { return nrel; }
UInt16 armlet_pieces(void) { return pieces; }

UInt32
armlet_call(UInt32 op, const UInt32 *args, UInt16 nargs,
	int (*prog)(int what, unsigned long n, unsigned long total))
{
	pm_arm_call c;
	UInt16 i;

	if (entry == NULL) {
		return PM_ARM_BAD;
	}
	MemSet(&c, sizeof c, 0);
	c.op = op;
	for (i = 0; i < nargs && i < PM_ARM_ARGS; i ++) {
		c.a[i] = args[i];
	}
	c.prog = (UInt32)prog;
	return PceNativeCall(entry, &c);
}

#endif
