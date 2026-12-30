# Still to do

Releases are published already; these are what stands between them and something to recommend to others.

First audience: people comfortable opening the case.

- [ ] NAND read errors: traced to the 75 MHz read clock and fixed; still to be tested hot with the case closed
- [x] processor speed limit and cooling settled: 1.8 GHz, as the stock 1.0.5 firmware ran, stepping down when hot (soak tests were with the case open)
- [x] full backup and restore to stock, tested on a real machine
- [ ] install works with any machine's bad blocks:
  - [x] thousands of random patterns on a PC (`installer/test.sh`)
  - [ ] on a real machine, with good blocks treated as bad where it matters (boot0, U-Boot, the start of each area)
- [x] no vendor code in any image we ship: boot0, U-Boot and BL31 are built from source, and the SCP is an empty stand-in
- [ ] no other people's artwork or names in any image we ship (the pictures show a Commodore badge and A1200 lettering)
- [ ] source for every GPL part we ship as a binary
- [x] no SSH keys or passwords built in
- [x] root SSH off: the server refuses root, and takes only keys the owner supplies
- [ ] install guide with photos of how to reach USB boot mode
- [ ] tried by someone other than us
- [x] random numbers come from the hardware on every machine: no fixed seed in the build, and the SoC's generator is in use on a system started from the NAND
- [x] SSH host keys are made on each machine, never built into the image
- [ ] licence notes for everything the install and update downloads carry (`THIRD-PARTY.txt` covers the PC programs only)
- [x] update tried on a real machine
- [ ] going back to the old system after a failed update, tried on a real machine
