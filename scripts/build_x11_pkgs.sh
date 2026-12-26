#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WORK_DIR="$(dirname "$SCRIPT_DIR")"
STAGE3_BASE="https://distfiles.gentoo.org/releases/mips/autobuilds/current-stage3-mipsel2_musl-openrc"
CHROOT="${WORK_DIR}/chroot_build"
OUT_PKGS="${WORK_DIR}/binpkgs"

if [[ $EUID -ne 0 ]]; then
  echo "Run as root: sudo bash $0"
  exit 1
fi

cleanup() {
  umount "$CHROOT/dev/pts" 2>/dev/null || true
  umount "$CHROOT/dev" 2>/dev/null || true
  umount "$CHROOT/proc" 2>/dev/null || true
  umount "$CHROOT/sys" 2>/dev/null || true
}
trap cleanup EXIT

if [[ ! -d "$CHROOT/etc" ]]; then
  STAGE3_NAME=$(curl -fsSL "${STAGE3_BASE}/latest-stage3-mipsel2_musl-openrc.txt" | awk '/^stage3-.*\.tar\.xz/{print $1; exit}')
  STAGE3_FILE="${WORK_DIR}/${STAGE3_NAME}"
  if [[ ! -f "$STAGE3_FILE" ]]; then
    curl -fL --progress-bar "${STAGE3_BASE}/${STAGE3_NAME}" -o "${STAGE3_FILE}.part"
    mv "${STAGE3_FILE}.part" "$STAGE3_FILE"
  fi
  mkdir -p "$CHROOT"
  tar xpf "$STAGE3_FILE" -C "$CHROOT" --xattrs-include='*.*' --numeric-owner
fi

cp -L /etc/resolv.conf "$CHROOT/etc/resolv.conf"
cp /usr/bin/qemu-mipsel-static "$CHROOT/usr/bin/"

mkdir -p "$CHROOT/etc/portage"
cat > "$CHROOT/etc/portage/make.conf" << EOF
COMMON_FLAGS="-O2 -pipe"
CFLAGS="\${COMMON_FLAGS}"
CXXFLAGS="\${COMMON_FLAGS}"
MAKEOPTS="-j$(nproc)"
FEATURES="buildpkg -sandbox -usersandbox -pid-sandbox -network-sandbox -ipc-sandbox -mount-sandbox"
ACCEPT_KEYWORDS="mips ~mips"
ACCEPT_LICENSE="*"
VIDEO_CARDS="fbdev dummy"
INPUT_DEVICES="evdev"
USE="-udev -elogind -systemd -dbus -glamor -dri -dri3 -opengl -vulkan -wayland -policykit -consolekit -suid -svg -tk -python -doc -gtk -cairo -avahi -zeroconf -cups -pango -truetype -jpeg -png -webp -tiff -xpm -introspection -nls -test -examples minimal xorg fbdev"
EOF

mount -t proc proc "$CHROOT/proc"
mount -t sysfs sysfs "$CHROOT/sys"
mount --bind /dev "$CHROOT/dev"
mount --bind /dev/pts "$CHROOT/dev/pts"

if [[ ! -d "$CHROOT/var/db/repos/gentoo/profiles" ]]; then
  chroot "$CHROOT" /bin/bash -e -c "emerge-webrsync"
fi

chroot "$CHROOT" /bin/bash -e -c '
  export EMERGE_DEFAULT_OPTS="--buildpkg --usepkg --noreplace --keep-going=y --autounmask=y --autounmask-write=y --autounmask-continue=y --with-bdeps=n"
  emerge -v \
    x11-base/xorg-server \
    x11-drivers/xf86-video-fbdev \
    x11-drivers/xf86-video-dummy \
    x11-drivers/xf86-input-evdev \
    x11-apps/xinit \
    x11-apps/xauth \
    x11-wm/jwm \
    x11-misc/x11vnc
' || true

mkdir -p "$OUT_PKGS"
cp -a "$CHROOT/var/cache/binpkgs/"* "$OUT_PKGS/"
echo "Binary packages exported to $OUT_PKGS"
