CFLAGS ?= -O2 -Wall -Wextra
PREFIX ?= $(HOME)/.local

gapir: gapir.c
	$(CC) $(CFLAGS) -o $@ $< -framework AudioToolbox

install: gapir
	mkdir -p $(PREFIX)/bin
	ln -sf $(CURDIR)/gapir $(PREFIX)/bin/gapir

clean:
	rm -f gapir
