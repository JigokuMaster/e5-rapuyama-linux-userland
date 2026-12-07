# LVGL apps (src/apps/*) and the plain C programs (src/*, e.g. the task daemon).
# Every such directory that holds .c files is one binary.
#   make                   everything for the phone: apps, programs, third party
#   make apps              only our apps and programs
#   make TARGET=sdl        native build of the apps with SDL2 (needs libsdl2-dev)
#   make TARGET=e5 NAME    one app only (NAME = its directory)
#   make LVGL_V=x.y.z      other LVGL version (run "make clean" when switching)
#   make LVGL=path         LVGL sources elsewhere
# first: scripts/fetch-lvgl.sh
#   make yaft supertux xplore hextris   third party programs (cross build; need SDL first)
#   make third_party              all four, ready to copy in build/e5/{bin,apps}
#   make sdcard                   build everything and stage out/e5linux-userland{,.zip}
# src/* programs are Linux only, so they are built for TARGET=e5 only.
# output: build/$(TARGET)/bin/
TARGET ?= e5
HOST   ?= arm-linux-gnueabi
LVGL_V ?= 9.6.0
LVGL   ?= _deps/lvgl-$(LVGL_V)
UI     := src/lvui
OUT    := build/$(TARGET)
OBJ    := $(OUT)/obj
BIN    := $(OUT)/bin
LIB    := $(OUT)/liblvgl.a

ifeq ($(TARGET),e5)
CC      := $(HOST)-gcc
AR      := $(HOST)-ar
STRIP   := $(HOST)-strip
ARCH    ?= -march=armv6zk -mfpu=vfp -mfloat-abi=softfp
CFLAGS  := -Os $(ARCH) -ffunction-sections -fdata-sections
LDFLAGS := -static -Wl,--gc-sections
LIBS    := -lm
else ifeq ($(TARGET),sdl)
CC      ?= gcc
AR      ?= ar
STRIP   := true
CFLAGS  = -O2 -g -DTARGET_SDL $(shell sdl2-config --cflags)
LDFLAGS :=
LIBS    = $(shell sdl2-config --libs) -lm
else
$(error unknown TARGET '$(TARGET)': use sdl or e5)
endif

APPS := $(sort $(notdir $(patsubst %/,%,$(dir $(wildcard src/apps/*/*.c)))))

# plain C programs: every src/ directory except apps and lvui
ifeq ($(TARGET),e5)
PROGS := $(filter-out apps lvui,$(sort $(notdir $(patsubst %/,%,$(dir $(wildcard src/*/*.c))))))
# SDL is optional: used if it was built into _deps
SDLCONFIG  ?= $(wildcard _deps/$(HOST)/prefix/bin/sdl-config)
SDL_CFLAGS := $(if $(SDLCONFIG),$(shell $(SDLCONFIG) --cflags))
SDL_LIBS   := $(if $(SDLCONFIG),$(shell $(SDLCONFIG) --static-libs))
endif

THIRD := yaft supertux xplore hextris
# the ones whose directory is there; "all" builds them for the phone
THIRD_HAVE := $(if $(wildcard third_party/yaft*),yaft) \
	$(if $(wildcard third_party/supertux*),supertux) \
	$(if $(wildcard third_party/x*plore*),xplore) \
	$(if $(wildcard third_party/hextris*),hextris)

# check the LVGL parts only if an app is going to be built
ifneq ($(filter-out clean sdcard third_party $(THIRD) $(PROGS),$(or $(MAKECMDGOALS),all)),)
ifeq ($(wildcard $(UI)/lv_conf.h),)
$(error $(UI)/lv_conf.h not found)
endif
ifeq ($(wildcard $(LVGL)/src/core/lv_obj.c),)
$(error LVGL sources not found in $(LVGL)/src: run scripts/fetch-lvgl.sh)
endif
ifeq ($(APPS),)
$(error no sources found in src/apps/*/)
endif
endif

CFLAGS   += -I$(UI) -I$(LVGL) -DLV_CONF_INCLUDE_SIMPLE
LVGL_SRC := $(shell find $(LVGL)/src -name '*.c' 2>/dev/null)
LVGL_OBJ := $(LVGL_SRC:%.c=$(OBJ)/%.o)

ifeq ($(TARGET),e5)
all: apps $(THIRD_HAVE)
else
all: apps
endif
apps: $(APPS) $(PROGS)

$(OBJ)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(LIB): $(LVGL_OBJ)
	rm -f $@
	$(AR) rcs $@ $^

define APP_RULE
$(1)_OBJ := $$(patsubst %.c,$(OBJ)/%.o,$$(wildcard src/apps/$(1)/*.c))
$(1): $(BIN)/$(1)
$(BIN)/$(1): $$($(1)_OBJ) $(LIB)
	@mkdir -p $$(@D)
	$$(CC) $$($(1)_OBJ) $(LIB) $$(LDFLAGS) $$(LIBS) -o $$@
	$$(STRIP) $$@
-include $$($(1)_OBJ:.o=.d)
.PHONY: $(1)
endef
# keep "all" the default goal
.DEFAULT_GOAL := all
$(foreach a,$(APPS),$(eval $(call APP_RULE,$(a))))

-include $(LVGL_OBJ:.o=.d)

define PROG_RULE
$(1): $(BIN)/$(1)
$(BIN)/$(1): $$(wildcard src/$(1)/*.c src/$(1)/*.h)
	@mkdir -p $$(@D)
	$$(CC) -Os -Wall $(ARCH) $$(SDL_CFLAGS) $$(filter %.c,$$^) -static -s $$(SDL_LIBS) -o $$@
.PHONY: $(1)
endef
$(foreach p,$(PROGS),$(eval $(call PROG_RULE,$(p))))

# third party: each has its own makefile and writes to build/e5/.
third = $(MAKE) -C $(firstword $(wildcard third_party/$(1))) HOST=$(HOST)
yaft:
	+$(call third,yaft*) -f Makefile.e5
supertux:
	+$(call third,supertux*) -f Makefile.e5 dist
xplore:
	+$(call third,x*plore*) dist
# the high scores go to the card's data folder: they must survive an update of apps/
HEXTRIS_SCORES ?= /sd/data/hextris.sco
hextris:
	+$(call third,hextris*) -f Makefile.e5 SCORE_FILE=$(HEXTRIS_SCORES) dist
third_party: $(THIRD)
.PHONY: third_party $(THIRD)

# builds everything first; SDL must be there (third_party/SDL-1.2.15/build.sh)
sdcard:
	+$(MAKE) TARGET=e5 HOST=$(HOST) all
	HOST=$(HOST) scripts/make-sdcard.sh
.PHONY: sdcard

clean:
	rm -rf build out
.PHONY: all apps clean
