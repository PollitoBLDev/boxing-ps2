EE_BIN = boxing.elf
EE_OBJS = main.o
EE_INCS += -I$(PS2DEV)/gsKit/include
EE_LDFLAGS += -L$(PS2DEV)/gsKit/lib
EE_LIBS = -lgskit -ldmakit -lpad -lm -lc -lkernel

all: $(EE_BIN)

# ISO booteable para PCSX2 / NetherSX2
iso: $(EE_BIN)
	mkdir -p iso
	cp $(EE_BIN) iso/SLUS_000.01
	printf 'BOOT2 = cdrom0:\\SLUS_000.01;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n' > iso/SYSTEM.CNF
	mkisofs -iso-level 1 -V BOXING -o boxing.iso iso

clean:
	rm -f $(EE_BIN) $(EE_OBJS) boxing.iso
	rm -rf iso

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.eeglobal
