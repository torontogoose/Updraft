# Updraft - cross build for Windows 11 x64 with mingw-w64, plus host-side tests.
CC      = x86_64-w64-mingw32-gcc
WINDRES = x86_64-w64-mingw32-windres
CFLAGS  = -std=c11 -Os -municode -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 \
          -Wall -Wextra -Wshadow -Wformat=2 -Wno-format-nonliteral -Werror -fno-strict-aliasing \
          -ffunction-sections -fstack-protector-strong -Isrc
LDFLAGS = -municode -mwindows -static -s -Wl,--gc-sections -Wl,--dynamicbase -Wl,--nxcompat -Wl,--high-entropy-va \
          -Wl,--subsystem,windows:6.0 -Wl,--major-os-version,6 -Wl,--minor-os-version,0
LIBS    = -lhid -lsetupapi -lcomctl32 -ladvapi32 -lshell32 -luser32 -lgdi32 -lkernel32 -lssp
CORE    = src/protocol.c src/curve.c src/config.c src/engine.c
WINSRC  = src/main.c src/ui.c src/sensors.c src/autostart.c

all: dist/Updraft.exe

build/app.res.o: res/app.rc res/app.manifest res/*.ico res/*.bin src/resource.h
	@mkdir -p build
	$(WINDRES) -I res -O coff -o $@ res/app.rc

dist/Updraft.exe: $(CORE) $(WINSRC) src/hid.c src/*.h build/app.res.o
	@mkdir -p dist
	$(CC) $(CFLAGS) -o $@ $(CORE) $(WINSRC) src/hid.c build/app.res.o $(LDFLAGS) $(LIBS)
	python3 tools/check_pe.py $@

# test build: simulated cooler + temperatures from a file
build/Updraft_mock.exe: $(CORE) $(WINSRC) tests/hid_mock.c src/*.h build/app.res.o
	$(CC) $(CFLAGS) -DCL_MOCK -o $@ $(CORE) $(WINSRC) tests/hid_mock.c build/app.res.o $(LDFLAGS) $(LIBS)

# Windows-side test tools (smoke test with the real build, screenshots, memory measurement)
build/smoke_real.exe build/shot_ui.exe build/measure.exe: build/%.exe: tests/%.c src/resource.h src/app.h
	$(CC) -std=c11 -O1 -municode -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -Wall -Wextra -Werror -Isrc -o $@ $< -static -lcomctl32 -luser32 -lpsapi

build/e2e_driver.exe: tests/e2e_driver.c src/resource.h src/app.h
	$(CC) -std=c11 -O1 -municode -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -Wall -Wextra -Werror -Isrc -o $@ tests/e2e_driver.c -static -lcomctl32 -luser32

test: build/test_core
	./build/test_core

build/test_core: $(CORE) tests/test_core.c src/*.h
	@mkdir -p build
	gcc -std=c11 -O1 -g -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion -Werror \
	    -fsanitize=address,undefined -fno-sanitize-recover=all -Isrc -o $@ tests/test_core.c $(CORE) -lm

clean:
	rm -rf build dist/Updraft.exe
.PHONY: all test clean
