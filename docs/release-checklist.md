# Before a first release

First audience: people comfortable opening the case.

- [ ] NAND read errors understood and fixed, tested hot with the case closed
- [ ] processor speed limit and cooling settled
- [ ] full backup and restore to stock, tested on a real machine
- [ ] install works with any machine's bad blocks
- [ ] no vendor code or artwork in any image we ship (boot package to be checked)
- [ ] source for every GPL part we ship as a binary
- [ ] no SSH keys or passwords built in; root SSH off
- [ ] install guide with photos of how to reach USB boot mode
- [ ] tried by someone other than us
- [ ] random numbers come from the hardware on every machine (no fixed seed in the build; still to be checked from a NAND boot)
- [ ] SSH host keys are made on each machine, never built into the image
