#!/usr/bin/env python3
"""Pack the startup image: kernel, ramdisk and device tree, as `thea_nand load` (u-boot/new/cmd/thea_nand.c) reads it.

usage: pack.py <Image> <initramfs> <thea1200.dtb> <out boot.stream>

It only makes a file. Putting it on the NAND, with tags, error correction and bad blocks stepped around, is the writer's job.

Format, version 1: a 1024-byte header, then the items, each padded to 1024 bytes with 0xFF.
  header: "THEABOOT", u32 version=1, u32 items, u32 total length, u32 crc32 of everything after the header
  from byte 32, 32 bytes for each item: name[16], u32 offset, u32 length, u64 load address
"""
import struct, sys, zlib

CHUNK = 1024                    # bytes of the image in one NAND page
BLOCK = 64 * CHUNK              # and in one block
BLOCKS = 480 - 64               # the startup area is blocks 64..479; each machine loses its bad blocks from these
# the kernel has its command line compiled in; this one is for the boot loader, which expects the item
BOOTARGS = ('console=ttyS0,115200 console=tty1 earlycon=uart8250,mmio32,0x05000000 loglevel=7 printk.devkmsg=on '
            'printk.time=1 iomem=relaxed rdinit=/init')

def pack(items):
    """items: (name, data, load address)"""
    table, body, offset = [], b'', CHUNK
    for name, data, address in items:
        padded = data + b'\xff' * (-len(data) % CHUNK)
        table.append(struct.pack('<16sIIQ', name.encode(), offset, len(data), address))
        body += padded
        offset += len(padded)
    header = b'THEABOOT' + struct.pack('<IIII', 1, len(items), CHUNK + len(body), zlib.crc32(body))
    header = header.ljust(32, b'\0') + b''.join(table)
    return header.ljust(CHUNK, b'\0') + body

def main(image, initramfs, dtb, out):
    def read(path):
        with open(path, 'rb') as f:
            return f.read()
    stream = pack([('Image', read(image), 0x44000000), ('initramfs', read(initramfs), 0x4c000000),
                   ('dtb', read(dtb), 0x4fa00000), ('bootargs', BOOTARGS.encode() + b'\0', 0)])
    blocks = -(-len(stream) // BLOCK)
    size = '%d bytes in %d blocks; the area has %d' % (len(stream), blocks, BLOCKS)
    if blocks > BLOCKS:
        sys.exit('too big: ' + size)
    with open(out, 'wb') as f:
        f.write(stream)
    print('%s: %s, so it fits a machine with at most %d bad blocks there' % (out, size, BLOCKS - blocks))

if __name__ == '__main__':
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    main(*sys.argv[1:])
