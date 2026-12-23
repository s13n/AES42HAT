#!/bin/sh
# Reload the AES42HAT driver module without a reboot (after make install).
#
# The simple card keeps a pointer to the codec's DAI name, which lives in the
# module. Unloading the module while the card is bound leaves that pointer
# dangling, and loading the new module then oopses in snd_soc_find_dai()
# (seen 2026-12-22). So the card is unbound first and bound again afterwards,
# when it reads the names afresh. Needs root. Unbinding waits
# until all programs have closed the card. Phantom power stays as it was.
set -e
CARD=/sys/bus/platform/drivers/asoc-simple-card
CODEC=/sys/bus/i2c/drivers/aes42hat
[ -e $CARD/aes42hat-sound ] && echo aes42hat-sound > $CARD/unbind
[ -e $CODEC/1-0074 ] && echo 1-0074 > $CODEC/unbind
modprobe -r snd_soc_aes42hat
modprobe snd_soc_aes42hat
sleep 1
[ -e $CARD/aes42hat-sound ] || echo aes42hat-sound > $CARD/bind
grep -q AES42HAT /proc/asound/cards && echo "card AES42HAT is back"
