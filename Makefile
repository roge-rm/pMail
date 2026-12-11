PALMSDK ?= /mnt/scratch/pMail/palm-os-sdk
PALMOS  ?= $(PALMSDK)/sdk-4/include

CC     = m68k-palmos-gcc
CFLAGS = -O2 -Wall -Wno-unknown-pragmas -nostdinc -I$(PALMOS) -I$(PALMOS)/Core -I$(PALMOS)/Core/System \
         -I$(PALMOS)/Core/UI -I$(PALMOS)/Core/Hardware -I$(PALMOS)/Libraries \
         -I$(PALMOS)/Libraries/PalmOSGlue -I$(PALMOS)/Dynamic -I$(PALMOS)/Extensions \
         -I$(PALMOS)/Extensions/ExpansionMgr

B = build

all: $(B)/pMail.prc

$(B)/art/.done: tools/make_icons.py art/*.txt
	python3 tools/make_icons.py
	touch $@

$(B)/main.o: palm/main.c palm/pMailRsc.h | $(B)
	$(CC) $(CFLAGS) -c $< -o $@

$(B)/pMail: $(B)/main.o
	$(CC) -o $@ $^

$(B)/bin.stamp: palm/pMail.rcp palm/pMailRsc.h $(B)/art/.done
	pilrc -q -I palm palm/pMail.rcp $(B)
	touch $@

$(B)/pMail.prc: $(B)/pMail $(B)/bin.stamp
	build-prc -o $@ -n pMail -c RMRF $(B)/pMail $(B)/*.bin

$(B):
	mkdir -p $@

run: $(B)/pMail.prc
	python3 tools/frond-run.py $<

# Host build of core/ and BearSSL, for tests on Linux.
HB         = $(B)/host
BEARSSL    = third_party/bearssl
HOST_CC    = gcc
BUILD_TIME := $(shell date -u -d 'today 00:00' +%s)
HOST_INC   = -Icore -I$(BEARSSL)/inc -I$(BEARSSL)/src
HOST_CFLAGS = -O2 -Wall -Wextra $(HOST_INC) -DPM_BUILD_TIME=$(BUILD_TIME)UL
BR_CFLAGS  = -O2 -Wall -Wextra -I$(BEARSSL)/inc -I$(BEARSSL)/src

CORE_SRC = $(wildcard core/*.c)
BR_SRC   = $(wildcard $(BEARSSL)/src/*/*.c)
CORE_OBJ = $(patsubst %.c,$(HB)/%.o,$(CORE_SRC))
BR_OBJ   = $(patsubst %.c,$(HB)/%.o,$(BR_SRC))
CORE_H   = $(wildcard core/*.h)

host: $(HB)/tlsprobe host-c89

host-test: $(HB)/test_core
	$(HB)/test_core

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

$(HB)/test_core: $(HB)/host/test_core.o $(HB)/host/plat_posix.o $(CORE_OBJ) $(HB)/libbearssl.a
	$(HOST_CC) -o $@ $^

clean:
	rm -rf $(B)

.PHONY: all run clean host host-test host-c89
