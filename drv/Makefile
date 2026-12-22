# Out-of-tree build of the AES42HAT ASoC codec driver.
#   make            build against the running kernel
#   sudo make install   install into /lib/modules/<version>/updates and run depmod;
#                       ALSA (iec958 device) and WirePlumber (Pro Audio) configuration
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
	install -D -m 644 50-aes42hat.conf /etc/alsa/conf.d/50-aes42hat.conf
	install -D -m 644 50-aes42hat-wireplumber.conf /etc/wireplumber/wireplumber.conf.d/50-aes42hat.conf

.PHONY: all clean install
