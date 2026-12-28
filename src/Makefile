# MUXACPI kernel module Makefile
#
# Preferred build from repository root:
#   make linux [KVER=<versão>] [KDIR=/path/to/kernel/build]
#
# Direct out-of-tree build:
#   make -C src [KDIR=/path/to/kernel/build]

ifneq ($(KERNELRELEASE),)
obj-m += mux_ko.o

else
KDIR ?= /lib/modules/$(shell uname -r)/build

.PHONY: all clean

all:
	@if [ ! -d "$(KDIR)" ]; then \
		echo "ERRO: '$(KDIR)' não existe; instale os headers do kernel ou passe KDIR=..."; \
		exit 1; \
	fi
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" modules

clean:
	@if [ -d "$(KDIR)" ]; then \
		$(MAKE) -C "$(KDIR)" M="$(CURDIR)" clean 2>/dev/null || true; \
	fi
	rm -f *.ko *.o *.mod *.mod.c Module.symvers modules.order .*.cmd
endif
