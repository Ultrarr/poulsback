#!/bin/sh
# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
#
# Run on the Vaio from the poulsback stick's XFCE desktop: sudo sh setup.sh
# Changes only the stick: XFCE becomes the default menu entry, a Windows entry is added,
# "sudo win-once" starts Windows one time and the boot after that returns to Linux, and
# vaio-job runs jobs in Windows (README.md).
set -eu
[ "$(id -u)" = 0 ] || { echo "Run: sudo sh setup.sh"; exit 1; }
[ "$(cat /run/pblive/mode 2>/dev/null)" = persistent ] ||
	{ echo "The stick runs without saving changes, stopping."; exit 1; }
uuid=0430-6BA0
m=$(mktemp -d)
mount "/dev/disk/by-uuid/$uuid" "$m"
trap 'umount "$m"; rmdir "$m"' EXIT
cfg=$m/boot/grub/grub.cfg
[ -e "$cfg.orig" ] || cp "$cfg" "$cfg.orig"
# GRUB expands these variables, not the shell.
# shellcheck disable=SC2016
sed -e 's/^set default=0$/set default=2/' \
	-e '/^search .*--set=root$/a\
set next_entry=\
if [ -s /boot/grub/grubenv ]; then load_env -f /boot/grub/grubenv next_entry; fi\
if [ -n "$next_entry" ]; then\
	set default="$next_entry"\
	set next_entry=\
	save_env -f /boot/grub/grubenv next_entry\
fi' "$cfg.orig" >"$cfg.new"
cat >>"$cfg.new" <<'G'
menuentry "Windows (internal disk)" --id windows {
	# Booted from the stick, the internal disk is the second one. Swapped, it has the number it
	# had when Windows was installed; some boot code looks at the first disk only.
	set root=(hd1)
	drivemap -s (hd0) (hd1)
	chainloader +1
}
G
mv "$cfg.new" "$cfg"
cat >/usr/local/sbin/win-once <<'W'
#!/bin/sh
# Start Windows once: GRUB reads next_entry, clears it and boots the entry.
set -eu
[ "$(id -u)" = 0 ] || { echo "Run: sudo win-once"; exit 1; }
m=$(mktemp -d)
mount /dev/disk/by-uuid/0430-6BA0 "$m"
# a GRUB environment block is exactly 1024 bytes, padded with '#'
{ printf '# GRUB Environment Block\nnext_entry=windows\n'; head -c 1024 /dev/zero | tr '\0' '#'; } |
	head -c 1024 >"$m/boot/grub/grubenv"
umount "$m"
rmdir "$m"
[ "${1:-}" = --no-reboot ] || systemctl reboot
W
chmod 755 /usr/local/sbin/win-once
install -m 755 "$(dirname "$0")/vaio-job" /usr/local/sbin/vaio-job
cat >/etc/systemd/system/vaio-job.service <<'U'
[Unit]
Description=Windows job: collect the result or the crash
After=local-fs.target systemd-udev-settle.service
Wants=systemd-udev-settle.service
[Service]
Type=oneshot
ExecStart=/usr/local/sbin/vaio-job boot
[Install]
WantedBy=multi-user.target
U
systemctl daemon-reload
systemctl enable vaio-job.service
sync
echo "Done. Linux is the default. Windows once: sudo win-once"
