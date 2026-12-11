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
	build-prc -o $@ -n pMail -c pMal $(B)/pMail $(B)/*.bin

$(B):
	mkdir -p $@

run: $(B)/pMail.prc
	python3 tools/frond-run.py $<

clean:
	rm -rf $(B)

.PHONY: all run clean
