CC      ?= gcc
CFLAGS  ?= -O2 -Wall
PREFIX  ?= /usr/local

PKG_CFLAGS := $(shell pkg-config --cflags gtk+-3.0)
PKG_LIBS   := $(shell pkg-config --libs gtk+-3.0)

notepad: notepad.c
	$(CC) $(CFLAGS) $(PKG_CFLAGS) $< -o $@ $(PKG_LIBS)

install: notepad
	install -Dm755 notepad $(DESTDIR)$(PREFIX)/bin/notepad
	install -Dm644 notepad.desktop $(DESTDIR)$(PREFIX)/share/applications/notepad.desktop

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/notepad $(DESTDIR)$(PREFIX)/share/applications/notepad.desktop

clean:
	rm -f notepad

.PHONY: install uninstall clean
