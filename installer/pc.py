#!/usr/bin/env python3
"""The PC's part of an install.

  pc.py stick <system dir> <stick> [--key <public key>] [--bad <file>] [--erase]
      fill the folder "trapdoor" on a USB stick. The installer shows a menu on the machine's screen and erases nothing
      without a button held down to say so. With --erase it skips the menu and ERASES THE WHOLE NAND straight away.
  pc.py stick <system dir> <stick> --restore <image> [--bad <file>] [--erase]
      the same, to write a whole-chip image (4096 blocks of 2176-byte pages) back in place of installing.
  pc.py stick <system dir> <stick> --backup
      only save the machine's NAND to the stick, without the menu. An install does that by itself before it erases.
  pc.py boot <system dir> [--fel <sunxi-fel>]
      start the installer on a machine that is in FEL mode. Writes nothing itself.

<system dir> holds the files the CI build packs as "system". The installer finds bad blocks itself; --bad adds more.
"""
import argparse, hashlib, os, shutil, subprocess, sys, tempfile

FILES = 'boot0-nand.raw uboot-nand.raw boot.stream trapdoor-root.tar.gz'.split()

def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for part in iter(lambda: f.read(1 << 20), b''): h.update(part)
    return h.hexdigest()

def stick(a):
    out = os.path.join(a.stick, 'trapdoor')
    os.makedirs(out, exist_ok=True)
    # an ERASE left over from an earlier run must not survive a run without --erase
    for marker in ('ERASE', 'BACKUP'):
        if os.path.exists(os.path.join(out, marker)): os.remove(os.path.join(out, marker))
    if a.backup:
        if a.restore or a.erase: sys.exit('--backup goes on its own')
        open(os.path.join(out, 'BACKUP'), 'w').close()
        print('%s is ready. The installer will only back up the NAND to the stick (600 MB free needed).' % out)
        return
    stock = os.path.join(out, 'stock.raw')
    if a.restore:
        if os.path.getsize(a.restore) != 4096 * 64 * 2176: sys.exit('%s is not a whole-chip image of 2176-byte pages' % a.restore)
        todo = [(a.restore, stock)]
    else:
        if os.path.exists(stock): os.remove(stock)          # its presence is what makes the installer restore
        todo = [(os.path.join(a.system, n), os.path.join(out, n)) for n in FILES]
    sums = ''
    for src, dst in todo:
        n = os.path.basename(dst)
        shutil.copyfile(src, dst)
        h = sha256(src)
        if sha256(dst) != h: sys.exit('%s did not copy correctly' % n)
        sums += '%s  %s\n' % (h, n)
    with open(os.path.join(out, 'SHA256SUMS'), 'w', newline='\n') as f: f.write(sums)
    extra = os.path.join(out, 'bad-blocks.txt')
    if a.bad: shutil.copyfile(a.bad, extra)
    elif os.path.exists(extra): os.remove(extra)          # it may be another machine's
    if a.key and not a.restore:
        with open(a.key, 'rb') as f: key = f.read()
        if b'PRIVATE KEY' in key: sys.exit('%s is a private key: give the public one (.pub)' % a.key)
        with open(os.path.join(out, 'authorized_keys'), 'wb') as f: f.write(key.replace(b'\r\n', b'\n'))
    if a.erase: open(os.path.join(out, 'ERASE'), 'w').close()
    print('%s is ready. The installer will %s.' % (out, ('ERASE THE NAND AND RESTORE THE IMAGE' if a.restore else 'ERASE THE NAND AND INSTALL') if a.erase else 'show its menu and erase nothing unasked'))

def boot(a):
    paths = [os.path.join(a.system, n) for n in ('u-boot-fel.bin', 'Image', 'installer.cpio.xz', 'thea1200.dtb')]
    for p in paths:
        if not os.path.isfile(p): sys.exit('%s is missing' % p)
    uboot, image, ramdisk, dtb = paths
    env = ('#=uEnv\nstderr=serial,vidconsole\nstdin=serial\nstdout=serial,vidconsole\n'
           'bootcmd=mw.l 0x07022000 0x11717777; booti 0x44000000 0x4c000000:0x%x 0x4fa00000\n' % os.path.getsize(ramdisk))
    with tempfile.TemporaryDirectory() as t:
        uenv = os.path.join(t, 'uEnv.txt')
        with open(uenv, 'w', newline='\n') as f: f.write(env)
        subprocess.check_call([a.fel, '-v', '-p', 'uboot', uboot, 'write', '0x44000000', image, 'write', '0x4c000000', ramdisk,
                               'write', '0x4fa00000', dtb, 'write', '0x43100000', uenv])

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    s = p.add_subparsers(dest='command', required=True)
    c = s.add_parser('stick'); c.set_defaults(run=stick)
    c.add_argument('system'); c.add_argument('stick'); c.add_argument('--bad')
    c.add_argument('--key'); c.add_argument('--erase', action='store_true'); c.add_argument('--restore'); c.add_argument('--backup', action='store_true')
    c = s.add_parser('boot'); c.set_defaults(run=boot)
    c.add_argument('system'); c.add_argument('--fel', default='sunxi-fel')
    a = p.parse_args()
    a.run(a)

if __name__ == '__main__':
    main()
