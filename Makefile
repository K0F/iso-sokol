CC ?= cc
CFLAGS_COMMON := -std=c11 -Wall -Wextra -Isrc
SOKOL ?= ../sokol
SHDC ?= $(HOME)/.local/bin/sokol-shdc
BACKEND ?= gles3
AUDIO_BACKEND ?= pulse

ifeq ($(BACKEND),glcore)
    BACKEND_DEFS := -DSOKOL_GLCORE
    GL_LIBS := -lGL
else
    BACKEND_DEFS := -DSOKOL_GLES3
    GL_LIBS := -lEGL -lGLESv2
endif

ifeq ($(AUDIO_BACKEND),alsa)
    AUDIO_DEFS := -DSAUDIO_USE_ALSA
    AUDIO_LIBS := -lasound
else
    AUDIO_DEFS :=
    AUDIO_LIBS := -lpulse-simple -lpulse
endif

SOKOL_INCS := -I$(SOKOL) -I$(SOKOL)/util
APP_LIBS := $(GL_LIBS) $(AUDIO_LIBS) -lX11 -lXi -lXcursor -ldl -lm -lpthread

# Windows (MinGW-w64) cross-compilation settings
WIN_CC ?= x86_64-w64-mingw32-gcc
WIN_BACKEND ?= d3d11
WIN_CFLAGS := -O2 -DNDEBUG -std=c11 -Wall -Wextra -Isrc -D__USE_MINGW_ANSI_STDIO=1
WIN_SOKOL_INCS := -isystem $(SOKOL) -isystem $(SOKOL)/util
WIN_LDFLAGS := -mwindows -static-libgcc

ifeq ($(WIN_BACKEND),glcore)
    WIN_BACKEND_DEFS := -DSOKOL_GLCORE
    WIN_GFX_LIBS := -lopengl32
else
    WIN_BACKEND_DEFS := -DSOKOL_D3D11
    WIN_GFX_LIBS := -ld3d11 -ldxgi
endif
WIN_LIBS := $(WIN_GFX_LIBS) -lole32 -lgdi32 -lkernel32 -luser32 -lshell32 -lws2_32 -lm

CORE_SRCS := src/map.c src/astar.c src/units.c src/atlas.c src/synth_audio.c src/osc_audio.c src/campaign.c src/net.c
CORE_HDRS := $(wildcard src/*.h)
APP_SRCS := $(CORE_SRCS) src/render.c src/main.c

all: iso-sokol

shader: src/sprite.glsl src/terrain.glsl
	$(SHDC) -i src/sprite.glsl -o src/sprite.glsl.h -l glsl410:glsl300es:hlsl5 -f sokol --ifdef
	$(SHDC) -i src/terrain.glsl -o src/terrain.glsl.h -l glsl410:glsl300es:hlsl5 -f sokol --ifdef

iso-sokol: $(APP_SRCS) $(CORE_HDRS) src/sprite.glsl.h src/terrain.glsl.h
	$(CC) -O2 $(CFLAGS_COMMON) $(BACKEND_DEFS) $(AUDIO_DEFS) $(SOKOL_INCS) $(APP_SRCS) -o $@ $(APP_LIBS)

iso-sokol.exe: $(APP_SRCS) $(CORE_HDRS) src/sprite.glsl.h src/terrain.glsl.h
	$(WIN_CC) $(WIN_CFLAGS) $(WIN_BACKEND_DEFS) $(WIN_SOKOL_INCS) $(APP_SRCS) -o $@ $(WIN_LDFLAGS) $(WIN_LIBS)

iso-sokol-gl.exe: $(APP_SRCS) $(CORE_HDRS) src/sprite.glsl.h src/terrain.glsl.h
	$(WIN_CC) $(WIN_CFLAGS) -DSOKOL_GLCORE $(WIN_SOKOL_INCS) $(APP_SRCS) -o $@ $(WIN_LDFLAGS) -lopengl32 -lole32 -lgdi32 -lkernel32 -luser32 -lshell32 -lws2_32 -lm

win64: iso-sokol.exe

win64-gl: iso-sokol-gl.exe

test_engine: tests/test_engine.c $(CORE_SRCS) $(CORE_HDRS)
	$(CC) -O1 -g $(CFLAGS_COMMON) -fsanitize=address,undefined tests/test_engine.c $(CORE_SRCS) -o $@ -lm

test: test_engine
	./test_engine

test_engine.exe: tests/test_engine.c $(CORE_SRCS) $(CORE_HDRS)
	$(WIN_CC) $(WIN_CFLAGS) tests/test_engine.c $(CORE_SRCS) -o $@ -static-libgcc -lws2_32 -lm

win64-test: test_engine.exe
	wine ./test_engine.exe

win64-dist: iso-sokol.exe iso-sokol-gl.exe
	mkdir -p dist/iso-sokol-win64/audio
	cp -f iso-sokol.exe dist/iso-sokol-win64/iso-sokol.exe
	cp -f iso-sokol-gl.exe dist/iso-sokol-win64/iso-sokol-gl.exe
	cp -f audio/iso_sokol_audio.scd dist/iso-sokol-win64/audio/iso_sokol_audio.scd
	cp -f README.md dist/iso-sokol-win64/README.md

bench_engine: tests/test_engine.c $(CORE_SRCS) $(CORE_HDRS)
	$(CC) -O2 -DNDEBUG -DBENCH_MODE $(CFLAGS_COMMON) tests/test_engine.c $(CORE_SRCS) -o $@ -lm

bench: bench_engine
	./bench_engine

run: iso-sokol
	./iso-sokol

audio:
	PIPEWIRE_LATENCY=1024/48000 pw-jack sclang audio/iso_sokol_audio.scd

clean:
	rm -f iso-sokol test_engine bench_engine iso-sokol.exe iso-sokol-gl.exe test_engine.exe *.o

.PHONY: all shader test bench run audio clean win64 win64-gl win64-test win64-dist
