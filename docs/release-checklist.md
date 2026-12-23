# Still to do

Releases are published already; these are what stands between them and something to recommend to others.

First audience: people comfortable opening the case.

- [ ] NAND read errors: traced to the 75 MHz read clock and fixed; still to be tested hot with the case closed
- [ ] processor speed limit and cooling settled
- [x] full backup and restore to stock, tested on a real machine
- [ ] install works with any machine's bad blocks
- [ ] no vendor code or artwork in any image we ship (boot package to be checked)
- [ ] source for every GPL part we ship as a binary
- [ ] no SSH keys or passwords built in; root SSH off
- [ ] install guide with photos of how to reach USB boot mode
- [ ] tried by someone other than us
- [ ] random numbers come from the hardware on every machine (no fixed seed in the build; still to be checked from a NAND boot)
- [x] SSH host keys are made on each machine, never built into the image
- [ ] licence notes for everything the install and update downloads carry (`THIRD-PARTY.txt` covers the PC programs only)
- [x] update tried on a real machine
- [ ] going back to the old system after a failed update, tried on a real machine
