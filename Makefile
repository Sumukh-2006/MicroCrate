CC      ?= cc
CFLAGS  ?= -O2 -g
WARN    := -std=gnu11 -Wall -Wextra -Wshadow -Wformat=2 -Wstrict-prototypes
SRC     := $(wildcard src/*.c)
HDR     := $(wildcard src/*.h) kernel/monitor_ioctl.h
WORK    := $(patsubst workloads/%.c,build/%,$(wildcard workloads/*.c))
KDIR    ?= /lib/modules/$(shell uname -r)/build

all: user module
user: build/microcrate $(WORK)

build/microcrate: $(SRC) $(HDR) | build
	$(CC) $(CFLAGS) $(WARN) $(LDFLAGS) -o $@ $(SRC) -pthread

# Static, so they run inside any root file system.
build/%: workloads/%.c | build
	$(CC) $(CFLAGS) $(WARN) -static -o $@ $<

build:
	mkdir -p build

module:
	$(MAKE) -C kernel KDIR=$(KDIR)

# Log pipeline under ThreadSanitizer. Needs no root.
unit: | build
	$(CC) -O1 -g $(WARN) -fsanitize=thread -o build/test_logpipe tests/test_logpipe.c src/logpipe.c -pthread
	build/test_logpipe

# Everything else, in a throwaway virtual machine. Needs Docker.
test:
	tests/vm.sh test

bench:
	tests/vm.sh bench

clean:
	rm -rf build
	-$(MAKE) -C kernel clean KDIR=$(KDIR)

.PHONY: all user module unit test bench clean
