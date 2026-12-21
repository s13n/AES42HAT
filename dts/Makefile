# Build and install the AES42HAT device tree overlay.
#
# Ubuntu (flash-kernel, piboot): the boot partition's overlays are refilled on
# every kernel update; flash-kernel takes overlays from /etc/flash-kernel/dtbs
# first, so the overlay is installed there (kept across kernel updates) and
# into the overlays of the current boot assets (effective at the next boot).
# Raspberry Pi OS: set INSTALLDIRS = /boot/firmware/overlays.
# config.txt needs: dtoverlay=AES42HAT
INSTALLDIRS = /etc/flash-kernel/dtbs/overlays /boot/firmware/current/overlays
DTSO = $(wildcard *.dtso)
DTBO = $(DTSO:.dtso=.dtbo)

all: $(DTBO)

%.dtbo: %.dtso
	dtc -I dts -O dtb -o $@ -b 0 -@ $<

clean:
	rm -f *.dtbo

install: all
	for d in $(INSTALLDIRS); do install -d $$d && install -m 644 $(DTBO) $$d/; done

.PHONY: all clean install
