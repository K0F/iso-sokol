CC ?= cc
CFLAGS_COMMON := -std=c11 -Wall -Wextra -Isrc
SOKOL ?= ../sokol
SHDC ?= $(HOME)/.local/bin/sokol-shdc
BACKEND ?= gles3

ifeq ($(BACKEND),glcore)
    BACKEND_DEFS := -DSOKOL_GLCORE
    GL_LIBS := -lGL
else
    BACKEND_DEFS := -DSOKOL_GLES3
    GL_LIBS := -lEGL -lGLESv2
endif

SOKOL_INCS := -I$(SOKOL) -I$(SOKOL)/util
APP_LIBS := $(GL_LIBS) -lX11 -lXi -lXcursor -ldl -lm -lpthread

CORE_SRCS := src/map.c src/astar.c src/units.c src/atlas.c src/osc_audio.c src/campaign.c
CORE_HDRS := $(wildcard src/*.h)
APP_SRCS := $(CORE_SRCS) src/render.c src/main.c

all: iso-sokol

shader: src/sprite.glsl src/terrain.glsl
	$(SHDC) -i src/sprite.glsl -o src/sprite.glsl.h -l glsl410:glsl300es -f sokol --ifdef
	$(SHDC) -i src/terrain.glsl -o src/terrain.glsl.h -l glsl410:glsl300es -f sokol --ifdef

iso-sokol: $(APP_SRCS) $(CORE_HDRS) src/sprite.glsl.h src/terrain.glsl.h
	$(CC) -O2 $(CFLAGS_COMMON) $(BACKEND_DEFS) $(SOKOL_INCS) $(APP_SRCS) -o $@ $(APP_LIBS)

test_engine: tests/test_engine.c $(CORE_SRCS) $(CORE_HDRS)
	$(CC) -O1 -g $(CFLAGS_COMMON) -fsanitize=address,undefined tests/test_engine.c $(CORE_SRCS) -o $@ -lm

test: test_engine
	./test_engine

bench_engine: tests/test_engine.c $(CORE_SRCS) $(CORE_HDRS)
	$(CC) -O2 -DNDEBUG -DBENCH_MODE $(CFLAGS_COMMON) tests/test_engine.c $(CORE_SRCS) -o $@ -lm

bench: bench_engine
	./bench_engine

run: iso-sokol
	./iso-sokol

audio:
	PIPEWIRE_LATENCY=1024/48000 pw-jack sclang audio/iso_sokol_audio.scd

clean:
	rm -f iso-sokol test_engine bench_engine *.o

.PHONY: all shader test bench run audio clean
