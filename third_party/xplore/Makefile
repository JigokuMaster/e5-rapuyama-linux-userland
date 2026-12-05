# X-plore for Linux - SDL 1.2 backend (step 1)
#
#   make                      build <repo>/build/e5/bin/xplore   (or "make xplore" at the repo root)
#   make dist                 <repo>/build/e5/apps/xplore/{xplore,Explorer/Data.dta}
#   make run CROSS=           native build + start
#   make restage              throw the staged sources away, copy+patch again
# add XPLORE_SRC=/path/to/X-plore if it is not found automatically
#
# XPLORE_SRC is the checked-out X-plore repository (the directory that contains
# Include/, LibSrc/ and LcgApps/). It is never modified: sources are copied to
# the stage directory and fixed up there (include case/slashes, 64-bit and clang fixes).
#
# The E5 cross settings are in Makefile.local.

# Per-machine overrides (e.g. cross toolchain for the E5) go in Makefile.local, not here.
HERE       := $(dir $(lastword $(MAKEFILE_LIST)))
REPO       := $(abspath $(HERE)../..)
HOST       ?= arm-linux-gnueabi
-include Makefile.local

# the X-plore tree: here, in X-plore/ below, or next to this directory
XPLORE_SRC ?= $(firstword $(foreach d,. X-plore ../X-plore,$(if $(wildcard $(d)/Include),$(d))))
PLATFORM   := $(if $(CROSS),e5,sdl)
OUT        := $(REPO)/build/$(PLATFORM)
BUILD      ?= $(OUT)/obj/third_party/xplore
# outside build/, so "make clean" keeps edits made in the staged sources
STAGE      ?= $(REPO)/_deps/xplore-stage
OBJ        := $(BUILD)/obj
XPLORE_BIN := $(OUT)/bin/xplore
APPDIR     := $(OUT)/apps/xplore

CXX        ?= c++
# cross build for the E5:  make CROSS=arm-linux-gnueabi- STATIC=1 SDL_CFLAGS=... SDL_LIBS=...
ifneq ($(CROSS),)
CXX        := $(CROSS)g++
endif
ifneq ($(STATIC),)
LDFLAGS    += -static
endif
PYTHON     ?= python3

SDL_CFLAGS ?= $(shell sdl-config --cflags 2>/dev/null)
SDL_LIBS   ?= $(shell sdl-config --libs 2>/dev/null || echo -lSDL)

OPT        ?= -O2
DEFS       := -DLINUX -DUNIX_FILE_SYSTEM -DEXPLORER -DNDEBUG -D_UNICODE -DSTDC

INCS       := -I$(STAGE)/Include -I$(STAGE)/LibSrc/Common -I$(STAGE)/LcgApps/src \
              -I$(STAGE)/LcgApps/src/Explorer -I$(STAGE)/LibSrc/ImgLib/PNG -I$(STAGE)/LibSrc/ImgLib/JPG

# -fshort-wchar: the code base uses 16-bit wchar (L"..." literals) everywhere.
# -w: the sources are 15+ years old and warn about everything under a modern compiler.
CXXFLAGS_ALL := $(OPT) -std=gnu++98 -fshort-wchar -fno-rtti -w -pthread $(DEFS) $(INCS) $(SDL_CFLAGS) -MMD -MP $(CXXFLAGS)
# 16-bit wchar objects vs 32-bit wchar libc: harmless here (no libc wide functions are used)
WCHAR_LD     := $(shell echo 'int main(){return 0;}' | $(CXX) -x c++ - -o /dev/null -Wl,--no-wchar-size-warning 2>/dev/null && echo -Wl,--no-wchar-size-warning)
LDLIBS_ALL   := $(SDL_LIBS) -lz -lm -pthread $(LDLIBS)

# ---- portable core -----------------------------------------------------------------------

COMMON := Base64 Bits C_file_base C_math C_vector Cstr Fixed Md5 Memory Network QuickSort RndGen \
          SecureData SerialNum SocketBase TextUtils Thread TimeDate TinyEncrypt Xml ZipCreate \
          ZipRawFile ZipRead Graphics Image SkinsOwn SoundBase SoundMixer Config Mode \
          DynamicARMCode EncryptedCode SelfCheck
UI     := About FatalError FormattedMessage InfoMessage MultiQuestion Question TextEdit TextEntry UserInterface
APP    := AudioPreview BtSend FileBrowser Graphics ImageViewer Main Parser ScanDirs SimpleSoundPlayer Viewer \
          Explorer/Explorer Explorer/Rar Explorer/VideoPreview
IMG    := BMP/ImgLoadBMP GIF/imgloadgif ICO/ImgLoadICO JPG/ImgLoadJPG PCX/ImgLoadPCX \
          PNG/ImgLoadPNG PNG/Png PNG/PngError PNG/PngMem PNG/PngRead PNG/PngSet PNG/PngTrans \
          PNG/Pngrio PNG/Pngrtran PNG/Pngrutil

CORE_SRCS := $(addprefix LibSrc/Common/,$(addsuffix .cpp,$(COMMON))) \
             $(addprefix LibSrc/Common/UserInterface/,$(addsuffix .cpp,$(UI))) \
             $(addprefix LcgApps/src/,$(addsuffix .cpp,$(APP))) \
             $(addprefix LibSrc/ImgLib/,$(addsuffix .cpp,$(IMG)))
CORE_OBJS := $(patsubst %.cpp,$(OBJ)/%.o,$(CORE_SRCS))

# ---- Linux backend (this directory) --------------------------------------------------------

LINUX_SRCS := $(wildcard LibSrc/Linux/*.cpp)
LINUX_OBJS := $(patsubst LibSrc/Linux/%.cpp,$(OBJ)/linux/%.o,$(LINUX_SRCS))

OBJS := $(CORE_OBJS) $(LINUX_OBJS)

# -------------------------------------------------------------------------------------------

.PHONY: all stage restage dist run clean
.SECONDARY:
all: $(XPLORE_BIN)

$(XPLORE_BIN): $(OBJS)
	@mkdir -p $(@D)
	$(CXX) -o $@ $(OBJS) $(WCHAR_LD) $(LDFLAGS) $(LDLIBS_ALL)

stage: $(STAGE)/.stamp

# Staging happens only when the stage directory does not exist yet (or via 'make restage'), never
# implicitly because a tool script changed - so edits made inside it are not lost.
# Permanent hand fixes: add them to tools/patches.py (or change the original sources).
$(STAGE)/.stamp:
	@test -n "$(XPLORE_SRC)" || { echo "set XPLORE_SRC=/path/to/X-plore"; exit 1; }
	$(PYTHON) tools/stage.py "$(XPLORE_SRC)" "$(STAGE)"
	@touch $@

restage:
	rm -rf $(STAGE)
	$(MAKE) $(STAGE)/.stamp

# every core object needs the staged tree
$(OBJ)/%.o: $(STAGE)/%.cpp | $(STAGE)/.stamp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS_ALL) -c $< -o $@

$(CORE_OBJS): $(STAGE)/.stamp
$(STAGE)/%.cpp: $(STAGE)/.stamp ;

$(OBJ)/linux/%.o: LibSrc/Linux/%.cpp $(STAGE)/.stamp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS_ALL) -c $< -o $@

dist: $(XPLORE_BIN)
	@mkdir -p $(APPDIR)/Explorer
	cp $(XPLORE_BIN) $(APPDIR)/
	cp $(STAGE)/LcgApps/Explorer/Data.dta $(APPDIR)/Explorer/
	cp $(STAGE)/LcgApps/Explorer/icon.png $(APPDIR)

run: dist
	cd $(APPDIR) && ./xplore

clean:
	rm -rf $(BUILD) $(XPLORE_BIN) $(APPDIR)

# header dependency files written by -MMD (only existing ones, so nothing tries to 'make' them)
-include $(wildcard $(OBJ)/*.d $(OBJ)/*/*.d $(OBJ)/*/*/*.d $(OBJ)/*/*/*/*.d $(OBJ)/*/*/*/*/*.d)
