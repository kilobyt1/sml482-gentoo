#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WORK_DIR="$(dirname "$SCRIPT_DIR")"
DROPBEAR_VER="2024.86"
DROPBEAR_URL="https://matt.ucc.asn.au/dropbear/releases/dropbear-${DROPBEAR_VER}.tar.bz2"
TARBALL="${WORK_DIR}/dropbear-${DROPBEAR_VER}.tar.bz2"
MNT_ROOT="/mnt/sml_dropbear"

if [[ $EUID -ne 0 ]]; then
  echo "Run as root: sudo bash $0"
  exit 1
fi

ROOT_PART=$(blkid -L rootfs 2>/dev/null || true)
if [[ -z "$ROOT_PART" || ! -b "$ROOT_PART" ]]; then
  echo "Partition with label 'rootfs' not found."
  exit 1
fi

cleanup() {
  sync || true
  umount "$MNT_ROOT/dev" 2>/dev/null || true
  umount "$MNT_ROOT/proc" 2>/dev/null || true
  umount "$MNT_ROOT/sys" 2>/dev/null || true
  umount "$MNT_ROOT" 2>/dev/null || true
}
trap cleanup EXIT

if [[ ! -f "$TARBALL" ]]; then
  echo "[1/4] Downloading Dropbear ${DROPBEAR_VER}..."
  curl -fL "$DROPBEAR_URL" -o "${TARBALL}.part"
  mv "${TARBALL}.part" "$TARBALL"
fi

echo "[2/4] Mounting $ROOT_PART and building Dropbear in chroot..."
umount "$ROOT_PART" 2>/dev/null || true
mkdir -p "$MNT_ROOT"
mount "$ROOT_PART" "$MNT_ROOT"
mount -t proc proc "$MNT_ROOT/proc"
mount -t sysfs sysfs "$MNT_ROOT/sys"
mount --bind /dev "$MNT_ROOT/dev"

cp /usr/bin/qemu-mipsel-static "$MNT_ROOT/usr/bin/"
rm -rf "$MNT_ROOT/tmp/dropbear_build"
mkdir -p "$MNT_ROOT/tmp/dropbear_build"
tar xjf "$TARBALL" -C "$MNT_ROOT/tmp/dropbear_build" --strip-components=1

chroot "$MNT_ROOT" /bin/bash -e -c '
  cd /tmp/dropbear_build
  ./configure --prefix=/usr/local --disable-zlib --disable-lastlog
  make -j"$(nproc)" PROGRAMS="dropbear dbclient dropbearkey scp"
  make install PROGRAMS="dropbear dbclient dropbearkey scp"
  mkdir -p /etc/dropbear
  /usr/local/bin/dropbearkey -t ed25519 -f /etc/dropbear/dropbear_ed25519_host_key
  /usr/local/bin/dropbearkey -t rsa -s 2048 -f /etc/dropbear/dropbear_rsa_host_key
'
rm -rf "$MNT_ROOT/tmp/dropbear_build"

echo "[3/4] Replacing OpenSSH with Dropbear in OpenRC..."
rm -f "$MNT_ROOT/etc/runlevels/default/sshd"
mkdir -p "$MNT_ROOT/etc/local.d"
cat > "$MNT_ROOT/etc/local.d/dropbear.start" << 'EOF'
#!/bin/sh
/usr/local/sbin/dropbear -R -p 22
EOF
chmod +x "$MNT_ROOT/etc/local.d/dropbear.start"

echo "[4/4] Syncing and unmounting..."
sync
umount "$MNT_ROOT/dev"
umount "$MNT_ROOT/proc"
umount "$MNT_ROOT/sys"
umount "$MNT_ROOT"
sync

echo "Done! Dropbear SSH is configured on port 22."
