# Regression lane: save states must be frame-exact and deterministic.
#
#   make -C tests/savestate_determinism check IWAD=/abs/path/to/freedoom1.wad
#
# Checks immediate unserialize->serialize byte equality and 120-frame
# replay equality (video frames, audio samples, and final state) across
# multiple save points in E1M1 and the title screen.

CORE   ?= ../../prboom_libretro.so
IWAD   ?= freedoom1.wad
SYSDIR ?= ../..
RA     := ../..
CFLAGS ?= -O1 -g -Wall -W
CFLAGS += -I$(RA)/libretro/libretro-common/include
ifneq ($(SAN),)
CFLAGS += -fsanitize=$(SAN) -fno-omit-frame-pointer
endif

all: savestate_determinism_test

savestate_determinism_test: savestate_determinism_test.c
	$(CC) $(CFLAGS) -o $@ $< -ldl

check: all
	@test -f $(IWAD) || { echo "no IWAD at $(IWAD); pass IWAD=<path>"; exit 2; }
	./savestate_determinism_test $(CORE) $(IWAD) $(SYSDIR)

clean:
	rm -f savestate_determinism_test

.PHONY: all check clean
