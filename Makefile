PALMSDK ?= /mnt/scratch/pMail/palm-os-sdk
PALMOS  ?= $(PALMSDK)/sdk-4/include

CC     = m68k-palmos-gcc
GCCINC := $(shell $(CC) -print-file-name=include)
MBEDTLS = third_party/mbedtls
CORE_SRC = $(wildcard core/*.c)
# Server files, only for host/pskserver; empty under pMail's config.
PSKSRV_MB = ssl_tls13_server.c ssl_ticket.c debug.c ssl_debug_helpers_generated.c
MB_SRC   = $(filter-out $(addprefix $(MBEDTLS)/library/,$(PSKSRV_MB)),$(wildcard $(MBEDTLS)/library/*.c))
BUILD_TIME := $(shell date -u -d 'today 00:00' +%s)

# int is 32 bits (-mnoshort) so core/ builds as on the host.
# PM_NO_DIRECT_TLS: no TLS on the device, Pollen only. gcc 2.95 can't
# build mbedTLS (it's C99), and a 68000 is far too slow for Gmail's
# handshake anyway. PALM_DEFS adds test switches:
# -DPM_PALM_TRACE (socket calls on screen).
# palm/libc stands in for libc headers; prc-tools' libc.a is 16-bit int.
CFLAGS = -O2 -mnoshort -Wall -Wno-unknown-pragmas -nostdinc -Ipalm/libc -I$(GCCINC) \
         -I$(PALMOS) -I$(PALMOS)/Core -I$(PALMOS)/Core/System \
         -I$(PALMOS)/Core/UI -I$(PALMOS)/Core/Hardware -I$(PALMOS)/Libraries \
         -I$(PALMOS)/Libraries/PalmOSGlue -I$(PALMOS)/Dynamic -I$(PALMOS)/Extensions \
         -I$(PALMOS)/Extensions/ExpansionMgr \
         -Icore -Iarm -DPM_BUILD_TIME=$(BUILD_TIME)UL -DPM_NO_DIRECT_TLS -DPM_ASM_68K $(PALM_DEFS)

# Two builds from the same palm/ UI, with the same creator so one
# replaces the other. make: the 68k build (the Dana, any 68k Palm), core/
# in 68k behind palm/px68k.c. make OS5=1: the Palm OS 5 build in
# build/os5, core/ and mbedTLS only in the ARM blob (packed as 'armh',
# 'armc', 'armr' and 'armf' resources by tools/armblob.py, loaded by
# palm/armlet.c) behind palm/pxarm.c; its 68k side is the UI and a few
# small core/ helpers. make LOWRES=1: 68k Palms on OS 3.5 and later at
# 160 x 160 in build/lowres, the OS 5 forms and palm/layout.c with core/
# in 68k as in the Dana build.
OS5 ?=
ifneq ($(OS5),)
B   ?= build/os5
PRC  = pMail-os5.prc
DEF  = pMail-os5
SEGMAP = palm/segments-os5.txt
CFLAGS += -DPM_ARM
RCFLAGS = -D PM_OS5
ARM_STAMP = $(B)/arm.stamp
PALM_C = $(filter-out palm/px68k.c palm/cryptocheck.c,$(wildcard palm/*.c)) \
         $(addprefix core/,pm_err.c pm_b32.c pm_prog.c pm_wire.c pm_fname.c pm_util.c pm_sig.c pm_dns.c)
PALM_A =
else ifneq ($(LOWRES),)
B   ?= build/lowres
PRC  = pMail-lowres.prc
DEF  = pMail-lowres
SEGMAP = palm/segments-lowres.txt
CFLAGS += -DPM_LOWRES -DPM_CACHE_PART
RCFLAGS = -D PM_OS5 -D PM_LOWRES
PALM_C = $(filter-out palm/pxarm.c palm/armlet.c,$(wildcard palm/*.c)) \
         $(filter-out core/pm_tls.c core/trust_anchors.c core/pm_wire.c,$(wildcard core/*.c))
PALM_A = $(wildcard palm/*.s)
else
B   ?= build
PRC  = pMail.prc
DEF  = pMail
SEGMAP = palm/segments.txt
PALM_C = $(filter-out palm/pxarm.c palm/armlet.c palm/layout.c,$(wildcard palm/*.c)) \
         $(filter-out core/pm_tls.c core/trust_anchors.c core/pm_wire.c,$(wildcard core/*.c))
# Hand-written 68k code (PM_ASM_68K), made by tools/gen_crypto68k.py.
PALM_A = $(wildcard palm/*.s)
endif
PB = $(B)/palm

ifneq ($(WM),)
all: build/wm/pMail.exe
else ifneq ($(HPC),)
all: build/hpc/pMail.exe
else ifneq ($(CE),)
all: build/ce/pMail.exe build/ce/pmtests.exe
else
all: $(B)/$(PRC)
endif

$(B)/art/.done: tools/make_icons.py art/*.txt
	python3 tools/make_icons.py
	mkdir -p $(dir $@)
	touch $@

# Palm build: each C file to assembly, tools/palmseg.py spreads the files
# over the code sections in palm/segments.txt, then assemble and link
# with the section script from m68k-palmos-multigen.
PALM_S  = $(addprefix $(PB)/raw/,$(notdir $(PALM_C:.c=.s) $(PALM_A)))
PALM_O  = $(addprefix $(PB)/obj/,$(notdir $(PALM_C:.c=.o) $(PALM_A:.s=.o)))
PALM_H  = $(wildcard palm/*.h palm/libc/*.h core/*.h arm/*.h)

vpath %.c palm core

$(PB)/raw/%.s: palm/%.s | $(PB)/raw
	cp $< $@

$(PB)/raw/%.s: %.c $(PALM_H) | $(PB)/raw
	$(CC) $(CFLAGS) -S $< -o $@

$(PB)/seg.stamp: $(PALM_S) $(SEGMAP) tools/palmseg.py
	python3 tools/palmseg.py $(SEGMAP) $(PB)/seg $(PALM_S)
	touch $@

$(PB)/obj/%.o: $(PB)/seg.stamp | $(PB)/obj
	$(CC) -c $(PB)/seg/$*.s -o $@

$(PB)/$(DEF)-sections.s $(PB)/$(DEF)-sections.ld: palm/$(DEF).def | $(PB)
	cd $(PB) && m68k-palmos-multigen $(CURDIR)/palm/$(DEF).def

$(PB)/$(DEF)-sections.o: $(PB)/$(DEF)-sections.s
	$(CC) -c $< -o $@

# libgcc for the 64-bit and 32-bit multiply and divide helpers; no libc.
$(B)/pMail: $(PALM_O) $(PB)/$(DEF)-sections.o $(PB)/$(DEF)-sections.ld
	$(CC) -nodefaultlibs -o $@ $(PALM_O) $(PB)/$(DEF)-sections.o $(PB)/$(DEF)-sections.ld -lgcc -lcrt -lgcc
	@python3 tools/palmsizes.py $@

$(B)/bin.stamp: $(wildcard palm/*.rcp) palm/pMailRsc.h $(B)/art/.done
	pilrc -q $(RCFLAGS) -I palm palm/pMail.rcp $(B)
	touch $@

$(B)/$(PRC): $(B)/pMail $(B)/bin.stamp palm/$(DEF).def $(ARM_STAMP)
	$(if $(OS5),,rm -f $(B)/armh*.bin $(B)/armc*.bin $(B)/armr*.bin $(B)/armf*.bin)
	build-prc -o $@ palm/$(DEF).def $(B)/pMail $(B)/*.bin

# ARM blob: all of core/ and mbedTLS, built with arm-palmos-gcc 3.3
# without PIC (armlet.c relocates the absolute words) and with r9 left
# to Palm OS, linked twice by arm/blob.ld, from 0 and from 0x10000000,
# for tools/armblob.py to find the absolute words. arm/libc stands in for the libc headers
# mbedTLS needs. arm/cacheflush.s is its own resource, 'armf'.
ARM_CC  = arm-palmos-gcc
AB      = $(B)/arm
ARM_INC = -nostdinc -Iarm/libc -Ipalm/libc -I$(shell $(ARM_CC) -print-file-name=include) \
          -Icore -Iarm -I$(MBEDTLS)/include -DMBEDTLS_CONFIG_FILE='"pm_mbedtls_config.h"' -DPM_ARM_BLOB
ARM_OPT = -std=gnu99 -O2 -march=armv4t -mthumb-interwork -fno-pic -ffixed-r9 \
          -ffunction-sections -fdata-sections
ARM_CFLAGS = $(ARM_OPT) -Wall $(ARM_INC) -DPM_BUILD_TIME=$(BUILD_TIME)UL
ARM_MBFLAGS = $(ARM_OPT) $(ARM_INC) -I$(MBEDTLS)/library
ARM_SRC = $(wildcard arm/*.c) $(CORE_SRC)
ARM_OBJ = $(addprefix $(AB)/,$(notdir $(ARM_SRC:.c=.o))) $(AB)/stack.o \
          $(patsubst $(MBEDTLS)/library/%.c,$(AB)/mb/%.o,$(MB_SRC))
ARM_H   = $(wildcard arm/*.h arm/libc/*.h core/*.h)

$(AB)/%.o: arm/%.c $(ARM_H) | $(AB)
	$(ARM_CC) $(ARM_CFLAGS) -c $< -o $@

$(AB)/%.o: core/%.c $(ARM_H) | $(AB)
	$(ARM_CC) $(ARM_CFLAGS) -c $< -o $@

$(AB)/%.o: arm/%.s | $(AB)
	arm-palmos-as -march=armv4t -mthumb-interwork $< -o $@

$(AB)/mb/%.o: $(MBEDTLS)/library/%.c core/pm_mbedtls_config.h | $(AB)
	@mkdir -p $(dir $@)
	$(ARM_CC) $(ARM_MBFLAGS) -c $< -o $@

ARM_LD  = arm-palmos-ld --gc-sections
ARM_LIB = $(shell $(ARM_CC) -print-libgcc-file-name)

$(AB)/blob.elf: $(ARM_OBJ) arm/blob.ld
	$(ARM_LD) -T arm/blob.ld -o $@ $(ARM_OBJ) $(ARM_LIB)

$(AB)/blob-high.elf: $(ARM_OBJ) arm/blob.ld
	sed 's/\. = 0;/. = 0x10000000;/' arm/blob.ld > $(AB)/blob-high.ld
	$(ARM_LD) -T $(AB)/blob-high.ld -o $@ $(ARM_OBJ) $(ARM_LIB)

# Linked first, as gas leaves its branches for the linker to fill in.
$(B)/armf0000.bin: $(AB)/cacheflush.o
	arm-palmos-ld -Ttext 0 -e pm_cache_flush -o $(AB)/cacheflush.elf $<
	arm-palmos-objcopy -O binary -j .text $(AB)/cacheflush.elf $@

$(B)/arm.stamp: $(AB)/blob.elf $(AB)/blob-high.elf tools/armblob.py $(B)/armf0000.bin
	python3 tools/armblob.py $(AB)/blob.elf $(AB)/blob-high.elf $(B)
	touch $@

$(B) $(PB) $(PB)/raw $(PB)/obj $(AB):
	mkdir -p $@

# Runs the app in Frond with a local test script, not part of the repo.
run: $(B)/$(PRC)
	@test -f tools/frond-run.py || { echo "make run needs tools/frond-run.py"; exit 1; }
	python3 tools/frond-run.py $<

# Windows CE 2.0 build for the HP 360LX (SH3): make CE=1, build/ce/pMail.exe.
# The WCE200 SH compiler and linker from eMbedded Visual Tools 3.0 under Wine,
# set up by tools/ce-toolchain.sh, with the H/PC 2000 SDK's headers. The
# import libraries are made from ce/*.def, the 360LX ROM's own coredll and
# commctrl exports by ordinal (tools/ce-exports.py), so a call CE 2.0
# doesn't have fails to link. No C runtime: WinMain is the entry point.
CE_PREFIX ?= /mnt/scratch/pMail/wine-evc3
CE_WINE   = WINEPREFIX=$(CE_PREFIX) WINEDEBUG=-all wine
CE_BIN    = C:\evc3\cd1\WCE\WCE200\BIN
CE_INC    = C:\evc3\cd2\HPC30SDK\INCLUDE
CEB       = build/ce
CE_DEFS   = /DSHx /DSH3 /D_SH3_ /DUNDER_CE=200 /D_WIN32_WCE=200 /DUNICODE /D_UNICODE
CE_CFLAGS = /nologo /c /W3 /O2 /I"$(CE_INC)" $(CE_DEFS)
CE_LIBS   = $(CEB)/coredll.lib $(CEB)/commctrl.lib
CE_LINK   = $(CE_WINE) "$(CE_BIN)\LINK.EXE" /nologo /subsystem:windowsce,2.00 /machine:SH3 \
            /entry:WinMain /nodefaultlib
win = $(subst /,\\,$(1))

# The app: ce/pmail.c (the main window), compose_ce.c, setup_ce.c, prog_ce.c, acct_ce.c,
# prefs_ce.c, help_ce.c, lock_ce.c and applog.c over the mail engine in core.lib, with plat_ce.c and the
# C library. About shows the Palm's version, VERSION ID 1 in palm/pMail.rcp.
CE_APP_OBJ = $(patsubst %,$(CEB)/%.obj,pmail compose_ce setup_ce prog_ce acct_ce prefs_ce help_ce lock_ce applog plat_ce)
CE_VERSION := $(shell sed -n 's/^VERSION ID 1 "\(.*\)"/\1/p' palm/pMail.rcp)

$(CEB)/help_ce.obj: palm/pMail.rcp
$(CE_APP_OBJ): $(CEB)/%.obj: ce/%.c $(wildcard ce/*.h ce/libc/*.h core/*.h) | $(CEB)
	$(CE_DIRECT) /I$(call win,$(MBEDTLS)/include) /Ice\\libc /DMBEDTLS_CONFIG_FILE=\"pm_mbedtls_config.h\" \
	  /DPM_BUILD_TIME=$(BUILD_TIME)UL /DPM_VERSION=\"$(CE_VERSION)\" /Fo$(call win,$@) $(call win,$<)

$(CEB)/%.lib: ce/%.def | $(CEB)
	$(CE_WINE) "$(CE_BIN)\LIB.EXE" /nologo /machine:SH3 /def:$(call win,$<) /out:$(call win,$@)

# The icon and the toolbar and list bitmaps: ce/bitmaps.txt to a .res (tools/ce-res.py, as
# the toolchain has no RC), then CVTRES to an object.
$(CEB)/pmail.res: ce/bitmaps.txt tools/ce-res.py | $(CEB)
	python3 tools/ce-res.py $< $@

$(CEB)/pmail_res.obj: $(CEB)/pmail.res
	$(CE_WINE) "$(CE_BIN)\CVTRES.EXE" /nologo /machine:SH3 /windowsce /out:$(call win,$@) $(call win,$<)

$(CEB)/pMail.exe: $(CE_APP_OBJ) $(CEB)/pmail_res.obj $(CEB)/libc.obj $(CEB)/rt.obj $(CEB)/mla.obj $(CEB)/core.lib \
                  $(CEB)/mbedtls.lib $(CE_LIBS) $(CEB)/winsock.lib
	$(CE_LINK) /stack:0x20000 /map:$(call win,$(CEB)/pMail.map) /out:$(call win,$@) $(call win,$^)

# core/, mbedTLS and the host tests on CE. SHCL is C89 with no long long and
# mbedTLS is C99, so these go through gcc's preprocessor (ce/libc for the C
# library headers) and tools/c99to89.py first, then SHCL. The CE platform
# files (ce/plat_ce.c and the test runner) use windows.h and go straight to
# SHCL. ce/rt.c has the division and __int64 helpers SHCL calls, ce/libc.c the
# C library. pmtests.exe runs the host tests and the timings (ce/tests.c);
# tools/frond-run.py --ce --tests runs it in Frond, and --ce --net its net
# group (ce/nettest.c) against servers on the host. The TLS pool is 64 KB here:
# Gmail's handshake needs over 48 KB on CE.
CE_CPP    = cpp -undef -nostdinc -w -U__has_builtin -U__has_attribute \
            -Ice/libc -Icore -I$(MBEDTLS)/include -I$(MBEDTLS)/library \
            -DMBEDTLS_CONFIG_FILE='"pm_mbedtls_config.h"' -D_SH3_ -DSHx -DSH3 \
            -DUNDER_CE=200 -D_WIN32_WCE=200 -DPM_CE -DPM_CE_CPP -DPM_BUILD_TIME=$(BUILD_TIME)UL \
            -DPM_TLS_BUFSIZE=65536UL
CE_C89    = $(CE_WINE) "$(CE_BIN)\SHCL.EXE" /nologo /c /O2 $(CE_DEFS)
CE_DIRECT = $(CE_WINE) "$(CE_BIN)\SHCL.EXE" /nologo /c /W3 /O2 /D_CRTIMP= /I"$(CE_INC)" /Icore \
            $(CE_DEFS) /DPM_CE
CE_TESTS  = core dns crypto lock psk imap smtp
CE_CORE_OBJ = $(patsubst core/%.c,$(CEB)/core/%.obj,$(CORE_SRC))
CE_MB_OBJ   = $(patsubst $(MBEDTLS)/library/%.c,$(CEB)/mb/%.obj,$(MB_SRC))
CE_TEST_OBJ = $(patsubst %,$(CEB)/test/test_%.obj,$(CE_TESTS)) $(CEB)/test/bench.obj \
              $(CEB)/test/net.obj $(CEB)/test/anchors_b.obj $(CEB)/plat_ce_t.obj $(CEB)/testio.obj $(CEB)/tests.obj
CE_RT_OBJ   = $(CEB)/libc_t.obj $(CEB)/rt.obj $(CEB)/mla.obj

$(CEB)/core/%.c: core/%.c tools/c99to89.py | $(CEB)
	@mkdir -p $(dir $@)
	$(CE_CPP) -MMD -MF $@.d -MT $@ $< > $@.i
	python3 tools/c99to89.py $@.i $@

$(CEB)/mb/%.c: $(MBEDTLS)/library/%.c core/pm_mbedtls_config.h tools/c99to89.py | $(CEB)
	@mkdir -p $(dir $@)
	$(CE_CPP) -MMD -MF $@.d -MT $@ $< > $@.i
	python3 tools/c99to89.py $@.i $@

$(CEB)/test/test_%.c: host/test_%.c tools/c99to89.py | $(CEB)
	@mkdir -p $(dir $@)
	$(CE_CPP) -Dmain=test_$*_main -MMD -MF $@.d -MT $@ $< > $@.i
	python3 tools/c99to89.py $@.i $@

$(CEB)/test/bench.c: ce/bench.c tools/c99to89.py | $(CEB)
	@mkdir -p $(dir $@)
	$(CE_CPP) -Dmain=bench_main -MMD -MF $@.d -MT $@ $< > $@.i
	python3 tools/c99to89.py $@.i $@

# The net group (ce/nettest.c) adds a test CA to the anchors, so it has the
# built-in ones under another name.
$(CEB)/test/net.c: ce/nettest.c tools/c99to89.py | $(CEB)
	@mkdir -p $(dir $@)
	$(CE_CPP) -Dmain=net_main -MMD -MF $@.d -MT $@ $< > $@.i
	python3 tools/c99to89.py $@.i $@

$(CEB)/test/anchors_b.c: core/trust_anchors.c tools/c99to89.py | $(CEB)
	@mkdir -p $(dir $@)
	$(CE_CPP) -Dpm_trust_anchors=pm_trust_anchors_builtin -MMD -MF $@.d -MT $@ $< > $@.i
	python3 tools/c99to89.py $@.i $@

$(CEB)/core/%.obj: $(CEB)/core/%.c
	$(CE_C89) /W3 /Fo$(call win,$@) $(call win,$<)

$(CEB)/mb/%.obj: $(CEB)/mb/%.c
	$(CE_C89) /W1 /Fo$(call win,$@) $(call win,$<)

# SHCL's /O2 gets SHA-384 and SHA-512 wrong (wrong digests on the 360LX), so no optimising there.
$(CEB)/mb/sha512.obj: $(CEB)/mb/sha512.c
	$(CE_C89) /W1 /Od /Fo$(call win,$@) $(call win,$<)

$(CEB)/test/%.obj: $(CEB)/test/%.c
	$(CE_C89) /W1 /Fo$(call win,$@) $(call win,$<)

$(CEB)/libc.obj $(CEB)/rt.obj: $(CEB)/%.obj: ce/%.c $(wildcard ce/libc/*.h) | $(CEB)
	$(CE_WINE) "$(CE_BIN)\SHCL.EXE" /nologo /c /W3 /O2 /Ice\\libc $(CE_DEFS) /Fo$(call win,$@) $(call win,$<)

# The C library with rand, printf and sscanf, for the tests.
$(CEB)/libc_t.obj: ce/libc.c $(wildcard ce/libc/*.h) | $(CEB)
	$(CE_WINE) "$(CE_BIN)\SHCL.EXE" /nologo /c /W3 /O2 /Ice\\libc $(CE_DEFS) /DPM_CE_TEST /Fo$(call win,$@) $(call win,$<)

$(CEB)/mla.obj: ce/mla.asm | $(CEB)
	$(CE_WINE) "$(CE_BIN)\SHASM.EXE" -nologo -cpu=SH3 -Fo$(call win,$@) $(call win,$<)

$(CEB)/testio.obj $(CEB)/tests.obj: $(CEB)/%.obj: ce/%.c $(wildcard ce/*.h ce/libc/*.h core/*.h) | $(CEB)
	$(CE_DIRECT) /DPM_BUILD_TIME=$(BUILD_TIME)UL /Fo$(call win,$@) $(call win,$<)

$(CEB)/plat_ce_t.obj: ce/plat_ce.c $(wildcard ce/*.h ce/libc/*.h core/*.h) | $(CEB)
	$(CE_DIRECT) /DPM_CE_TEST /Fo$(call win,$@) $(call win,$<)

$(CEB)/mbedtls.lib: $(CE_MB_OBJ)
	rm -f $@
	$(CE_WINE) "$(CE_BIN)\LIB.EXE" /nologo /machine:SH3 /out:$(call win,$@) $(call win,$^)

$(CEB)/core.lib: $(CE_CORE_OBJ)
	rm -f $@
	$(CE_WINE) "$(CE_BIN)\LIB.EXE" /nologo /machine:SH3 /out:$(call win,$@) $(call win,$^)

$(CEB)/pmtests.exe: $(CE_TEST_OBJ) $(CE_RT_OBJ) $(CEB)/core.lib $(CEB)/mbedtls.lib $(CEB)/coredll.lib \
                   $(CEB)/winsock.lib
	$(CE_LINK) /stack:0x40000 /map:$(call win,$(CEB)/pmtests.map) /out:$(call win,$@) $(call win,$^)

# The CAB for CE 2.0 on SH3 (make CE=1 cab): CabWiz from the H/PC 2000 SDK under Wine
# reads ce/pMail.inf and writes pMail.CAB (the .000 setup file and pMail.exe, uncompressed)
# beside it, here in build/ce/cab.
CE_CABWIZ = C:\evc3\cd2\HPC30SDK\APPINST\BIN\CABWIZ.EXE

ifeq ($(WM)$(HPC),)
cab: $(CEB)/pMail.cab
endif

$(CEB)/pMail.cab: $(CEB)/pMail.exe ce/pMail.inf
	rm -rf $(CEB)/cab
	mkdir -p $(CEB)/cab
	cp ce/pMail.inf $(CEB)/pMail.exe $(CEB)/cab/
	cd $(CEB)/cab && $(CE_WINE) "$(CE_CABWIZ)" pMail.inf /err err.txt >/dev/null || { cat err.txt; exit 1; }
	mv $(CEB)/cab/pMail.CAB $@

-include $(wildcard $(CEB)/core/*.d $(CEB)/mb/*.d $(CEB)/test/*.d)

$(CEB):
	mkdir -p $@

# ARM builds: make WM=1 for Pocket PC 2003 to WM 6.5 (build/wm), make HPC=1 for
# H/PC 2000 (the Jornada 720, build/hpc); make WM=1 cab or HPC=1 cab for the CAB.
# The WCE300 ARM compiler and the Pocket PC SDK from eMbedded Visual Tools 3.0,
# set up by tools/ce-toolchain.sh in the same Wine prefix. H/PC 2000 uses the
# H/PC 2000 SDK's headers with the Pocket PC SDK's ARM libraries, as the H/PC
# SDK has none for ARM. Imports are by name, from the SDK's COREDLL.LIB, so
# no ordinal check. core/ and mbedTLS go through cpp and c99to89.py as for
# the 360LX, with PM_CE_ARM for what differs (no SH3 assembly).
ifneq ($(WM),)
CAB       = build/wm
CA_INC    = C:\evc3\POCKTSDK\PROGRAM FILES\INCLUDE
CA_VER    = 300
CA_SUBSYS = 4.20
CA_DEFS_X = /DWIN32_PLATFORM_PSPC=300
CA_INF    = ce/pMail-wm.inf
else
CAB       = build/hpc
CA_INC    = C:\evc3\cd2\HPC30SDK\INCLUDE
CA_VER    = 300
CA_SUBSYS = 3.00
CA_DEFS_X =
CA_INF    = ce/pMail-hpc.inf
endif
CA_BIN    = C:\evc3\WCE\WCE300\BIN
CA_LIB    = C:\evc3\POCKTSDK\PROGRAM FILES\LIB\ARM
CA_CABWIZ = C:\evc3\POCKTSDK\PROGRAM FILES\SUPPORT\ACTIVESYNCSDK\WINDOWS CE APPLICATION INSTALLATION\CABWIZ\CABWIZ.EXE
CA_DEFS   = /DARM /D_ARM_ /DUNDER_CE=$(CA_VER) /D_WIN32_WCE=$(CA_VER) $(CA_DEFS_X) /DUNICODE /D_UNICODE /QRarch4
CA_CC     = $(CE_WINE) "$(CA_BIN)\CLARM.EXE" /nologo /c /O2 $(CA_DEFS)
CA_CPP    = cpp -undef -nostdinc -w -U__has_builtin -U__has_attribute \
            -Ice/libc -Icore -I$(MBEDTLS)/include -I$(MBEDTLS)/library \
            -DMBEDTLS_CONFIG_FILE='"pm_mbedtls_config.h"' -DARM -D_ARM_ \
            -DUNDER_CE=$(CA_VER) -D_WIN32_WCE=$(CA_VER) -DPM_CE -DPM_CE_ARM -DPM_CE_CPP \
            -DPM_BUILD_TIME=$(BUILD_TIME)UL -DPM_TLS_BUFSIZE=65536UL
CA_LINK   = $(CE_WINE) "$(CA_BIN)\LINK.EXE" /nologo /subsystem:windowsce,$(CA_SUBSYS) /machine:ARM \
            /entry:WinMain /nodefaultlib
CA_CORE_OBJ = $(patsubst core/%.c,$(CAB)/core/%.obj,$(CORE_SRC))
CA_MB_OBJ   = $(patsubst $(MBEDTLS)/library/%.c,$(CAB)/mb/%.obj,$(MB_SRC))

$(CAB)/core/%.c: core/%.c tools/c99to89.py
	@mkdir -p $(@D)
	$(CA_CPP) -MMD -MF $@.d -MT $@ $< > $@.i
	python3 tools/c99to89.py $@.i $@

$(CAB)/mb/%.c: $(MBEDTLS)/library/%.c core/pm_mbedtls_config.h tools/c99to89.py
	@mkdir -p $(@D)
	$(CA_CPP) -MMD -MF $@.d -MT $@ $< > $@.i
	python3 tools/c99to89.py $@.i $@

$(CAB)/core/%.obj: $(CAB)/core/%.c
	$(CA_CC) /W3 /Fo$(call win,$@) $(call win,$<)

$(CAB)/mb/%.obj: $(CAB)/mb/%.c
	$(CA_CC) /W1 /Fo$(call win,$@) $(call win,$<)

$(CAB)/core.lib: $(CA_CORE_OBJ)
	rm -f $@
	$(CE_WINE) "$(CA_BIN)\LIB.EXE" /nologo /machine:ARM /out:$(call win,$@) $(call win,$^)

$(CAB)/mbedtls.lib: $(CA_MB_OBJ)
	rm -f $@
	$(CE_WINE) "$(CA_BIN)\LIB.EXE" /nologo /machine:ARM /out:$(call win,$@) $(call win,$^)

$(CAB)/libc.obj: ce/libc.c $(wildcard ce/libc/*.h)
	@mkdir -p $(@D)
	$(CA_CC) /W3 /Ice\\libc /Fo$(call win,$@) $(call win,$<)

$(CAB)/hello_arm.obj: ce/hello_arm.c $(wildcard core/*.h ce/*.h)
	@mkdir -p $(@D)
	$(CA_CC) /W3 /D_CRTIMP= /I"$(CA_INC)" /Icore /Ice\\libc /I$(call win,$(MBEDTLS)/include) \
	  /DMBEDTLS_CONFIG_FILE=\"pm_mbedtls_config.h\" /DPM_CE /DPM_CE_ARM /DPM_TLS_BUFSIZE=65536UL /DPM_BUILD_TIME=$(BUILD_TIME)UL \
	  /Fo$(call win,$@) $(call win,$<)

# ce/plat_ce.c as on the 360LX, with PM_CE_ARM (and PM_CE_WM from the Pocket PC headers).
$(CAB)/plat_ce.obj: ce/plat_ce.c $(wildcard ce/*.h core/*.h)
	@mkdir -p $(@D)
	$(CA_CC) /W3 /D_CRTIMP= /I"$(CA_INC)" /Icore /Ice\\libc /DPM_CE /DPM_CE_ARM /Fo$(call win,$@) $(call win,$<)

# The app: CA_UI_OBJ is the UI (the 360LX's on H/PC 2000), CA_BASE_OBJ what every
# ARM build shares. A Pocket PC UI swaps only CA_UI_OBJ.
CA_UI_OBJ   = $(patsubst %,$(CAB)/%.obj,pmail compose_ce setup_ce prog_ce acct_ce prefs_ce help_ce lock_ce)
CA_BASE_OBJ = $(patsubst %,$(CAB)/%.obj,applog plat_ce libc pmail_res) $(CAB)/core.lib $(CAB)/mbedtls.lib
CA_SYSLIBS  = "$(CA_LIB)\COREDLL.LIB" "$(CA_LIB)\CORELIBC.LIB" "$(CA_LIB)\COMMCTRL.LIB"
# Pocket PC: the same UI with PM_CE_WM (one pane at a time), plus the shell's menu bars and dialogs.
ifneq ($(WM),)
CA_UI_OBJ  += $(CAB)/wm_ce.obj
CA_SYSLIBS += "$(CA_LIB)\AYGSHELL.LIB"
endif

$(CAB)/help_ce.obj: palm/pMail.rcp
$(CA_UI_OBJ) $(CAB)/applog.obj: $(CAB)/%.obj: ce/%.c $(wildcard ce/*.h ce/libc/*.h core/*.h)
	@mkdir -p $(@D)
	$(CA_CC) /W3 /D_CRTIMP= /I"$(CA_INC)" /Icore /Ice\\libc /I$(call win,$(MBEDTLS)/include) \
	  /DMBEDTLS_CONFIG_FILE=\"pm_mbedtls_config.h\" /DPM_CE /DPM_CE_ARM /DPM_BUILD_TIME=$(BUILD_TIME)UL \
	  /DPM_VERSION=\"$(CE_VERSION)\" /Fo$(call win,$@) $(call win,$<)

$(CAB)/pmail.res: ce/bitmaps.txt tools/ce-res.py
	@mkdir -p $(@D)
	python3 tools/ce-res.py $< $@

$(CAB)/pmail_res.obj: $(CAB)/pmail.res
	$(CE_WINE) "$(CA_BIN)\CVTRES.EXE" /nologo /machine:ARM /windowsce /out:$(call win,$@) $(call win,$<)

$(CAB)/pMail.exe: $(CA_UI_OBJ) $(CA_BASE_OBJ)
	$(CA_LINK) /stack:0x20000 /map:$(call win,$(CAB)/pMail.map) /out:$(call win,$@) \
	  $(call win,$^) $(CA_SYSLIBS)

# plat_ce with the tests' extras (the dial-up entry and the modem lines) for the hello.
$(CAB)/plat_ce_test.obj: ce/plat_ce.c $(wildcard ce/*.h core/*.h)
	@mkdir -p $(@D)
	$(CA_CC) /W3 /D_CRTIMP= /I"$(CA_INC)" /Icore /Ice\\libc /DPM_CE /DPM_CE_ARM /DPM_CE_TEST /Fo$(call win,$@) $(call win,$<)

# The 14a/14b self-test and network check, for the Frond runs: make WM=1 hello or HPC=1 hello.
$(CAB)/hello.exe: $(CAB)/hello_arm.obj $(CAB)/plat_ce_test.obj $(CAB)/libc.obj $(CAB)/core.lib $(CAB)/mbedtls.lib
	$(CA_LINK) /stack:0x20000 /map:$(call win,$(CAB)/hello.map) /out:$(call win,$@) \
	  $(call win,$^) "$(CA_LIB)\COREDLL.LIB" "$(CA_LIB)\CORELIBC.LIB"

ifneq ($(WM)$(HPC),)
hello: $(CAB)/hello.exe
endif

ifneq ($(WM)$(HPC),)
cab: $(CAB)/pMail.cab
endif

$(CAB)/pMail.cab: $(CAB)/pMail.exe $(CA_INF)
	rm -rf $(CAB)/cab
	mkdir -p $(CAB)/cab
	cp $(CA_INF) $(CAB)/cab/pMail.inf
	cp $(CAB)/pMail.exe $(CAB)/cab/
	cd $(CAB)/cab && $(CE_WINE) "$(CA_CABWIZ)" pMail.inf /err err.txt >/dev/null || { cat err.txt; exit 1; }
	mv $(CAB)/cab/pMail.CAB $@

.SECONDARY: $(CA_CORE_OBJ:.obj=.c) $(CA_MB_OBJ:.obj=.c)
-include $(wildcard $(CAB)/core/*.d $(CAB)/mb/*.d)

# Host build of core/ and mbedTLS, for tests on Linux. PM_TLS_MEMSTATS
# turns on mbedTLS's allocator statistics for tlsprobe's pool reading.
HB         = $(B)/host
HOST_CC    = gcc
MB_DEFS    = -DMBEDTLS_CONFIG_FILE='"pm_mbedtls_config.h"' -DPM_TLS_MEMSTATS
HOST_INC   = -Icore -I$(MBEDTLS)/include
HOST_CFLAGS = -O2 -Wall -Wextra -DPM_CACHE_PART $(HOST_INC) $(MB_DEFS) -DPM_BUILD_TIME=$(BUILD_TIME)UL
MB_CFLAGS  = -O2 -Wall -Icore -I$(MBEDTLS)/include -I$(MBEDTLS)/library $(MB_DEFS)

# pm_eng needs the Palm side; host-c89 still checks it. pm_wire is only in test_core.
CORE_OBJ = $(patsubst %.c,$(HB)/%.o,$(filter-out core/pm_eng.c core/pm_wire.c,$(CORE_SRC)))
MB_OBJ   = $(patsubst %.c,$(HB)/%.o,$(MB_SRC))
CORE_H   = $(wildcard core/*.h)
LIBMB    = $(HB)/libmbedtls.a

host: $(HB)/tlsprobe $(HB)/imapcat $(HB)/pskserver host-c89

host-test: $(HB)/test_core $(HB)/test_crypto $(HB)/test_lock $(HB)/test_psk $(HB)/pskserver $(HB)/test_imap $(HB)/test_smtp $(HB)/test_dns
	$(HB)/test_core
	$(HB)/test_dns
	$(HB)/test_crypto
	$(HB)/test_lock
	$(HB)/test_psk $(HB)/pskserver $(HB)/pskserver.log
	$(HB)/test_imap
	$(HB)/test_smtp

# core/ has to build with gcc 2.95 on the Palm, so check it as C89.
# mbedTLS itself is C99 and isn't checked.
host-c89:
	$(HOST_CC) -std=c89 -pedantic -Wall -Wextra -Dinline=__inline__ -DPM_CACHE_PART \
		-Icore -isystem $(MBEDTLS)/include $(MB_DEFS) -fsyntax-only $(CORE_SRC)

$(HB)/core/%.o: core/%.c $(CORE_H)
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) -c $< -o $@

$(HB)/host/%.o: host/%.c $(CORE_H)
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) -c $< -o $@

$(HB)/$(MBEDTLS)/%.o: $(MBEDTLS)/%.c core/pm_mbedtls_config.h
	@mkdir -p $(dir $@)
	$(HOST_CC) $(MB_CFLAGS) -c $< -o $@

$(LIBMB): $(MB_OBJ)
	rm -f $@
	ar rcs $@ $^

$(HB)/tlsprobe: $(HB)/host/tlsprobe.o $(HB)/host/plat_posix.o $(CORE_OBJ) $(LIBMB)
	$(HOST_CC) -o $@ $^

$(HB)/imapcat: $(HB)/host/imapcat.o $(HB)/host/plat_posix.o $(CORE_OBJ) $(LIBMB)
	$(HOST_CC) -o $@ $^

$(HB)/test_imap: $(HB)/host/test_imap.o $(HB)/host/plat_posix.o $(CORE_OBJ) $(LIBMB)
	$(HOST_CC) -o $@ $^

$(HB)/test_smtp: $(HB)/host/test_smtp.o $(HB)/host/plat_posix.o $(CORE_OBJ) $(LIBMB)
	$(HOST_CC) -o $@ $^

$(HB)/test_crypto: $(HB)/host/test_crypto.o $(HB)/host/plat_posix.o $(CORE_OBJ) $(LIBMB)
	$(HOST_CC) -o $@ $^

$(HB)/test_lock: $(HB)/host/test_lock.o $(HB)/host/plat_posix.o $(CORE_OBJ) $(LIBMB)
	$(HOST_CC) -o $@ $^

$(HB)/test_psk: $(HB)/host/test_psk.o $(HB)/host/plat_posix.o $(CORE_OBJ) $(LIBMB)
	$(HOST_CC) -o $@ $^

# host/pskserver, the stand-in for Pollen's port 4444: mbedTLS as a TLS
# 1.3 PSK server, with its own config and library.
PSK_DEFS   = -DMBEDTLS_CONFIG_FILE='"pskserver_config.h"'
PSK_MB_OBJ = $(patsubst %.c,$(HB)/pskmb/%.o,$(wildcard $(MBEDTLS)/library/*.c))
LIBPSKMB   = $(HB)/libpskmb.a

$(HB)/pskmb/$(MBEDTLS)/%.o: $(MBEDTLS)/%.c host/pskserver_config.h
	@mkdir -p $(dir $@)
	$(HOST_CC) -O2 -Ihost -I$(MBEDTLS)/include -I$(MBEDTLS)/library $(PSK_DEFS) -c $< -o $@

$(LIBPSKMB): $(PSK_MB_OBJ)
	rm -f $@
	ar rcs $@ $^

$(HB)/pskserver: host/pskserver.c host/pskserver_config.h core/pm_b32.c $(CORE_H) $(LIBPSKMB)
	$(HOST_CC) -O2 -Wall -Ihost -Icore -I$(MBEDTLS)/include $(PSK_DEFS) \
		-o $@ host/pskserver.c core/pm_b32.c $(LIBPSKMB)

# pm_dns reads replies from the network: its tests run under ASan and UBSan.
$(HB)/test_dns: host/test_dns.c core/pm_dns.c core/pm_dns.h core/pm_err.h
	@mkdir -p $(dir $@)
	$(HOST_CC) -std=c89 -pedantic -Wall -Wextra -g -O1 -fsanitize=address,undefined \
		-fno-sanitize-recover=all -Icore -o $@ host/test_dns.c core/pm_dns.c

$(HB)/test_core: $(HB)/host/test_core.o $(HB)/host/plat_posix.o $(HB)/core/pm_wire.o $(CORE_OBJ) $(LIBMB)
	$(HOST_CC) -o $@ $^

clean:
	rm -rf $(B)

.PHONY: all run clean host host-test host-c89 cab hello
