PALMSDK ?= /mnt/scratch/pMail/palm-os-sdk
PALMOS  ?= $(PALMSDK)/sdk-4/include

CC     = m68k-palmos-gcc
GCCINC := $(shell $(CC) -print-file-name=include)
BEARSSL = third_party/bearssl
BUILD_TIME := $(shell date -u -d 'today 00:00' +%s)

# int is 32 bits (-mnoshort) so BearSSL and core/ build as on the host.
# PM_TLS_RSA_ONLY: RSA chains check in about a third of the time of
# ECDSA ones on the VZ (see PLAN.md). PALM_DEFS adds test switches:
# -DPM_PALM_TRACE (socket calls on screen).
# palm/libc stands in for libc headers; prc-tools' libc.a is 16-bit int.
CFLAGS = -O2 -mnoshort -Wall -Wno-unknown-pragmas -nostdinc -Ipalm/libc -I$(GCCINC) \
         -I$(PALMOS) -I$(PALMOS)/Core -I$(PALMOS)/Core/System \
         -I$(PALMOS)/Core/UI -I$(PALMOS)/Core/Hardware -I$(PALMOS)/Libraries \
         -I$(PALMOS)/Libraries/PalmOSGlue -I$(PALMOS)/Dynamic -I$(PALMOS)/Extensions \
         -I$(PALMOS)/Extensions/ExpansionMgr \
         -Icore -I$(BEARSSL)/inc -I$(BEARSSL)/src -DPM_BUILD_TIME=$(BUILD_TIME)UL \
         -DPM_TLS_RSA_ONLY $(PALM_DEFS)

B  = build
PB = $(B)/palm

all: $(B)/pMail.prc

$(B)/art/.done: tools/make_icons.py art/*.txt
	python3 tools/make_icons.py
	touch $@

# Palm build: each C file to assembly, tools/palmseg.py spreads the files
# over the code sections in palm/segments.txt, then assemble and link
# with the section script from m68k-palmos-multigen.
PALM_C  = $(wildcard palm/*.c) $(wildcard core/*.c) \
          $(filter-out %/sysrng.c,$(wildcard $(BEARSSL)/src/*/*.c))
PALM_S  = $(addprefix $(PB)/raw/,$(notdir $(PALM_C:.c=.s)))
PALM_O  = $(addprefix $(PB)/obj/,$(notdir $(PALM_C:.c=.o)))
PALM_H  = $(wildcard palm/*.h palm/libc/*.h core/*.h $(BEARSSL)/inc/*.h $(BEARSSL)/src/*.h)

vpath %.c palm core $(sort $(dir $(wildcard $(BEARSSL)/src/*/*.c)))

$(PB)/raw/%.s: %.c $(PALM_H) | $(PB)/raw
	$(CC) $(CFLAGS) -S $< -o $@

$(PB)/seg.stamp: $(PALM_S) palm/segments.txt tools/palmseg.py
	python3 tools/palmseg.py palm/segments.txt $(PB)/seg $(PALM_S)
	touch $@

$(PB)/obj/%.o: $(PB)/seg.stamp | $(PB)/obj
	$(CC) -c $(PB)/seg/$*.s -o $@

$(PB)/pMail-sections.s $(PB)/pMail-sections.ld: palm/pMail.def | $(PB)
	cd $(PB) && m68k-palmos-multigen ../../palm/pMail.def

$(PB)/pMail-sections.o: $(PB)/pMail-sections.s
	$(CC) -c $< -o $@

# libgcc for the 64-bit and 32-bit multiply and divide helpers; no libc.
$(B)/pMail: $(PALM_O) $(PB)/pMail-sections.o $(PB)/pMail-sections.ld
	$(CC) -nodefaultlibs -o $@ $(PALM_O) $(PB)/pMail-sections.o $(PB)/pMail-sections.ld -lgcc -lcrt -lgcc
	@python3 tools/palmsizes.py $@

$(B)/bin.stamp: palm/pMail.rcp palm/pMailRsc.h $(B)/art/.done
	pilrc -q -I palm palm/pMail.rcp $(B)
	touch $@

$(B)/pMail.prc: $(B)/pMail $(B)/bin.stamp palm/pMail.def
	build-prc -o $@ palm/pMail.def $(B)/pMail $(B)/*.bin

$(B) $(PB) $(PB)/raw $(PB)/obj:
	mkdir -p $@

run: $(B)/pMail.prc
	python3 tools/frond-run.py $<

# Host build of core/ and BearSSL, for tests on Linux.
HB         = $(B)/host
HOST_CC    = gcc
HOST_INC   = -Icore -I$(BEARSSL)/inc -I$(BEARSSL)/src
HOST_CFLAGS = -O2 -Wall -Wextra $(HOST_INC) -DPM_BUILD_TIME=$(BUILD_TIME)UL
BR_CFLAGS  = -O2 -Wall -Wextra -I$(BEARSSL)/inc -I$(BEARSSL)/src

CORE_SRC = $(wildcard core/*.c)
BR_SRC   = $(wildcard $(BEARSSL)/src/*/*.c)
CORE_OBJ = $(patsubst %.c,$(HB)/%.o,$(CORE_SRC))
BR_OBJ   = $(patsubst %.c,$(HB)/%.o,$(BR_SRC))
CORE_H   = $(wildcard core/*.h)

host: $(HB)/tlsprobe $(HB)/imapcat host-c89

host-test: $(HB)/test_core $(HB)/test_imap $(HB)/test_smtp
	$(HB)/test_core
	$(HB)/test_imap
	$(HB)/test_smtp

# core/ has to build with gcc 2.95 on the Palm, so check it as C89.
host-c89:
	$(HOST_CC) -std=c89 -pedantic -Wall -Wextra -Dinline=__inline__ \
		-Icore -isystem $(BEARSSL)/inc -fsyntax-only $(CORE_SRC)

$(HB)/core/%.o: core/%.c $(CORE_H)
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) -c $< -o $@

$(HB)/host/%.o: host/%.c $(CORE_H)
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) -c $< -o $@

$(HB)/$(BEARSSL)/%.o: $(BEARSSL)/%.c
	@mkdir -p $(dir $@)
	$(HOST_CC) $(BR_CFLAGS) -c $< -o $@

$(HB)/libbearssl.a: $(BR_OBJ)
	rm -f $@
	ar rcs $@ $^

$(HB)/tlsprobe: $(HB)/host/tlsprobe.o $(HB)/host/plat_posix.o $(CORE_OBJ) $(HB)/libbearssl.a
	$(HOST_CC) -o $@ $^

$(HB)/imapcat: $(HB)/host/imapcat.o $(HB)/host/plat_posix.o $(CORE_OBJ) $(HB)/libbearssl.a
	$(HOST_CC) -o $@ $^

$(HB)/test_imap: $(HB)/host/test_imap.o $(HB)/host/plat_posix.o $(CORE_OBJ) $(HB)/libbearssl.a
	$(HOST_CC) -o $@ $^

$(HB)/test_smtp: $(HB)/host/test_smtp.o $(HB)/host/plat_posix.o $(CORE_OBJ) $(HB)/libbearssl.a
	$(HOST_CC) -o $@ $^

$(HB)/test_core: $(HB)/host/test_core.o $(HB)/host/plat_posix.o $(CORE_OBJ) $(HB)/libbearssl.a
	$(HOST_CC) -o $@ $^

clean:
	rm -rf $(B)

.PHONY: all run clean host host-test host-c89
