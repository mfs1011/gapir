CFLAGS ?= -O2 -Wall -Wextra
PREFIX ?= $(HOME)/.local
UNAME := $(shell uname -s)

ifeq ($(UNAME),Darwin)
  LDLIBS = -framework CoreFoundation -framework CoreAudio -framework AudioToolbox
  EXE = gapir
else ifeq ($(OS),Windows_NT)
  LDLIBS = -static -lws2_32 -lole32 -lshell32
  EXE = gapir.exe
else
  LDLIBS = -lpthread -ldl -lm
  EXE = gapir
endif

$(EXE): gapir.c vendor/miniaudio.h
	$(CC) $(CFLAGS) -o $@ gapir.c $(LDLIBS)

install: $(EXE)
	mkdir -p $(PREFIX)/bin
	ln -sf $(CURDIR)/$(EXE) $(PREFIX)/bin/$(EXE)

clean:
	rm -f gapir gapir.exe
.PHONY: install clean
