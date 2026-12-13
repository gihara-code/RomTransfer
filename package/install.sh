#!/bin/sh
# Instala o ROM Transfer num ROCKNIX via SSH/SCP.   Uso: ./install.sh <ip-do-aparelho> [usuario=root]
# Copia SOMENTE para /storage/roms/ports (nao toca em sistema/boot). Nao apaga nada.
set -e
IP="$1"; USER="${2:-root}"
[ -n "$IP" ] || { echo "uso: $0 <ip> [usuario]"; exit 1; }
HERE="$(cd "$(dirname "$0")" && pwd)"
DEST=/storage/roms/ports
for f in ports/RomTransfer.sh ports/RomTransfer/romtransfer; do
  [ -f "$HERE/$f" ] || { echo "arquivo ausente: $f"; exit 1; }
done
echo "Instalando em $USER@$IP:$DEST ..."
ssh "$USER@$IP" "mkdir -p $DEST/RomTransfer"
scp "$HERE/ports/RomTransfer/romtransfer" "$USER@$IP:$DEST/RomTransfer/romtransfer.new"
scp "$HERE/ports/RomTransfer.sh" "$USER@$IP:$DEST/RomTransfer.sh.new"
LOCAL_SUM=$(sha256sum "$HERE/ports/RomTransfer/romtransfer" | cut -d' ' -f1)
ssh "$USER@$IP" "set -e; cd $DEST; \
  [ \"\$(sha256sum RomTransfer/romtransfer.new | cut -d' ' -f1)\" = '$LOCAL_SUM' ] || { echo 'SHA256 nao confere; abortado'; rm -f RomTransfer/romtransfer.new RomTransfer.sh.new; exit 1; }; \
  chmod +x RomTransfer/romtransfer.new RomTransfer.sh.new; \
  mv -f RomTransfer/romtransfer.new RomTransfer/romtransfer; mv -f RomTransfer.sh.new RomTransfer.sh; \
  ls -l RomTransfer.sh RomTransfer/romtransfer"
echo "Pronto. No EmulationStation: atualize as listas de jogos e abra Ports > RomTransfer."
