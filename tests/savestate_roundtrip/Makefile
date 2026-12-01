# Regression lane: savestates must be complete, load-stable snapshots.
#
#   make -C tests/savestate_roundtrip check IWAD=/abs/path/to/freedoom1.wad
#
# Drives a New Game through active play (movement, turning, strafing,
# firing, interacting) and checks two invariants at several points
# (both menu and in-level, on tic and sub-tic frames):
#   1. serialize -> unserialize -> serialize yields byte-identical buffers
#      (even when the two destination buffers start with different sentinel
#      bytes, catching uninitialized padding as well as unstable state).
#   2. Continuing N frames without load vs loading the snapshot and
#      continuing the same N frames with identical inputs produces
#      byte-identical video frames and byte-identical final savestates.
#
# SAN= builds the harness under a sanitizer, to be paired with a core
# built the same way.

RA     := ../..
IWAD   ?= freedoom1.wad
CFLAGS ?= -O1 -g -Wall -W
CFLAGS += -std=c89 -I$(RA)/libretro/libretro-common/include
ifneq ($(SAN),)
CFLAGS += -fsanitize=$(SAN) -fno-omit-frame-pointer
endif

ifeq ($(OS),Windows_NT)
CORE   ?= ../../prboom_libretro.dll
EXE    := savestate_roundtrip_test.exe
LIBS   :=
else
CORE   ?= ../../prboom_libretro.so
EXE    := savestate_roundtrip_test
LIBS   := -ldl
endif

all: $(EXE)

$(EXE): savestate_roundtrip_test.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

check: all
	@test -f $(IWAD) || { echo "no IWAD at $(IWAD); pass IWAD=<path>"; exit 2; }
	./$(EXE) $(CORE) $(IWAD)

clean:
	rm -f savestate_roundtrip_test savestate_roundtrip_test.exe

.PHONY: all check clean
