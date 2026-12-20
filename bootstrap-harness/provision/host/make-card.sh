#!/bin/sh
# make-card.sh [-m] DEV   -  DESTROYS everything on DEV.
# p1: 128 MiB FAT (9FAT); p2: type 0x39.
# default: p2 takes the rest of the card (system install)
# -m:      p2 is 3.4 GiB (minimal development card)
set -eu
p2size=
if [ "${1:-}" = -m ]; then p2size="size=7061504, "; shift; fi
dev=${1:?usage: make-card.sh [-m] /dev/sdX}
here=$(cd "$(dirname "$0")" && pwd)
uboot=$here/../../u-boot-bin/u-boot-sunxi-with-spl.bin
name=$(basename "$dev")
[ -b "$dev" ] || { echo "$dev is not a block device" >&2; exit 1; }
[ "$(cat /sys/block/$name/removable 2>/dev/null)" = 1 ] || [ "${FORCE:-}" = 1 ] ||
	{ echo "$dev is not removable (FORCE=1 to override)" >&2; exit 1; }
if grep -q "^$dev" /proc/mounts; then
	echo "$dev is mounted:" >&2
	grep "^$dev" /proc/mounts >&2
	echo "unmount first, e.g.: sudo umount $(grep "^$dev" /proc/mounts | awk '{print $1}' | tr '\n' ' ')" >&2
	exit 1
fi
[ -f "$uboot" ] || { echo "missing $uboot" >&2; exit 1; }
[ "$(sudo blockdev --getsz "$dev")" -ge 7340032 ] || { echo "card smaller than 3.5 GiB" >&2; exit 1; }
lsblk -o NAME,SIZE,MODEL,TRAN "$dev"
printf 'Type %s again to ERASE it: ' "$dev"; read -r again
[ "$again" = "$dev" ] || { echo aborted >&2; exit 1; }
sudo dd if=/dev/zero of="$dev" bs=1M count=16 conv=fsync
cat "$uboot" | sudo dd of="$dev" bs=1024 seek=8 iflag=fullblock conv=fsync
sudo sfdisk "$dev" <<EOF
label: dos
start=16384, size=262144, type=c
start=278528, ${p2size}type=39
EOF
case $dev in *[0-9]) p=p ;; *) p= ;; esac
sudo mkfs.vfat -F 32 -n 9FAT "${dev}${p}1"
sudo sfdisk -d "$dev"
