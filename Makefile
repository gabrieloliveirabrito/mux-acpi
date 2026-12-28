# MUXACPI - build Linux kernel module and native GRUB module
#
# Targets:
#   make            build both (Linux .ko + GRUB .mod)
#   make linux      build src/mux_ko.ko (KVER/KDIR selectable)
#   make grub       build grub/muxacpi.mod
#   make test       safe read-only runtime test helper (see test_module.sh)
#   make clean

SHELL := /bin/bash
KVER ?= $(shell uname -r)
KDIR ?= /lib/modules/$(KVER)/build

# Some CachyOS kernels are built with clang; use matching toolchain automatically.
KERNEL_USES_CLANG := $(shell test -f "$(KDIR)/include/config/auto.conf" && \
	grep -q '^CONFIG_CC_IS_CLANG=y' "$(KDIR)/include/config/auto.conf" && echo 1 || echo 0)
ifeq ($(KERNEL_USES_CLANG),1)
LLVM ?= 1
endif

.PHONY: all linux grub test clean help

all: linux grub

linux:
	@if [ ! -d "$(KDIR)" ]; then \
		echo "ERRO: headers do kernel não encontrados em '$(KDIR)'."; \
		echo "Instale linux-headers para $(KVER) ou passe KVER=<versão> / KDIR=<caminho>."; \
		exit 1; \
	fi
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)/src" $(if $(LLVM),LLVM=$(LLVM)) modules

grub:
	./grub/build.sh

test:
	./test_module.sh build

clean:
	@if [ -d "$(KDIR)" ]; then \
		$(MAKE) -C "$(KDIR)" M="$(CURDIR)/src" clean 2>/dev/null || true; \
	fi
	rm -f src/*.ko src/*.o src/*.mod src/*.mod.c src/Module.symvers \
		src/modules.order src/.*.cmd grub/muxacpi.mod

help:
	@echo "MUXACPI - alvos:"
	@echo "  make             compila módulo Linux (mux_ko.ko) + GRUB (muxacpi.mod)"
	@echo "  make linux       compila apenas src/mux_ko.ko"
	@echo "  make grub        compila apenas grub/muxacpi.mod (x86_64-efi)"
	@echo "  make test        compila o módulo Linux"
	@echo "  ./test_module.sh status        teste seguro read-only via insmod"
	@echo "  ./test_module.sh apply dGPU    grava modo (sem auto-reboot)"
	@echo "  ./grub/install-grub.sh --help  instala/configura o módulo no GRUB"
	@echo "  make clean"
	@echo ""
	@echo "Kernel atual: $(KVER)  |  KDIR=$(KDIR)"
	@echo "Se o build do kernel atual não existir, use: make linux KVER=7.4.0-6-cachyos"
