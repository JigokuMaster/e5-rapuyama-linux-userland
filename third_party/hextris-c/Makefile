# Hextris (C / SDL 1.2) - desktop Linux build.
# For Symbian / other targets just compile the same sources with your toolchain.

CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
CFLAGS  += -Icore $(shell sdl-config --cflags)
LDLIBS  += $(shell sdl-config --libs) -lm

CORE    = core/hextris.c core/hx_render.c core/hx_font.c
OBJS    = $(CORE:.c=.o) sdl12/hx_sdl.o

hextris: $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(LDLIBS)

%.o: %.c core/hextris.h core/hx_math.h core/hx_font.h
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJS) hextris

.PHONY: clean
