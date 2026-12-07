EE_BIN = boxing.elf
EE_OBJS = main.o audsrv_irx.o
ifneq ($(wildcard $(PS2SDK)/iop/irx/freesd.irx),)
EE_OBJS += freesd_irx.o
EE_CFLAGS += -DHAVE_FREESD
endif
EE_INCS += -I$(PS2DEV)/gsKit/include
EE_LDFLAGS += -L$(PS2DEV)/gsKit/lib
EE_LIBS = -lgskit -ldmakit -laudsrv -lpad -lm -lc -lkernel

all: $(EE_BIN)

# Modulo IOP de audio embebido en el ELF
audsrv_irx.c:
	$(PS2SDK)/bin/bin2c $(PS2SDK)/iop/irx/audsrv.irx audsrv_irx.c audsrv_irx

freesd_irx.c:
	$(PS2SDK)/bin/bin2c $(PS2SDK)/iop/irx/freesd.irx freesd_irx.c freesd_irx

# La musica (music.raw = pelea, menu.raw = menu) se embebe desde main.c con .incbin.
# Si falta alguno de los archivos se crea vacio para que el juego compile igual (sin esa pista).
main.o: music.raw menu.raw

music.raw:
	: > music.raw

menu.raw:
	: > menu.raw

# ISO booteable para PCSX2 / NetherSX2
iso: $(EE_BIN)
	mkdir -p iso
	cp $(EE_BIN) iso/SLUS_000.01
	printf 'BOOT2 = cdrom0:\\SLUS_000.01;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n' > iso/SYSTEM.CNF
	mkisofs -iso-level 1 -V BOXING_LEAGUE -o boxing.iso iso

clean:
	rm -f $(EE_BIN) $(EE_OBJS) audsrv_irx.c freesd_irx.c freesd_irx.o boxing.iso
	rm -rf iso

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.eeglobal
