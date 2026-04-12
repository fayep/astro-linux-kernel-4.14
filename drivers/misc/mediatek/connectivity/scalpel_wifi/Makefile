obj-m := scalpel_wifi.o

KDIR := /Volumes/CaseSensitive/astro-linux-kernel-4.14

ccflags-y += -I$(srctree)/drivers/misc/mediatek/connectivity/scalpel
ccflags-y += -I$(srctree)/drivers/misc/mediatek/connectivity/conninfra/include
ccflags-y += -I$(srctree)/drivers/misc/mediatek/connectivity/wlan/core/gen4m/os/linux/hif/axi/include
ccflags-y += -I$(srctree)/drivers/misc/mediatek/connectivity/wlan/core/gen4m/include
ccflags-y += -I$(srctree)/drivers/misc/mediatek/connectivity/wlan/core/gen4m/os/linux/include
ccflags-y += -I$(srctree)/drivers/misc/mediatek/connectivity/wlan/adaptor
ccflags-y += -I$(srctree)/include

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
