# bigger console font; retried because the console cannot take one while the boot splash still has the screen
for i in $(busybox seq 1 30); do
	/usr/local/bin/bigfont /usr/local/share/consolefonts/ter16x32.psf 2>/dev/null && exit 0
	sleep 1
done
