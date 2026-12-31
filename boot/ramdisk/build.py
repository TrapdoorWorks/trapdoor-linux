#!/usr/bin/env python3
"""Pack the startup ramdisk.   usage: build.py <modules root> <static arm64 busybox> <thea_nand_blk.ko> <out initramfs.cpio.xz>

With "--installer <init> <thea-install> <thea-menu>" added, pack the installer's ramdisk in place of it.
With "--app <init> <leave>" added, pack the one of the trapdoor app (app/). It has no NAND driver: give - for that file.

<modules root> is what "make modules_install" wrote (kernel/build.sh leaves it in out/modroot). Only the modules in WANT and
what they depend on go in. Needs depmod.
"""
import lzma, os, shutil, stat, subprocess, sys, tempfile, time

WANT = """leds-gpio display-connector sun8i_tcon_top sun8i-mixer sun4i-tcon sun8i-drm-hdmi sun4i-drm
phy-sun4i-usb phy-sun50i-usb3 sunxi musb_hdrc xhci-plat-hcd dwc3 ehci-platform ohci-platform usb-storage uas sd_mod usbhid hid-generic
thea_nand_blk ubi ubifs lzo lzo-rle vfat nls_cp437 nls_ascii nls_utf8 squashfs""".split()
NOT_IN_APP = 'thea_nand_blk ubi ubifs lzo lzo-rle'.split()

def name(p): return os.path.basename(p)[:-3].replace('-', '_')

def main(modroot, busybox, nandko, out, init_file=None, tool=None, menu=None, leave=None):
    rel, = os.listdir(os.path.join(modroot, 'lib/modules'))
    src = os.path.join(modroot, 'lib/modules', rel)
    with tempfile.TemporaryDirectory() as t:
        full = os.path.join(t, 'full'); dst = os.path.join(full, 'lib/modules', rel)
        shutil.copytree(src, dst, symlinks=True, ignore=shutil.ignore_patterns('build', 'source'))
        os.makedirs(dst + '/extra', exist_ok=True)
        if not leave: shutil.copy(nandko, dst + '/extra/thea_nand_blk.ko')
        subprocess.check_call(['depmod', '-b', full, rel])
        deps = {}
        for line in open(dst + '/modules.dep'):
            k, v = line.split(':'); deps[name(k)] = (k, [name(d) for d in v.split()])
        need = []
        def add(m):
            if m in deps and m not in need:
                need.append(m)
                for d in deps[m][1]: add(d)
        want = [m for m in WANT if m not in NOT_IN_APP] + ['exfat', 'overlay'] if leave else WANT
        for m in want + (['exfat', 'nvmem_sunxi_sid', 'evdev'] if tool else []):
            add(m.replace('-', '_'))       # not in modules.dep: built into the kernel, or not built
        if not leave and 'thea_nand_blk' not in need: sys.exit('thea_nand_blk is missing')
        root = os.path.join(t, 'rd')
        for d in 'bin dev etc mnt newroot proc rw sbin sys tmp lib/modules'.split(): os.makedirs(os.path.join(root, d), exist_ok=True)
        md = os.path.join(root, 'lib/modules', rel)
        for m in need:
            os.makedirs(os.path.dirname(os.path.join(md, deps[m][0])), exist_ok=True)
            shutil.copy(os.path.join(dst, deps[m][0]), os.path.join(md, deps[m][0]))
        for f in ('modules.order', 'modules.builtin', 'modules.builtin.modinfo'):
            if os.path.exists(os.path.join(dst, f)): shutil.copy(os.path.join(dst, f), md)
        subprocess.check_call(['depmod', '-b', root, rel])
        shutil.copy(busybox, root + '/bin/busybox'); os.chmod(root + '/bin/busybox', 0o755)
        if leave: shutil.copy(leave, root + '/leave')
        for src_path, name_in in ((tool, 'thea-install'), (menu, 'thea-menu')):
            if src_path: shutil.copy(src_path, root + '/bin/' + name_in); os.chmod(root + '/bin/' + name_in, 0o755)
        if menu:    # the picture behind the menu, kept beside the menu's source
            packed = os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../installer/scene.raw.xz')
            open(root + '/scene.raw', 'wb').write(lzma.decompress(open(packed, 'rb').read()))
        if menu:    # what the menu and the logs call this build
            here = os.path.dirname(os.path.abspath(__file__))
            v = open(os.path.join(here, '../../VERSION')).read().strip()
            if os.environ.get('GITHUB_SHA'): v += '+' + os.environ['GITHUB_SHA'][:7]
            open(root + '/version', 'w').write(v + '\n')
        init = open(init_file or os.path.join(os.path.dirname(os.path.abspath(__file__)), 'init'), 'rb').read()
        open(root + '/init', 'wb').write(init.replace(b'@@BUILT@@', b'%d' % time.time())); os.chmod(root + '/init', 0o755)
        raw = cpio(root)
    open(out, 'wb').write(lzma.compress(raw, format=lzma.FORMAT_XZ, check=lzma.CHECK_CRC32,
                          filters=[{'id': lzma.FILTER_LZMA2, 'preset': 9 | lzma.PRESET_EXTREME, 'dict_size': 8 << 20}]))
    print('%s: %d modules, %d bytes (%d unpacked)' % (out, len(need), os.path.getsize(out), len(raw)))

def cpio(root):
    out = bytearray(); ino = [0]
    def ent(n, mode, data=b'', rdev=(0, 0)):
        ino[0] += 1; nb = n.encode() + b'\0'
        out.extend(b'070701' + b''.join(b'%08X' % v for v in (ino[0], mode, 0, 0, 1, 0, len(data), 0, 0, rdev[0], rdev[1], len(nb), 0)))
        out.extend(nb); out.extend(b'\0' * (-(110 + len(nb)) % 4)); out.extend(data); out.extend(b'\0' * (-len(data) % 4))
    for d, dirs, files in os.walk(root):
        dirs.sort()
        for n in dirs: ent(os.path.relpath(os.path.join(d, n), root), stat.S_IFDIR | 0o755)
        for n in sorted(files):
            p = os.path.join(d, n)
            ent(os.path.relpath(p, root), stat.S_IFREG | (0o755 if os.access(p, os.X_OK) else 0o644), open(p, 'rb').read())
    # the two device nodes needed before devtmpfs is mounted (no root rights needed to write them into the archive)
    ent('dev/console', stat.S_IFCHR | 0o600, rdev=(5, 1)); ent('dev/null', stat.S_IFCHR | 0o666, rdev=(1, 3))
    ent('TRAILER!!!', 0)
    return bytes(out)

if __name__ == '__main__':
    a = sys.argv[1:]
    if len(a) == 8 and a[4] == '--installer': main(*a[:4], *a[5:])
    elif len(a) == 7 and a[4] == '--app': main(*a[:4], a[5], leave=a[6])
    elif len(a) == 4: main(*a)
    else: sys.exit(__doc__)
