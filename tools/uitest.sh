# Smoke test da UI sem display (SDL dummy): gera screenshots BMP e executa copias reais entre pastas.
# Fluxo 1: ROMs (menu -> ROMs). Fluxo 2: PortMaster (menu -> PortMaster, detalhes, marcar, copiar).
set -e
B=${1:-/tmp/rt-build-host}; T=/tmp/rt-ui; rm -rf $T; mkdir -p $T/sd/roms/{snes,gba,psx} $T/int/roms $T/shots
for i in 1 2 3 4 5; do head -c $((300000*i)) /dev/urandom > $T/sd/roms/snes/Jogo\ Numero\ $i\ \(BR\)\ \[v1.0\].sfc; done
head -c 1000000 /dev/urandom > $T/sd/roms/gba/Pokemon\ Ruby\ \(U\).gba
printf 'FILE "Crash Bandicoot (Track 1).bin" BINARY\n' > "$T/sd/roms/psx/Crash Bandicoot.cue"; head -c 2000000 /dev/urandom > "$T/sd/roms/psx/Crash Bandicoot (Track 1).bin"
# ports simulados (estrutura PortMaster)
P=$T/sd/roms/ports; mkdir -p $P/PortMaster/libs $P/demoport/savedata $P/demoport/libs $P/outro
echo ctl > $P/PortMaster/control.txt
printf '#!/bin/bash\n# PORTMASTER: demoport.zip, Demo Port.sh\nsource $controlfolder/control.txt\nGAMEDIR="/$directory/ports/demoport"\n' > "$P/Demo Port.sh"; chmod 755 "$P/Demo Port.sh"
printf '{"version":4,"items":["Demo Port.sh","demoport/"],"attr":{"title":"Demo Port","runtime":[]}}' > $P/demoport/port.json
head -c 3000000 /dev/urandom > $P/demoport/data.pak; head -c 4000 /dev/urandom > $P/demoport/savedata/slot1.sav; head -c 2000 /dev/urandom > $P/demoport/libs/x.so
printf '#!/bin/bash\n# PORTMASTER: outro.zip, Outro Jogo.sh\nGAMEDIR="/$directory/ports/outro"\n' > "$P/Outro Jogo.sh"; head -c 500000 /dev/urandom > $P/outro/o.bin
cd $T
export RT_ALLOW_VOL=1 SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
echo "=== ROMs"
RT_SCRIPT="w=200,shot=$T/shots/0_menu.bmp,a,w=200,shot=$T/shots/1_systems.bmp,x,d,a,x,shot=$T/shots/2_games.bmp,b,d,x,s,w=300,shot=$T/shots/3_summary.bmp,s,wd,w=300,shot=$T/shots/4_report.bmp,q" \
  timeout 60 $B/romtransfer --vol SD=$T/sd --vol Interno=$T/int --win ${2:-1280x720} ${3:-} || echo "exit=$?"
echo "--- destino ROMs:"; find $T/int -type f | sort
echo "=== PortMaster"
RT_SCRIPT="w=200,d,a,w=300,shot=$T/shots/p1_list.bmp,a,shot=$T/shots/p2_detail.bmp,b,x,d,r,shot=$T/shots/p3_mode.bmp,l,s,w=300,shot=$T/shots/p4_summary.bmp,s,wd,w=300,shot=$T/shots/p5_report.bmp,q" \
  timeout 60 $B/romtransfer --vol SD=$T/sd --vol Interno=$T/int --win ${2:-1280x720} ${3:-} || echo "exit=$?"
echo "--- destino ports:"; find $T/int/roms/ports -print | sort
echo "=== Montar cartao (modo teste: indisponivel, sem montar nada)"
RT_SCRIPT="w=200,u,shot=$T/shots/m1_menu.bmp,a,w=200,shot=$T/shots/m2_mount.bmp,a,b,q" \
  timeout 60 $B/romtransfer --vol SD=$T/sd --vol Interno=$T/int --win ${2:-1280x720} ${3:-} || echo "exit=$?"
