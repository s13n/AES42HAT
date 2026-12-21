# Out-of-tree build of the AES42HAT ASoC codec driver.
#   make            build against the running kernel
#   sudo make install   install into /lib/modules/<version>/updates and run depmod
# The device tree overlay (dts/) binds the driver to the control processor at
# I2C address 0x74 ("ypsiphon,aes42hat").

obj-m += snd-soc-aes42hat.o

KVER ?= $(shell uname -r)
KDIR ?= /lib/modules/$(KVER)/build

all:
	$(MAKE) -C $(KDIR) M=$(CURDIR) modules

clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) clean

install: all
	$(MAKE) -C $(KDIR) M=$(CURDIR) INSTALL_MOD_DIR=updates modules_install
	depmod -a $(KVER)

.PHONY: all clean install
