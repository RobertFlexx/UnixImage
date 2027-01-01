.POSIX:

CC = cc
CFLAGS = -O2
CPPFLAGS =
LDFLAGS =
LDLIBS =
PKG_CONFIG = pkg-config
THREAD_FLAGS = -pthread
PYTHON = python3

all: uniximage uniximage-cli

uniximage: uniximage.c
	@$(PKG_CONFIG) --exists gtk+-3.0 || { echo "GTK3 not found. Install GTK3 development files or use make cli." >&2; exit 1; }
	$(CC) $(CPPFLAGS) $(CFLAGS) $(THREAD_FLAGS) -o $@ uniximage.c $$($(PKG_CONFIG) --cflags --libs gtk+-3.0) $(LDFLAGS) $(LDLIBS)

uniximage-cli: uniximage.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(THREAD_FLAGS) -DCLI_MODE -o $@ uniximage.c $(LDFLAGS) $(LDLIBS)

cli: uniximage-cli

test:
	$(PYTHON) -m unittest discover -s tests -v

clean:
	rm -f uniximage uniximage-cli

.PHONY: all cli test clean
