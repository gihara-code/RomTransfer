#!/bin/sh
# ROM Transfer - launcher para EmulationStation (Ports) do ROCKNIX.
# Instalar em /storage/roms/ports/RomTransfer.sh com a pasta /storage/roms/ports/RomTransfer/ ao lado.
DIR="$(cd "$(dirname "$0")" && pwd)/RomTransfer"
cd "$DIR" || exit 1
chmod +x ./romtransfer 2>/dev/null

# Sessao grafica: nao forcamos SDL_VIDEODRIVER. Sob sway o SDL usa Wayland; sem compositor, KMSDRM.
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/var/run/0-runtime-dir}"
if [ -z "$WAYLAND_DISPLAY" ] && [ -S "$XDG_RUNTIME_DIR/wayland-1" ]; then
  export WAYLAND_DISPLAY=wayland-1
fi
# Mapeamento de controles do sistema, se existir (caminho nao verificado: so usado se presente).
if [ -z "$SDL_GAMECONTROLLERCONFIG_FILE" ] && [ -f /storage/.config/SDL-GameControllerDB/gamecontrollerdb.txt ]; then
  export SDL_GAMECONTROLLERCONFIG_FILE=/storage/.config/SDL-GameControllerDB/gamecontrollerdb.txt
fi

# Log com rotacao simples (512 KiB).
if [ -f log.txt ] && [ "$(wc -c < log.txt)" -gt 524288 ]; then mv -f log.txt log.old; fi
echo "=== $(date) ===" >> log.txt
./romtransfer >> log.txt 2>&1
rc=$?
echo "saida: $rc" >> log.txt
exit $rc
