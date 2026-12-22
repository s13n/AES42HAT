# AES42HAT web interface.
#   sudo make install   copy to /usr/local/lib/aes42hat-web and install the
#                       systemd unit (not enabled: systemctl enable --now aes42hat-web)

PREFIX ?= /usr/local

install:
	install -D -m 755 aes42hat-web $(PREFIX)/lib/aes42hat-web/aes42hat-web
	install -D -m 644 -t $(PREFIX)/lib/aes42hat-web/static static/index.html static/app.js static/aes3.js static/aes42.js static/style.css \
		static/console.html static/console.js
	install -D -m 644 -t $(PREFIX)/lib/aes42hat-web/static/xterm static/xterm/xterm.js static/xterm/xterm.css static/xterm/addon-fit.js static/xterm/LICENSE
	install -D -m 644 aes42hat-web.service /etc/systemd/system/aes42hat-web.service
	systemctl daemon-reload

.PHONY: install
