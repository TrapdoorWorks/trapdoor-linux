# Kernel

`build.sh` builds Linux 6.12.117, its modules, the NAND driver and the device tree.

    kernel/build.sh [work dir]      results in <work dir>/kernel/out

| Part | What it is |
|---|---|
| `config.sh` | the configuration, with the reason for each choice |
| `patches/` | mouse pointer layer, larger page blocks for a 1920x1080 console |
| `nand/` | the NAND driver |

Comments in the driver that point to `docs/nand/...` refer to research notes that are not in this repository.

## Not here yet

- udev hot-plug (needs `INOTIFY_USER`)
- tests for the NAND driver
- the NAND read errors seen under load are not explained yet
