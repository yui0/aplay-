# ©2017-2026 YUICHIRO NAKADA

PROGRAM = aplay+
UI_PROGRAM = aplay+ui

ifneq (, $(shell which gcc))
CC = gcc
endif
ifneq (, $(shell which clang))
CC = clang
endif
ifneq (, $(shell which icc))
CC = icc
endif
# clang 22 can ICE on this TU; prefer gcc when available for reliable builds.
ifneq (, $(shell which gcc))
CC = gcc
endif
CFLAGS = -O3 -ffunction-sections -fdata-sections -funroll-loops -finline-functions -ftree-vectorize
#CFLAGS = -Os -ffunction-sections -fdata-sections -funroll-loops -finline-functions -ftree-vectorize -march=native
LDFLAGS = -lasound -lm -Wl,-s -Wl,--gc-sections

# Decoder selection (compile time):
#   make                    cats-codec/ (default) for FLAC, MP3, Vorbis, AAC, WMA (WAV/DSD: codec/)
#   make CODEC=legacy       codec/  : dr_flac, dr_mp3, stb_vorbis, uaac, uwma (WAV: dr_wav)
#   make CATS='FLAC MP3'    with CODEC=legacy: cats-codec only for the listed formats
#                           (FLAC MP3 VORBIS AAC WMA)
CODEC ?= cats
ifeq ($(CODEC),cats)

CFLAGS += -DUSE_CATS_CODEC
endif
CFLAGS += $(foreach f,$(CATS),-DUSE_CATS_$(f))

# Wayland window placement (luna_wm_v1): luna-wm/ is bundled in this tree.  It is used
# when wayland-client (libwayland-dev) is installed; otherwise aplay+ui builds with
# plain GLFW.  Disable with: make ui WAYLAND=0
WAYLAND ?= $(shell pkg-config --exists wayland-client 2>/dev/null && echo 1)
UI_LDFLAGS = -lasound -lglfw -lGL -lpthread -ldl -lm
UI_EXTRA =
ifeq ($(WAYLAND),1)
UI_LDFLAGS += $(shell pkg-config --libs wayland-client)
UI_EXTRA = -DAPLAY_LUNA_WM -D_GNU_SOURCE $(shell pkg-config --cflags wayland-client) -Iluna-wm
endif
.DEFAULT_GOAL := all
#LDFLAGS = -lasound -lm -Wl,-s -Wl,-dead_strip

.PHONY: all
all: $(PROGRAM)

$(PROGRAM): % : %.o
	$(CC) $< -o $@ $(LDFLAGS)

.PHONY: ui
ui: $(UI_PROGRAM)

CODEC_HEADERS := $(wildcard cats-codec/*.h)

$(UI_PROGRAM): aplay+ui.c $(CODEC_HEADERS) aplay+engine.h aplay+cats.h luna-ui/luna-ui.h luna-wm/luna-wm-client.h
	$(CC) $(CFLAGS) $(UI_EXTRA) -o $@ aplay+ui.c $(UI_LDFLAGS)

%.o : %.c $(CODEC_HEADERS) aplay+engine.h aplay+cats.h $(HEAD)
	$(CC) $(CFLAGS) -c $(@F:.o=.c) -o $@

.PHONY: clean
clean:
	$(RM) $(PROGRAM) $(UI_PROGRAM) $(OBJS) _depend.inc *.o

.PHONY: depend
depend: $(OBJS:.o=.c)
	-@ $(RM) _depend.inc
	-@ for i in $^; do cpp -MM $$i | sed "s/\ [_a-zA-Z0-9][_a-zA-Z0-9]*\.c//g" >> _depend.inc; done

-include _depend.inc

aplay+.o $(UI_PROGRAM): $(wildcard cats-codec/*.h)
aplay+.o $(UI_PROGRAM): codec/uwma.h alsa.h tui.h
