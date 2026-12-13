# Smoke test do binario ARM64 sob qemu-user (sysroot Debian10, SDL dummy) com copia real.
set -e
T=/tmp/rt-q; rm -rf $T; mkdir -p $T/sd/roms/snes $T/int/roms $T/shots
for i in 1 2 3; do head -c $((200000*i)) /dev/urandom > $T/sd/roms/snes/g$i.sfc; done
cd $T
RT_ALLOW_VOL=1 SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy RT_SCRIPT="w=300,a,w=200,x,s,w=500,s,wd,w=300,shot=$T/shots/r.bmp,q" \
  timeout 120 qemu-aarch64 -cpu cortex-a53 -L /opt/x55/sysroot ${1:-/tmp/rt-build-arm64/romtransfer} --vol SD=$T/sd --vol INT=$T/int --win 640x480 2>&1 | tail -5
echo "--- copiados:"; ls -l $T/int/roms/snes; cmp $T/sd/roms/snes/g3.sfc $T/int/roms/snes/g3.sfc && echo "conteudo identico"
