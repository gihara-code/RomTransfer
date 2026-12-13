# Progresso — ROM Transfer

## Estado (2026-12-13)
- [x] Agentes (`.claude/agents/`: rocknix-architect=Opus/high, rocknix-assistant=Haiku/low) + CLAUDE.md. Obs.: agentes novos só são carregados na abertura da sessão; na 1ª sessão o Opus foi chamado como `general-purpose` + `model: opus` com as mesmas regras.
- [x] Opus: arquitetura (docs/ARCHITECTURE.md).
- [x] Núcleo `rt_core`: Util, StorageDetector, RomCatalog, CopyEngine, TransferQueue.
- [x] App SDL2: GamepadInput, UserInterface, main (fonte bitmap embutida).
- [x] Testes host (`tests/test_main.cpp`): 98 verificações OK.
- [x] Smoke UI sem display (SDL dummy) e binário ARM64 sob qemu-user: cópia real OK.
- [x] Cross ARM64 OK (GLIBC <= 2.17, libc++ estático, SDL2 dinâmico).
- [x] Opus: auditoria final (19 achados; relevantes corrigidos, ver ARCHITECTURE §7).
- [x] Correções + 118 verificações (ASan/UBSan/TSan limpos) + pacote `dist/RomTransfer-0.1.0-aarch64.zip`.
- [x] **0.2.0 — gerenciamento de PortMaster** (menu ROMs/PortMaster, `PortMasterCatalog`, modos Completo/Dados/Saves, 232 verificações, ASan/UBSan/TSan limpos, `dist/RomTransfer-0.2.0-aarch64.zip`). Ver ARCHITECTURE §8.
- [x] Teste em hardware com gamepad físico no **X55**: feito pelo usuário em 2026-12-13 (0.2.0, Menu + PortMaster, funcionou). [ ] Air X: não testado.

## Comandos (WSL; no Git Bash do Windows prefixe `MSYS_NO_PATHCONV=1 wsl -e bash <script>`)
- Host + testes: `bash tools/hostbuild.sh` (build em /tmp/rt-build-host, roda rt_tests)
- UI sem display: `bash tools/uitest.sh [build] [LxA] ["--fs vfat"]` (screenshots BMP em /tmp/rt-ui/shots)
- Cross ARM64: `bash tools/crossbuild.sh` (saída /tmp/rt-build-arm64/romtransfer)
- Smoke qemu: `bash tools/qemutest.sh`
- Sanitizers: `bash tools/sanitize.sh`
- Pacote (rode crossbuild antes na mesma sessão WSL: /tmp pode ser limpo): `bash tools/package.sh 0.2.0` → `dist/RomTransfer-0.2.0-aarch64.zip`
- Fonte: `python tools/genfont.py tools/DejaVuSansMono.ttf src/font8x16.h` (Pillow).
- Scripts .sh precisam de LF (cuidado ao editar com Python no Windows: use `newline='\n'`).

## Decisões / gotchas
- Flags: `-march=armv8-a+crc` (sem `-mcpu=cortex-a55`, quebra no Air X); libc++ de `/opt/x55/libcxx-airx`.
- `requireDistinctDev` (QueueConfig) só é false em testes e com `--vol` (pastas de teste).
- UI scriptável (a tela inicial é o Menu: `a` entra em ROMs, `d,a` em PortMaster): `RT_SCRIPT="a,a,x,s,shot=/tmp/x.bmp,wd,q"` (u d l r a b x y 1 2 s q dbg w=ms wd shot=).
- Layout A/B padrão "nintendo" é suposição: SELECT mostra a última entrada crua; SELECT+L1 alterna e grava `romtransfer.cfg`.

## Próximos passos (precisam do aparelho)
1. Instalar via `install.sh` no X55 e no Air X; abrir Ports > RomTransfer; SELECT mostra a entrada crua -> validar A/B (SELECT+L1 alterna).
2. Conferir no log (`ports/RomTransfer/log.txt`) a lista de volumes detectados e o que é "interno" em cada aparelho.
3. Testar cópia real SD->interno (FAT32/exFAT/ext4), cancelamento, e Merged Storage.
4. Pendências baixas: montagens empilhadas no mesmo mountpoint (achado 10); "já existe" só compara tamanho.

## Hardware: X55 (192.168.0.42, ROCKNIX 20261201) — 2026-12-13
- Instalado via `install.sh` (chave SSH, SHA-256 conferido) em `/storage/roms/ports/`.
- Checagem sem cópia (SDL dummy no aparelho): detecção correta — `Interno STORAGE (eMMC/ext4)` = /storage (mmcblk0p2, 5.2G), `Externo X55 (microSD/ext4)` = /storage/games-external (mmcblk2p1, 57.7G); **Merged Storage ativo** (overlay em /storage/roms) detectado; controle visto como "PS5 Controller".
- Observação: a pasta `savestates` aparece como "sistema" (não é ROM) — candidata a ser ocultada.
- **Ainda não feito:** abrir pelo EmulationStation, validar A/B/botões, copiar de verdade.

### Correção pós-instalação no X55 (2026-12-13)
- **Bug:** o app abortava (exit 139) ao abrir sob sway/Wayland: a janela nasce 1x1 e a grade de texto ficava 0x0. Corrigido: espera/apresenta frames até o compositor informar o tamanho, `relayout()` a cada frame, `render()` ignora janela sem tamanho. O screenshot de teste agora lê os pixels antes do `Present`.
- Verificado no aparelho (sway real, script que sai sozinho): `video: wayland 1280x720 escala 2 (80x22)`, saída 0, interface completa renderizada. Botões e cópia real continuam sem teste.
- Lição: o teste "dummy" não pega problemas de Wayland; sempre rodar também sob `XDG_RUNTIME_DIR=/var/run/0-runtime-dir WAYLAND_DISPLAY=wayland-1` no aparelho.

## 0.2.0 — PortMaster (2026-12-13)
- Implementado: `PortMasterCatalog` (+ `MiniJson.h`), `SelItem{fullTree,filter,mkdirs}`, `Plan.dirs/conflicts`, `CopyEngine::ensureDir`, preservação de modo (`fchmod`), UI com Menu (ROMs/PortMaster) e tela de ports (X marca, Y todos, Esq/Dir modo, A detalhes, L1/R1 volumes, START resumo→cópia), `--dump-ports <romsRoot>` (diagnóstico sem UI).
- Testes novos (`testPortMaster`, 114 verificações): estrutura real simulada — launcher+pasta, vários arquivos/pastas por port.json (`items`), saves, existente + conflito de save (nunca sobrescreve), caminho absoluto de volume, runtime/PortMaster ausentes (+ vista Merged), legado/JSON inválido, launcher sem pasta/pasta sem launcher, arquivo > 4 GiB em FAT32, cancelamento + retomada (sem temporários), modos Dados/Saves, eMMC↔microSD nos dois sentidos, infraestrutura e symlinks nunca copiados, origem intacta (hash).
- X55 (ROCKNIX 20261201), mesmo dia: instalado 0.2.0; `--dump-ports` nos dois volumes reconheceu os 4 ports reais do cartão (Mario Kart Wii NextOS, MARVEL Cosmic Invasion, Sonic Mania, TMNT) com pastas, tamanhos, saves e runtime mono; no interno aparecem como incompletos/legados (cópias parciais antigas). UI sob sway real: copiou só os saves do Sonic Mania (3 arquivos, 66.7 KiB) para uma pasta de rascunho (removida depois) — nenhum jogo foi copiado/alterado. **Pendente:** copiar um port inteiro com gamepad físico, abrir o port copiado no destino, Merged Storage.
- Limitações: saves fora da pasta do jogo não são identificados; `gamelist.xml` não é atualizado (o ES lista o `.sh` após recarregar); runtimes/PortMaster nunca copiados; "existe" compara só tamanho; checagem de "caminho fixo" é textual (launcher e configs pequenos de nível superior).

## 0.2.1 — segundo cartão SD no X55 (2026-12-13)
- Relato: o X55 (2 slots) não mostrava o 2o cartão. Causa no aparelho: o `automount` do ROCKNIX monta **só um** cartão de jogos (`mmcblk2p1` → `/storage/games-external`; `mount_games` termina após o primeiro). O 2o (`mmcblk1p1`, exFAT "GAMES", 117 GiB) fica **sem montar**, e o app só lista partições já montadas (invariante mantida).
- Bug real corrigido: no ROCKNIX `/media -> /var/media`, e o mountinfo mostra `/var/media/<rótulo>`; `mediaRoots` só tinha `/media` e `/run/media`, então mesmo montado (udevil/hot-plug) o cartão seria ignorado. Agora `/var/media` também (StorageDetector + checagem de caminhos fixos do PortMasterCatalog). Teste novo no host (233+ verificações).
- Validado no X55: montando `mmcblk1p1` só-leitura em `/var/media/GAMES` (temporário, desmontado depois), o app listou `USB GAMES (microSD/exFAT) livre=65.0 GiB`.
- Pendente: o app não monta nada sozinho; o usuário precisa ter o cartão montado (hot-plug via udevil ou manualmente). Rótulo mostra "USB" para cartões em /var/media (cosmético).

## 0.3.0 — Montar cartao (2026-12-13)
- Pedido do usuario: 2o cartao do X55 nao era detectado -> item de menu "Montar cartao" (ARCHITECTURE §9). Testes: 257 verificacoes, 0 falhas (host, ASan/UBSan, TSan); UI smoke; qemu.
- X55: validado de ponta a ponta com script (menu -> lista -> confirmacao -> montar `mmcblk1p1` exFAT 117 GiB em /var/media/GAMES -> app sai -> `umount ok`, 0 montagens restantes). Rotulo do cartao agora "SD ..." em vez de "USB ...". Falta: validar com o gamepad fisico e uma copia real para o 2o cartao.
