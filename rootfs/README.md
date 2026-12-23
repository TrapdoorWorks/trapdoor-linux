# Root file system

`files/` is laid over a Debian 13 root. The startup ramdisk (`boot/ramdisk`) mounts that root and changes nothing in it,
so every service is a file here.

Not here yet: the script that builds the Debian root, building the programs in `tools/`, the console font, a user with
sudo, and the SSH server's setup. SSH keys for root are read from `boot/authorized_keys` on a USB stick.
