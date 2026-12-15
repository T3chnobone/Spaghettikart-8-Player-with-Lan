# Cross-compiles ddraw.dll for 32-bit Windows with MinGW-w64.
#   make SDL2_DIR=/path/to/SDL2-2.30.x/i686-w64-mingw32
# On Windows (MSYS2 MINGW32 shell): pacman -S mingw-w64-i686-gcc mingw-w64-i686-SDL2 make; then `make`.
CROSS   ?= i686-w64-mingw32-
CXX     := $(CROSS)g++
CC      := $(CROSS)gcc
VERSION := 0.9.4
SDL2_DIR ?= deps/SDL2/i686-w64-mingw32
OUT     := build
CXXFLAGS := -O2 -std=c++17 -Wall -Wno-unused-function -Wno-missing-field-initializers \
            -fno-exceptions -fno-rtti -DMMV3_VERSION=\"$(VERSION)\" -I$(SDL2_DIR)/include/SDL2 -Isrc
LDFLAGS := -shared -static -static-libgcc -static-libstdc++ -Wl,--enable-stdcall-fixup -Wl,--kill-at
LIBS    := -L$(SDL2_DIR)/lib -lSDL2 -lopengl32 -lgdi32 -lwinmm -limm32 -lole32 -loleaut32 -lversion \
           -lsetupapi -luuid -ladvapi32 -lshell32 -luser32 -lkernel32 -lcfgmgr32

SRCS := src/config.cpp src/glfuncs.cpp src/renderer.cpp src/ddraw_impl.cpp src/patches.cpp \
        src/input.cpp src/cdmusic.cpp src/settings.cpp src/profiles.cpp src/dllmain.cpp src/texpack.cpp src/videohd.cpp
OBJS := $(SRCS:src/%.cpp=$(OUT)/%.o) $(OUT)/thunks.o $(OUT)/resources.o
WINDRES := $(CROSS)windres

all: $(OUT)/ddraw.dll

$(OUT)/%.o: src/%.cpp src/*.h
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OUT)/texpack.o: src/texpack.cpp src/*.h
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) -Wno-unused-but-set-variable -c $< -o $@

UNUSED_RULE_%: src/%.cpp
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OUT)/thunks.o: src/thunks.S
	@mkdir -p $(OUT)
	$(CC) -c $< -o $@

$(OUT)/resources.o: src/mmv3.rc res/mmv3.ico
	@mkdir -p $(OUT)
	$(WINDRES) -I. $< -O coff -o $@

$(OUT)/ddraw.dll: $(OBJS) src/ddraw.def
	$(CXX) $(LDFLAGS) -o $@ $(OBJS) src/ddraw.def $(LIBS)

dist: $(OUT)/ddraw.dll $(OUT)/texdump.exe
	rm -rf $(OUT)/dist && mkdir -p $(OUT)/dist/shaders
	cp $(OUT)/ddraw.dll mmv3.ini res/mmv3.ico $(OUT)/dist/
	cp shaders/*.glsl $(OUT)/dist/shaders/
	cp README.md $(OUT)/dist/README-mmv3.md
	mkdir -p $(OUT)/dist/textures $(OUT)/dist/luts
	cp dist/textures-README.txt $(OUT)/dist/textures/README.txt
	cp $(OUT)/texdump.exe tools/texdump/README-texdump.txt $(OUT)/dist/textures/
	cp dist/luts-README.txt $(OUT)/dist/luts/README.txt
	cd $(OUT)/dist && zip -qr ../mmv3-$(VERSION)-win32.zip .

# Direct3D 5 smoke test: run next to ddraw.dll with MMV3_SHOT_AT=3 and check the BMP.
test: $(OUT)/d3dtest.exe $(OUT)/scenetest.exe
$(OUT)/scenetest.exe: tests/scenetest.cpp
	@mkdir -p $(OUT)
	$(CXX) -O1 -static -o $@ $< -ldxguid -luuid -lgdi32 -luser32
$(OUT)/d3dtest.exe: tests/d3dtest.cpp
	@mkdir -p $(OUT)
	$(CXX) -O1 -static -o $@ $< -ldxguid -luuid -lgdi32 -luser32

# AI texture upscaler (tools/upscale): a 64-bit console exe that drives realesrgan-ncnn-vulkan.
#   make upscale-dist ESRGAN_DIR=/path/to/realesrgan-ncnn-vulkan-20220424-windows
UPSCALE_VERSION ?= 1.2
CROSS64 ?= x86_64-w64-mingw32-
ESRGAN_DIR ?= deps/realesrgan-ncnn-vulkan-20220424-windows
$(OUT)/upscale.exe: tools/upscale/upscale.cpp tools/upscale/upscale.rc res/mmv3.ico
	@mkdir -p $(OUT)
	$(CROSS64)windres -I. tools/upscale/upscale.rc -O coff -o $(OUT)/upscale-res.o
	$(CROSS64)g++ -O2 -std=c++17 -Wall -Isrc -DUPSCALE_VERSION=\"$(UPSCALE_VERSION)\" tools/upscale/upscale.cpp \
		$(OUT)/upscale-res.o -static -s -o $@ -lshell32 -lole32 -luuid
upscale: $(OUT)/upscale.exe
upscale-dist: $(OUT)/upscale.exe
	rm -rf $(OUT)/upscale-dist && mkdir -p $(OUT)/upscale-dist/realesrgan/models
	cp $(OUT)/upscale.exe tools/upscale/README-upscale.txt tools/upscale/upscale.ini $(OUT)/upscale-dist/
	cp $(ESRGAN_DIR)/realesrgan-ncnn-vulkan.exe $(ESRGAN_DIR)/vcomp140.dll $(OUT)/upscale-dist/realesrgan/
	cp $(ESRGAN_DIR)/models/* $(OUT)/upscale-dist/realesrgan/models/
	cp tools/upscale/licenses/* $(OUT)/upscale-dist/realesrgan/
	cd $(OUT)/upscale-dist && zip -qr ../mmv3-texture-upscaler-$(UPSCALE_VERSION)-win64.zip .

# Offline texture dump (tools/texdump): reads the level files and writes textures\dump\<hash>.png
# with the same names as the in-game dump, without playing.
TEXDUMP_VERSION ?= 1.0
$(OUT)/texdump.exe: tools/texdump/texdump.cpp tools/texdump/texdump.rc res/mmv3.ico
	@mkdir -p $(OUT)
	$(WINDRES) -I. tools/texdump/texdump.rc -O coff -o $(OUT)/texdump-res.o
	$(CXX) -O2 -std=c++17 -Wall -Isrc -DTEXDUMP_VERSION=\"$(TEXDUMP_VERSION)\" tools/texdump/texdump.cpp \
		$(OUT)/texdump-res.o -static -s -o $@
texdump: $(OUT)/texdump.exe
texdump-dist: $(OUT)/texdump.exe
	rm -rf $(OUT)/texdump-dist && mkdir -p $(OUT)/texdump-dist
	cp $(OUT)/texdump.exe tools/texdump/README-texdump.txt $(OUT)/texdump-dist/
	cd $(OUT)/texdump-dist && zip -qr ../mmv3-texdump-$(TEXDUMP_VERSION)-win32.zip .

# AI-upscaled character videos (tools/videos): decodes streams\*.smk with the game's SMACKW32.DLL and
# upscales every frame with Real-ESRGAN into videos\streams\... (32-bit, like SMACKW32.DLL).
VIDEOS_VERSION ?= 1.0
$(OUT)/upscale-videos.exe: tools/videos/upscale-videos.cpp tools/videos/upscale-videos.rc res/mmv3.ico
	@mkdir -p $(OUT)
	$(WINDRES) -I. tools/videos/upscale-videos.rc -O coff -o $(OUT)/upscale-videos-res.o
	$(CXX) -O2 -std=c++17 -Wall -municode -Isrc -DVIDEOS_VERSION=\"$(VIDEOS_VERSION)\" tools/videos/upscale-videos.cpp \
		$(OUT)/upscale-videos-res.o -static -s -o $@
videos: $(OUT)/upscale-videos.exe

clean:
	rm -rf $(OUT)

.PHONY: all dist clean test upscale upscale-dist texdump texdump-dist videos

# Setup (installer/): MMV3-Setup-<version>.exe. It copies the game from the player's own disc or disc
# image and downloads the newest release from GitHub (the zip from `make dist` is included as a
# fallback for offline installs). Needs NSIS 3 (apt install nsis).
$(OUT)/miniz.o: installer/miniz.c installer/miniz.h
	@mkdir -p $(OUT)
	$(CC) -O2 -c $< -o $@
$(OUT)/mmv3-setup-helper.exe: installer/helper.cpp $(OUT)/miniz.o
	$(CXX) -O2 -std=c++17 -Wall -Iinstaller installer/helper.cpp $(OUT)/miniz.o -static -s -o $@ -lwinhttp -lshell32
setup: dist $(OUT)/mmv3-setup-helper.exe installer/mmv3-setup.nsi
	cd installer && makensis -V2 -DVERSION=$(VERSION) mmv3-setup.nsi
