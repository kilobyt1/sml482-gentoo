# Gentoo Linux (mipsel2 / musl / OpenRC) on SmartLabs SML-482 HD Base

Running modern **Gentoo Linux (`mipsel2`, `musl`, `OpenRC`)** with **Dropbear SSH**, **Xorg 21.1**, **JWM**, **xterm**, and **VNC** on a 2013 ISP IPTV set-top box (**SmartLabs SML-482 HD Base**, Broadcom `BCM7231` / `BMIPS4380`, 512 MB RAM) — booting safely from a USB flash drive without modifying internal SPI/NAND flash.

---

## Hardware Specs

- **SoC:** Broadcom BCM7231B2 (`BMIPS4380`, 2 threads @ 742 MHz, **MIPS32r1** little-endian + FPU)
- **RAM:** 512 MB DDR3 (~307 MB available to Linux with the `sml` kernel; ~10 MiB used at idle with OpenRC + musl + Dropbear)
- **Flash:** 8 MB SPI (`CFE v3.53`) + 256 MB NAND (left untouched)
- **Interfaces:** 100 Mbps Ethernet, 2× USB 2.0, HDMI / CVBS, UART (`CN200`)

### Why Gentoo `mipsel2_musl-openrc`?
1. **MIPS32r1 only:** `BMIPS4380` lacks `MIPS32r2` instructions, so modern Debian `mipsel` (9–12) crashes immediately with `SIGILL`. Gentoo still publishes fresh official `stage3-mipsel2_musl-openrc` tarballs compatible with `MIPS32r1`.
2. **Linux 3.3.8 kernel:** Broadcom's `BCM7231` has no ready mainline DTS (and mainline lacks `brcmfb` HDMI). Using `musl` + `OpenRC` (instead of `glibc` + `systemd`) avoids `FATAL: kernel too old` and `systemd` incompatibility.
3. **Dropbear SSH:** Modern OpenSSH's pre-auth `seccomp` sandbox crashes on kernel `3.3.8` (`Connection reset by peer`). Dropbear works cleanly without `seccomp`.

---

## 1. UART Pinout (`CN200`)

Use a **3.3V USB-UART adapter** (e.g., CP2102). **Do NOT connect `+3.3V` / `5V`** — power the box from its own 12V PSU.

Looking at the board with the **`UART`** / **`CN200`** silkscreen upright, pins go **right-to-left**:

```text
[ 4: GND ]  [ 3: +3.3V (NC) ]  [ 2: TX ]  [ 1: RX ]
```

| CN200 Pin | Board Signal | USB-UART Adapter |
| :---: | :--- | :--- |
| 1 | `RX` | → `TXD` |
| 2 | `TX` | → `RXD` |
| 3 | `+3.3V` | *Do not connect* |
| 4 | `GND` | → `GND` |

Serial settings: **`115200 8N1`**, flow control **`None`**.

---

## 2. USB Flash Drive Layout (MBR)

Broadcom CFE does **not** support GPT, and the `sml` kernel mounts root strictly from **`/dev/sda5`**:

1. Partition table: **`MBR` (`msdos`)**
2. Primary partition 1 (`sda1`): **64 MB `FAT16`**, label `BOOT` — contains the `sml` kernel from [sw3nlab/sml482hd](https://github.com/sw3nlab/sml482hd).
3. Extended partition (`sda2`) → Logical partition 5 (`sda5`): **8 GB `ext2`**, label `rootfs` — contains the Gentoo rootfs.

---

## 3. Installation

### Host prerequisites (Linux x86_64)
Install `qemu-user-static` (MIPS little-endian), `parted`, `dosfstools`, `e2fsprogs`, `curl`.

### Step A — Prepare Gentoo rootfs
1. Partition your USB drive as described above and place the `sml` kernel on `BOOT` (`sda1`).
2. Run:
   ```bash
   sudo bash scripts/prepare_gentoo.sh
   ```
   The script downloads the latest `stage3-mipsel2_musl-openrc`, extracts it onto `rootfs`, configures UART (`ttyS2` with unique ID `s2:` in `/etc/inittab`), disables `udev` in OpenRC (`devtmpfs` is built into the kernel), configures DHCP on `eth0`, and prompts you to set the `root` password.

### Step B — Install Dropbear SSH
```bash
sudo bash scripts/install_dropbear.sh
```
Compiles Dropbear inside a `qemu-mipsel-static` chroot, generates Ed25519/RSA host keys, disables OpenSSH, and adds `/etc/local.d/dropbear.start`.

### Step C — Boot from CFE (and optional autostart)
Power on the box and press `Enter`/`Space` in your serial terminal to stop at `CFE>`:

- **One-time test boot (touches nothing in flash):**
  ```text
  boot -z -elf usbdisk0:sml
  ```
- **Autostart from USB with automatic fallback to stock NAND firmware:**
  ```text
  setenv -p STARTUP "show_logo; cls; sleep 3000; boot -z -elf usbdisk0:sml || boot -z -elf nandflash0.kernel:"
  reboot
  ```

---

## 4. Optional: Xorg + JWM + VNC

### Quick install (prebuilt binary packages — no compilation!)
Download `sml482-gentoo-x11-binpkgs.tar.xz` from the [GitHub Releases](https://github.com/kilobyt1/sml482-gentoo/releases/latest) page and extract it on the box:
```sh
mkdir -p /var/cache/binpkgs /etc/portage/package.accept_keywords
tar xJf sml482-gentoo-x11-binpkgs.tar.xz -C /var/cache/binpkgs
echo "*/* **" > /etc/portage/package.accept_keywords/binpkgs
emerge --usepkgonly --binpkg-respect-use=n --with-bdeps=n \
  x11-base/xorg-server \
  x11-drivers/xf86-video-fbdev \
  x11-drivers/xf86-video-dummy \
  x11-drivers/xf86-input-evdev \
  x11-apps/xinit \
  x11-apps/xauth \
  x11-wm/jwm \
  x11-misc/x11vnc
```

### Or build from source on your PC
1. Build binary packages (`.gpkg.tar`) on your PC inside a local `qemu-mipsel-static` chroot:
   ```bash
   sudo bash scripts/build_x11_pkgs.sh
   ```
2. Transfer `binpkgs/` (and `profiles/` + `metadata/`) to the box and install with `emerge --usepkgonly`.
3. Copy configs from `configs/`:
   - `10-fbdev.conf` (for 720×576 @ 16bpp HDMI `/dev/fb0`) **or** `10-dummy.conf` (for 1024×768 @ 24bpp headless VNC) → `/etc/X11/xorg.conf.d/`
   - `jwmrc` → `/root/.jwmrc`
   - `Xresources` → `/root/.Xresources`
   - `x11.start` → `/etc/local.d/x11.start` (`chmod +x`)
4. Connect via VNC:
   ```bash
   vncviewer <BOX_IP>:5900
   ```

---

## 5. Bonus: IR Remote Control without a Kernel Driver (`BCM7231 KBD1`)

The `sml` kernel has no Broadcom hardware IR driver, but CFE leaves the on-chip `KBD1` IR receiver (`0x104088c0`) powered on and configured. You can read 32-bit NEC remote codes directly via `/dev/mem` and inject them as X11 keystrokes:

```sh
# 1. Discover your remote's button codes:
gcc -O2 tools/ir_watch.c -o /usr/local/bin/ir_watch
/usr/local/bin/ir_watch

# 2. Edit MAP[] in tools/ir2x11.c if needed, compile and run:
gcc -O2 tools/ir2x11.c -o /usr/local/bin/ir2x11 -lX11 -lXtst
DISPLAY=:0 /usr/local/bin/ir2x11 &
```

---

## Notes & Credits

- Precompiled `sml` kernel (`3.3.8-3.3`) from [sw3nlab/sml482hd](https://github.com/sw3nlab/sml482hd).
- Remember to run `poweroff` (or `sync`) before unplugging power so `ext2` stays clean.
- Because the board has no RTC battery, sync the clock (`date -u -s ...`) before using HTTPS (`curl`/`emerge`).
