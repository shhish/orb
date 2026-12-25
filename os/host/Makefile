CFLAGS = -std=c11 -D_DEFAULT_SOURCE -O2 -Wall -Wextra -Werror -I../gfx/include -I../demo -I../shell -I../games/include
GFX = $(wildcard ../gfx/src/*.c)
HDR = $(wildcard ../gfx/include/*.h ../gfx/src/*.h ../demo/*.h ../shell/*.h)
SAN = -fsanitize=address,undefined
OUT ?= build/shots

build/render: render.c ../demo/scenes.c $(GFX) $(HDR)
	@mkdir -p build
	$(CC) $(CFLAGS) $(SAN) -o $@ $(filter %.c,$^) -lm

build/sim: sim.c ../shell/shell.c ../shell/ring.c $(wildcard ../games/*.c) $(GFX) $(HDR)
	@mkdir -p build
	$(CC) $(CFLAGS) $(SAN) -o $@ $(filter %.c,$^) -lm

# Renderer scenes as PNG.
shots: build/render
	@mkdir -p $(OUT)
	./build/render $(OUT)
	python3 sheet.py $(OUT)

# The shell's scripted walk: checks behaviour and saves every screen.
sim: build/sim
	@rm -rf build/sim-shots && mkdir -p build/sim-shots
	./build/sim build/sim-shots
	python3 sheet.py build/sim-shots

# The Orb in a window, to try without a board (needs SDL2).
SHELL_SRC = ../shell/shell.c ../shell/ring.c $(wildcard ../games/*.c) $(GFX)
play: play.c $(SHELL_SRC) $(HDR)
	@mkdir -p build
	$(CC) $(CFLAGS) $$(sdl2-config --cflags) -o build/play $(filter %.c,$^) $$(sdl2-config --libs) -lm
	./build/play

# The README's clips, as frames.
film: play.c $(SHELL_SRC) $(HDR)
	@rm -rf build/film && mkdir -p build
	$(CC) $(CFLAGS) $(SAN) -DNO_WINDOW -o build/film-play $(filter %.c,$^) -lm
	./build/film-play --film build/film

# The board's sounds, from the same code, as WAV files.
sounds: sounds.c ../sound/tones.c ../sound/include/tones.h
	@mkdir -p build/sounds
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror $(SAN) -I../sound/include -o build/sound-render sounds.c ../sound/tones.c -lm
	./build/sound-render build/sounds

# Bots play the games: the difficulty curve, repeatability and frames.
GAMES = $(wildcard ../games/*.c)
build/games-test: games_test.c $(GAMES) $(GFX) $(HDR) $(wildcard ../games/*.h ../games/include/*.h)
	@mkdir -p build
	$(CC) $(CFLAGS) -I../games $(SAN) -o $@ $(filter %.c,$^) -lm

games: build/games-test
	@rm -rf build/game-shots && mkdir -p build/game-shots
	./build/games-test build/game-shots
	python3 sheet.py build/game-shots

# The integer ring rasteriser against a floating-point reference.
arc: test_arc.c compare_arc.py $(GFX) $(HDR)
	@mkdir -p build
	$(CC) $(CFLAGS) -o build/arc-fast test_arc.c $(GFX) -lm
	$(CC) $(CFLAGS) -DGFX_ARC_EXACT -o build/arc-exact test_arc.c $(GFX) -lm
	@./build/arc-fast > build/arc-fast.raw && ./build/arc-exact > build/arc-exact.raw
	python3 compare_arc.py build/arc-fast.raw build/arc-exact.raw

check: arc sim games shots sounds

clean:
	rm -rf build
.PHONY: shots sim games arc sounds play film check clean
