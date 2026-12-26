#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WORK_DIR="$(dirname "$SCRIPT_DIR")"
STAGE3_BASE="https://distfiles.gentoo.org/releases/mips/autobuilds/current-stage3-mipsel2_musl-openrc"
MNT_ROOT="/mnt/sml_gentoo"

if [[ $EUID -ne 0 ]]; then
  echo "Run as root: sudo bash $0"
  exit 1
fi

ROOT_PART=$(blkid -L rootfs 2>/dev/null || true)
if [[ -z "$ROOT_PART" || ! -b "$ROOT_PART" ]]; then
  echo "Partition with label 'rootfs' not found. Partition the USB drive (MBR: sda1 FAT16 BOOT + sda5 EXT2 rootfs) first."
  exit 1
fi

echo "Found rootfs partition: $ROOT_PART"
lsblk -o NAME,SIZE,FSTYPE,LABEL,MOUNTPOINT "$ROOT_PART"
echo
read -r -p "Format $ROOT_PART (ext2) and install Gentoo (mipsel2_musl-openrc)? Type YES: " CONFIRM
[[ "$CONFIRM" == "YES" ]] || { echo "Aborted."; exit 1; }

cleanup() {
  sync || true
  umount "$MNT_ROOT" 2>/dev/null || true
}
trap cleanup EXIT

STAGE3_NAME=$(curl -fsSL "${STAGE3_BASE}/latest-stage3-mipsel2_musl-openrc.txt" | awk '/^stage3-.*\.tar\.xz/{print $1; exit}')
STAGE3_FILE="${WORK_DIR}/${STAGE3_NAME}"

if [[ ! -f "$STAGE3_FILE" ]]; then
  echo "[1/5] Downloading $STAGE3_NAME..."
  curl -fL --progress-bar "${STAGE3_BASE}/${STAGE3_NAME}" -o "${STAGE3_FILE}.part"
  mv "${STAGE3_FILE}.part" "$STAGE3_FILE"
else
  echo "[1/5] Using cached $STAGE3_FILE"
fi

echo "[2/5] Formatting $ROOT_PART (ext2) and mounting..."
umount "$ROOT_PART" 2>/dev/null || true
mkfs.ext2 -F -L rootfs "$ROOT_PART"
mkdir -p "$MNT_ROOT"
mount "$ROOT_PART" "$MNT_ROOT"

echo "[3/5] Extracting Gentoo stage3..."
tar xpf "$STAGE3_FILE" -C "$MNT_ROOT" --xattrs-include='*.*' --numeric-owner

echo "[4/5] Configuring UART (ttyS2), fstab, OpenRC, and networking..."
sed -i 's|^s0:.*ttyS0.*|#&|' "$MNT_ROOT/etc/inittab"
grep -q 'ttyS2' "$MNT_ROOT/etc/inittab" || echo 's2:12345:respawn:/sbin/agetty -L 115200 ttyS2 vt100' >> "$MNT_ROOT/etc/inittab"
touch "$MNT_ROOT/etc/securetty"
grep -qxF 'ttyS2' "$MNT_ROOT/etc/securetty" || echo 'ttyS2' >> "$MNT_ROOT/etc/securetty"

echo 'hostname="sml482"' > "$MNT_ROOT/etc/conf.d/hostname"
echo '127.0.0.1 localhost sml482' > "$MNT_ROOT/etc/hosts"

cat > "$MNT_ROOT/etc/fstab" << 'EOF'
/dev/sda5  /         ext2      defaults,noatime  0  1
proc       /proc     proc      defaults          0  0
sysfs      /sys      sysfs     defaults          0  0
devtmpfs   /dev      devtmpfs  defaults          0  0
devpts     /dev/pts  devpts    gid=5,mode=620    0  0
EOF

# Disable udev (kernel 3.3.8 uses devtmpfs)
rm -f "$MNT_ROOT/etc/runlevels/sysinit/udev" \
      "$MNT_ROOT/etc/runlevels/sysinit/udev-trigger" \
      "$MNT_ROOT/etc/runlevels/sysinit/udev-settle" 2>/dev/null || true

# Persistent fallback DNS for dhcpcd
cat > "$MNT_ROOT/etc/resolv.conf.tail" << 'EOF'
nameserver 1.1.1.1
nameserver 8.8.8.8
EOF

# DHCP on eth0
if [[ -f "$MNT_ROOT/etc/init.d/net.lo" ]]; then
  ln -sf net.lo "$MNT_ROOT/etc/init.d/net.eth0"
  echo 'config_eth0="dhcp"' > "$MNT_ROOT/etc/conf.d/net"
  ln -sf /etc/init.d/net.eth0 "$MNT_ROOT/etc/runlevels/default/net.eth0"
fi

cp /usr/bin/qemu-mipsel-static "$MNT_ROOT/usr/bin/"

echo "[5/5] Set root password for Gentoo:"
chroot "$MNT_ROOT" /usr/bin/passwd root

echo "Flushing buffers (sync + umount) — do NOT unplug the USB drive yet..."
sync
umount "$MNT_ROOT"
sync

echo "Done! Safe to unplug the USB drive."
