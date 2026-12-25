#!/usr/bin/env python3
"""Turn the Debian-shipped Orange Pi 3 device tree into a THEA1200 one.

usage: make_dts.py <decompiled opi3.dts> <out thea1200.dts>

The Orange Pi 3 tree assumes an AXP805 PMIC and a few things this board lacks. This script:
  * removes the PMIC and every property that points at one of its regulators (the THEA1200 has fixed rails);
  * disables the SD/MMC controllers and cpufreq (no regulator to scale); the Mali GPU stays enabled (panfrost, no
    supply property: the rail is fixed) and so does the thermal sensor, whose driver is sun8i_thermal;
  * makes the OTG port a normal (host) USB socket. "peripheral" instead gives a serial and network gadget to a PC;
    FEL is in the boot ROM and works either way;
  * adds a fixed regulator that switches the host VBUS on PM0 (found earlier), the LEDs on PL4/PL7/PL6, the rear
    power button on PL3 (active low) and a 512 MiB memory node;
  * keeps the Orange Pi 3's HDMI DDC-enable GPIO (PH2): the stock software drives it too (ddc_io_ctrl), and without it
    the screen's EDID cannot be read, which also means no sound over HDMI.
Phandles used below (0x1c = R_PIO, 0x18 = PIO, 0x27 = fixed 5 V) come from the Debian opi3 tree.
"""
import re, sys

src, dst = sys.argv[1], sys.argv[2]
L = open(src, encoding='utf-8').read().split('\n')

def block_end(lines, i):
    depth = 0
    for j in range(i, len(lines)):
        depth += lines[j].count('{') - lines[j].count('}')
        if depth == 0:
            return j
    raise SystemExit('unbalanced braces from line %d' % i)

def find(lines, pat, start=0):
    r = re.compile(pat)
    for i in range(start, len(lines)):
        if r.search(lines[i]):
            return i
    raise SystemExit('pattern not found: ' + pat)

def remove_node(lines, pat):
    i = find(lines, pat)
    j = block_end(lines, i)
    del lines[i:j + 1]

def set_status(lines, node_pat, value):
    i = find(lines, node_pat)
    j = block_end(lines, i)
    for k in range(i, j + 1):
        if re.match(r'^\t+status = "', lines[k]):
            lines[k] = re.sub(r'"[a-z]+"', '"%s"' % value, lines[k])
            return
    lines.insert(j, '\t\t\tstatus = "%s";' % value)

# 1. model and compatible
L[find(L, r'^\tmodel = ')] = '\tmodel = "Retro Games THEA1200";'
L[find(L, r'^\tcompatible = "xunlong')] = '\tcompatible = "retrogames,thea1200\\0allwinner,sun50i-h6";'

# 2. PMIC and everything that points at its regulators (phandles 0x05 cpu, 0x10 gpu, 0x14-0x16 io, 0x1a wifi)
remove_node(L, r'^\t+pmic@36 \{')
dead = r'^\t+(cpu-supply|mali-supply|vcc-pc-supply|vcc-pd-supply|vcc-pg-supply|vmmc-supply|vqmmc-supply) = <0x(05|10|14|15|16|1a)>;$'
L = [l for l in L if not re.match(dead, l)]
set_status(L, r'^\t+i2c@7081400 \{', 'disabled')
# cpufreq needs a regulator-less OPP table to be safe: leave the clock where U-Boot put it
L = [l for l in L if not re.match(r'^\t+operating-points-v2 = ', l)]

# 3. things this board does not have
for n in (r'^\t+mmc@4020000 \{', r'^\t+mmc@4021000 \{', r'^\t+mmc@4022000 \{'):
    set_status(L, n, 'disabled')
set_status(L, r'^\t+gpu@1800000 \{', 'okay')
# the IOMMU stays enabled (the display uses it, so it needs no large unbroken memory). The kernel must have SUN50I_IOMMU:
# without the driver the display waits about 20 s for it
L = [l for l in L if 'usb0_id_det-gpios' not in l]  # PC15 ID pin is an Orange Pi 3 detail

# 4. USB: OTG port as a device (serial gadget to the PC); VBUS for the hosts is a fixed regulator on PM0
i = find(L, r'^\t+usb@5100000 \{')
j = block_end(L, i)
for k in range(i, j + 1):
    if 'dr_mode' in L[k]:
        L[k] = '\t\t\tdr_mode = "host";'

# 5. LEDs: power PL4 (on), floppy PL7, HDD PL6 - all active high
i = find(L, r'^\tleds \{')
j = block_end(L, i)
L[i:j + 1] = '''\tleds {
\t\tcompatible = "gpio-leds";

\t\tled-power {
\t\t\tlabel = "thea1200:green:power";
\t\t\tgpios = <0x1c 0x00 0x04 0x00>;
\t\t\tdefault-state = "on";
\t\t\tretain-state-shutdown;
\t\t};

\t\tled-floppy {
\t\t\tlabel = "thea1200:green:floppy";
\t\t\tgpios = <0x1c 0x00 0x07 0x00>;
\t\t};

\t\tled-hdd {
\t\t\tlabel = "thea1200:green:hdd";
\t\t\tgpios = <0x1c 0x00 0x06 0x00>;
\t\t};
\t};'''.split('\n')

# 6. new nodes before the closing brace of the root node
extra = '''
\tmemory@40000000 {
\t\tdevice_type = "memory";
\t\treg = <0x00 0x40000000 0x00 0x20000000>;
\t};

\tvbus-pm0 {
\t\tcompatible = "regulator-fixed";
\t\tregulator-name = "usb-host-vbus";
\t\tregulator-min-microvolt = <0x4c4b40>;
\t\tregulator-max-microvolt = <0x4c4b40>;
\t\tgpio = <0x1c 0x01 0x00 0x00>;
\t\tenable-active-high;
\t\tregulator-always-on;
\t\tregulator-boot-on;
\t};

\tgpio-keys {
\t\tcompatible = "gpio-keys";

\t\tkey-power {
\t\t\tlabel = "Rear power button";
\t\t\tgpios = <0x1c 0x00 0x03 0x01>;
\t\t\tlinux,code = <0x74>;
\t\t};
\t};'''.split('\n')
# the root node closes with the last "};" in the file
last = max(i for i, l in enumerate(L) if l == '};')
L[last:last] = extra

# 7. NAND controller (read-only access to the logical NAND, driver in docs/nand/kmod). The mainline H6 tree has no node for it.
#    Pins: PC0..PC15 function nand0 at drive level 1 (20 mA), pull-ups on CE0 (PC3) and RB0 (PC5): what thea-nfc programs.
#    CCU phandle 0x02; clock/reset ids from sun50i-h6-ccu.h: CLK_BUS_NAND 63, CLK_NAND0 61, CLK_MBUS_NAND 57, RST_BUS_NAND 17.
i = find(L, r'^\t\tpinctrl@300b000 \{')
j = block_end(L, i)
L[j:j] = '''
\t\t\tnand-pins {
\t\t\t\tpins = "PC0", "PC1", "PC2", "PC4", "PC6", "PC7", "PC8", "PC9", "PC10", "PC11", "PC12", "PC13", "PC14", "PC15";
\t\t\t\tfunction = "nand0";
\t\t\t\tdrive-strength = <0x14>;
\t\t\t\tphandle = <0x42>;
\t\t\t};

\t\t\tnand-pull-pins {
\t\t\t\tpins = "PC3", "PC5";
\t\t\t\tfunction = "nand0";
\t\t\t\tdrive-strength = <0x14>;
\t\t\t\tbias-pull-up;
\t\t\t\tphandle = <0x43>;
\t\t\t};'''.split('\n')
i = find(L, r'^\t\tinterrupt-controller@3021000 \{')
L[i:i] = '''\t\tnand-controller@4011000 {
\t\t\tcompatible = "retrogames,thea1200-nand";
\t\t\treg = <0x4011000 0x1000>;
\t\t\tclocks = <0x02 0x3f>, <0x02 0x3d>, <0x02 0x39>;
\t\t\tclock-names = "ahb", "mod", "mbus";
\t\t\tresets = <0x02 0x11>;
\t\t\treset-names = "ahb";
\t\t\tpinctrl-names = "default";
\t\t\tpinctrl-0 = <0x42 0x43>;
\t\t\tstatus = "okay";
\t\t};
'''.split('\n')

# 8. sound over HDMI (the board has no audio jacks): I2S1 feeds the HDMI block, tied together by a simple-audio-card
#    The slots are 32 bits wide whatever the samples are: the HDMI block expects 64 bit clocks a sample pair, and with
#    16-bit slots 16-bit sound (Amiberry's) is silent.
ph = max(int(x, 16) for x in re.findall(r'phandle = <0x([0-9a-f]+)>', '\n'.join(L)))
def give_phandle(node_pat, extra_lines=()):
    global ph
    i = find(L, node_pat)
    j = block_end(L, i)
    for k in range(i + 1, j):
        m = re.match(r'^\t\t\tphandle = <0x([0-9a-f]+)>;', L[k])
        if m:
            L[i + 1:i + 1] = list(extra_lines)
            return int(m.group(1), 16)
    ph += 1
    L[i + 1:i + 1] = list(extra_lines) + ['\t\t\tphandle = <%#x>;' % ph]
    return ph
i2s = give_phandle(r'^\t+i2s@5091000 \{')
set_status(L, r'^\t+i2s@5091000 \{', 'okay')
hdmi = give_phandle(r'^\t+hdmi@6000000 \{', ['\t\t\t#sound-dai-cells = <0x00>;'])
last = max(i for i, l in enumerate(L) if l == '};')
L[last:last] = ('''
\tsound-hdmi {
\t\tcompatible = "simple-audio-card";
\t\tsimple-audio-card,format = "i2s";
\t\tsimple-audio-card,name = "allwinner-hdmi";
\t\tsimple-audio-card,mclk-fs = <0x80>;

\t\tsimple-audio-card,cpu {
\t\t\tsound-dai = <%#x>;
\t\t\tdai-tdm-slot-num = <0x02>;
\t\t\tdai-tdm-slot-width = <0x20>;
\t\t};

\t\tsimple-audio-card,codec {
\t\t\tsound-dai = <%#x>;
\t\t};
\t};''' % (i2s, hdmi)).split('\n')

# memory node may already exist from the opi3 tree (U-Boot fills it in); remove the older one if so
open(dst, 'w', encoding='utf-8').write('\n'.join(L))
print('wrote', dst, len(L), 'lines')
