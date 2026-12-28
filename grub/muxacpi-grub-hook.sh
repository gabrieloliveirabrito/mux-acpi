#!/bin/sh
# MUXACPI GRUB hook - regenerated on every grub-mkconfig.
#
# This script is installed in /etc/grub.d/ so GRUB Customizer updates (which
# regenerate grub.cfg and its proxied scripts) do not wipe the manual MUX
# mode-switching entries. It emits dedicated menu entries that apply the
# firmware GPU mode when selected (press Enter). Fail-open: if the module is
# missing, it emits nothing and boot continues normally.

MUX_MODULE=""
for p in /boot/grub/x86_64-efi/muxacpi.mod /usr/lib/grub/x86_64-efi/muxacpi.mod; do
  if [ -f "$p" ]; then MUX_MODULE="$p"; break; fi
done

# Fail-open: module not installed -> no output.
[ -n "$MUX_MODULE" ] || exit 0

cat <<'EOF'
menuentry "Modo Híbrido" --class muxacpi --class os {
	set mux_mode=MsHybrid
	if insmod muxacpi; then
	  muxacpi --apply --reboot
	fi
}
menuentry "GPU Dedicada" --class muxacpi --class os {
	set mux_mode=dGPU
	if insmod muxacpi; then
	  muxacpi --apply --reboot
	fi
}
menuentry "GPU Integrada" --class muxacpi --class os {
	set mux_mode=iGPU
	if insmod muxacpi; then
	  muxacpi --apply --reboot
	fi
}
EOF
