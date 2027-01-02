TARGET = stickwalk
OBJS = src/main.o src/game.o src/audio.o

CFLAGS = -O2 -G0 -Wall -Wextra -std=gnu11 $(DEFS)
LIBS = -lpspgu -lpsputility -lpsppower -lpspaudio -lm

BUILD_PRX = 1
PSP_FW_VERSION = 500

EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = StickWalk
PSP_EBOOT_ICON = $(wildcard assets/ICON0.PNG)
PSP_EBOOT_PIC1 = $(wildcard assets/PIC1.PNG)
ifeq ($(PSP_EBOOT_ICON),)
PSP_EBOOT_ICON = NULL
endif
ifeq ($(PSP_EBOOT_PIC1),)
PSP_EBOOT_PIC1 = NULL
endif

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak

src/main.o: assets/ICON0.PNG assets/PIC1.PNG
