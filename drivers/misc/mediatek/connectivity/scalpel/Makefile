# SPDX-License-Identifier: GPL-2.0
# Makefile for scalpel.ko — kernel REPL core

obj-m := scalpel.o

scalpel-objs := \
	scalpel_main.o \
	session.o      \
	ops_raw.o      \
	ops_call.o     \
	ops_dev.o

# Kernel source tree (override with KDIR= on command line)
KDIR ?= /Volumes/CaseSensitive/astro-linux-kernel-4.14

# Cross-compiler for arm64 (override with CROSS_COMPILE= on command line)
CROSS_COMPILE ?= aarch64-linux-gnu-

ARCH := arm64

ccflags-y += -I$(src)/../include

all:
	$(MAKE) -C $(KDIR) M=$(shell pwd) \
		ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) \
		modules

clean:
	$(MAKE) -C $(KDIR) M=$(shell pwd) \
		ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) \
		clean
