# ROM Transfer — Arquitetura
Pesquisa Opus única em 2026-12-13 (rocknix.org/play/add-games, /installtointernal, script upstream `automount`). Não repetir; atualizar aqui.

## 1. Armazenamento no ROCKNIX
- `/storage` = partição STORAGE (ext4) onde o ROCKNIX está instalado (2ª partição do SD de boot, ou partição criada no eMMC/UFS via `installtointernal`).
- `/storage/games-internal` **não é mount**: é só um diretório dentro de `/storage`. "Interno" = mesmo filesystem de `/storage` (pode ser um SD!).
- `/storage/games-external` = mount do cartão de jogos (automount: `mmcblk* sd* nvme*`, ignora discos <= 8 GB e discos com `boot0`; aceita ext4/btrfs/fat/ntfs).
- `/storage/roms` é **sempre alias** (nunca volume): Simple = `mount --bind games-external/roms /storage/roms` (obrigatório p/ FAT/exFAT; sem cartão, bind de `games-internal/roms`); Merged (`system.merged.storage`, só ext4/btrfs) = **overlayfs** com lower/upper = internal/external.
- USB em `/media/*` (não verificado).
- Consequências: operar só nos branches reais (`games-internal/roms`, `<externo>/roms`, `/media/*/roms`); nunca `/storage/roms`; com Merged ativo, escrever num branch é "comportamento indefinido" do overlay → avisar e sugerir reboot/atualizar gamelists.
- Equivalência (ordem): (a) mesmo `major:minor` no mountinfo = mesmo volume (mount canônico = root `/`); (b) `(st_dev, st_ino)` das raízes iguais; (c) mesmo `st_dev` ⇒ mesmo filesystem ⇒ recusar; (d) realpath só p/ exibição; (e) overlay/mergerfs/nfs/fuse nunca são volumes.

## 2. StorageDetector
Lê `/proc/self/mountinfo` (escapes octais), aceita vfat/exfat/ext4/ntfs/ntfs3/btrfs, e **whitelist** de mountpoints: `/storage`→`games-internal/roms`; `/storage/games-external`→`roms`; `/media/*`, `/run/media/*`→`roms`. Agrupa por maj:min (prefere root `/`), `statvfs` p/ total/livre (RDONLY → só origem). Mídia via `/sys/dev/block/MAJ:MIN` → disco pai → `device/type` (SD/MMC), `ufs` no caminho → UFS, `usb` → USB. Rótulo via `/dev/disk/by-label`. Sem `roms/` → só destino (cria com aviso no resumo). Re-detecta ao abrir o app e antes de copiar. Nunca presume `/dev/mmcblkX`.

## 3. Módulos (src/)
- `rt_core` (sem SDL, testável no host): `Util`, `StorageDetector`, `RomCatalog`, `CopyEngine`, `TransferQueue`.
- app (SDL2): `GamepadInput`, `UserInterface`, `main`.
- `TransferQueue`: um `std::thread` worker; cancelamento `std::atomic<bool>` checado a cada chunk (1 MiB); progresso atômico; erros atrás de mutex; UI faz polling. SDL só na thread principal.
- Fluxo UI: Sistemas → Jogos (multisseleção) → Resumo (plano: bytes, existentes, >4 GiB em FAT, espaço, aviso Merged) → Progresso (B = confirmar cancelamento) → Relatório.
- Controles: D-pad navega; A confirma/entra; B volta; X marca; Y marca todos; L1 troca origem; R1 troca destino; START resume/copia; SELECT mostra diagnóstico de entrada (mapeamento); SELECT+START sai; SELECT+L1 alterna layout A/B (nintendo|xbox, salvo em `romtransfer.cfg`). Fallback joystick cru configurável.

## 4. Segurança da cópia (CopyEngine)
- Todo acesso por `openat(O_NOFOLLOW|O_DIRECTORY)` componente a componente; só arquivos regulares e diretórios; symlink/fifo/dispositivo ignorados e registrados; componentes vazios, `.`, `..`, `/`, ocultos rejeitados; companions de cue/m3u/gdi que escapam da raiz rejeitam o jogo; nunca cruza `st_dev`.
- Temp `.rtp-<pid>-<n>.rt-part` no diretório final (`O_CREAT|O_EXCL|O_NOFOLLOW`, 0644), `fdatasync` periódico, `fsync` final, confere tamanho, preserva mtime.
- Publicação sem sobrescrever: `renameat2(RENAME_NOREPLACE)`; fallback `linkat`+`unlinkat`; fallback (vfat) `fstatat` + `renameat`. Nunca `O_TRUNC`, nunca apaga origem.
- Existentes: pulados (informa se o tamanho difere). FAT/exFAT/NTFS: > 4 GiB-1 (FAT) → `TooBigForFat`; nomes com `"*:<>?\|`, controle, terminando em `.`/espaço → `BadName`; sem renomear automático.
- Espaço: plano exige `Σ roundup(size,4K) + max(64 MiB, 1%)`; revalida por arquivo; ENOSPC → remove temp e aborta fila.
- Cancelamento: fecha fd, remove temp, `Canceled`; arquivos já publicados permanecem.

## 5. Build / deploy
- Host (WSL): `cmake -S . -B build-host && cmake --build build-host && ctest --test-dir build-host`.
- Cross: `cmake/aarch64-rocknix.cmake` (clang, sysroot `/opt/x55/sysroot` Debian 10 glibc 2.28, SDL 2.0.9, libc++ estático de `/opt/x55/libcxx-airx`). **Sem `-mcpu=cortex-a55`** (Illegal instruction no A73 do Air X): `-march=armv8-a+crc`. Um binário para X55 e Air X. Só API SDL ≤ 2.0.9. Sem SDL_ttf → fonte bitmap 8x16 embutida (`tools/genfont.py`, DejaVu Sans Mono).
- Vídeo: não forçar `SDL_VIDEODRIVER`; janela `FULLSCREEN_DESKTOP`; renderer acelerado com fallback software.
- Launcher: `/storage/roms/ports/RomTransfer.sh` + `/storage/roms/ports/RomTransfer/` (binário, cfg, log). Sem PortMaster/gptokeyb. Instalador SSH com `scp` para `.new` + `mv`.

## 6. Riscos só resolvidos no hardware
1. X55: onde o ROCKNIX está (SD ou eMMC) → o que é "interno"; com STORAGE no SD único, interno→SD é recusado por st_dev (esperado).
2. Air X: UFS só via `/storage`; nenhum mount Android na whitelist.
3. Merged ativo: efeito de escrever direto nos branches.
4. Mapeamento real A/B (gamecontrollerdb) e joystick cru.
5. Vídeo sway vs KMSDRM.
6. `RENAME_NOREPLACE` em vfat/exfat/ntfs3; nomes não-ASCII em vfat; `fsync` em SD lento.
7. Suspensão/bateria baixa durante cópia. 8. USB em `/media`. 9. Classificação eMMC/UFS via sysfs. 10. Local do menu Tools (usamos Ports).

## 7. Pós-auditoria (Opus, 2026-12-13) — mudanças incorporadas
- Companions em cadeia (m3u→cue→bin, prof. ≤ 3) com fallback case-insensitive; ausentes sinalizados (`missing`).
- `Volume.dev` (st_dev do mountPoint na detecção): o worker abre a raiz por fd descendo de `mountPoint` com `O_NOFOLLOW` e exige o mesmo `st_dev` em cada nível; origem≠destino por (dev,ino) e dev. Pasta de ROMs ausente só é criada por esse caminho.
- Walk de diretórios ignora entradas ocultas (`.*`); itens selecionados explicitamente aceitam componentes ocultos.
- SIGTERM/SIGHUP/SIGINT → cancela e sai; órfãos `.rtp-<pid>-<n>.rt-part` de PIDs mortos removidos nos diretórios do plano.
- `verify=1` (cfg): CRC32 da origem vs releitura do temporário (`posix_fadvise DONTNEED`) antes de publicar.
- EROFS aborta a fila (`ReadOnly`); plano valida nomes contra o FS de destino e arredonda espaço por `f_bsize`.
- Merged ativo exige segundo START; `--vol` (testes) só com `RT_ALLOW_VOL=1`.
- Não tratado (baixo): montagens empilhadas no mesmo mountpoint (achado 10); "já existe" só compara tamanho.

## 8. PortMaster (v0.2.0) — `PortMasterCatalog` + extensões do motor
Fontes: docs de empacotamento (portmaster.games/contribute/porting/packaging, CONTRIBUTING do PortMaster-New) **e inspeção dos ports reais do X55**.
Não houve consulta ao Opus: sem questão arquitetural nova (o motor de cópia/segurança foi reaproveitado).

**Estrutura real (`<romsRoot>/ports`)**
- `Nome.sh` (launcher, cabeçalho `# PORTMASTER: <zip>, <Nome>.sh`), `<pasta>/` (dados; `port.json` com `items` = launcher + pasta, `gameinfo.xml`, `libs/`, `savedata/` ou `conf/`, ocultos), `PortMaster/` (infraestrutura: `control.txt`, `libs/*.squashfs` = runtimes), `autoinstall/`, `gamelist.xml*`.
- Um port **não é uma pasta só**: pode ter vários launchers, várias pastas e arquivos avulsos em `items`; pastas podem ser compartilhadas; ports legados não têm `port.json`; launchers NextOS usam `NXV7_PORT='pasta'`.
- O `port.json` instalado (PortMaster) ainda traz `status`/`files`; `items_opt` e `attr.runtime` (nomes `*.squashfs`) existem mas variam entre versões (campo `version` 2 e 4 coexistem) — o parser é tolerante (`MiniJson.h`; JSON inválido = port tratado como legado).

**Identificação** (`PortMasterCatalog::scan`): launcher `.sh` é port se tem `PORTMASTER:`/`PortMaster`/`controlfolder`/`control.txt` (ou é citado em algum `items`). Pastas associadas, em ordem: (a) `items` de um `port.json` que cita o launcher (+ demais itens existentes), (b) nome do zip do cabeçalho, (c) pasta citada no script (`…/<pasta>` entre delimitadores), (d) nome normalizado igual ao do launcher. Infraestrutura nunca é jogo (`PortMaster`, `autoinstall`, `RomTransfer*`, `gamelist.xml*`, mídia do ES). Pastas com `port.json`/`gameinfo.xml` sem launcher viram "incompleto (sem launcher)"; launcher sem pasta = "sem dados".

**Modos** (`selection`): *Completo* = launcher(s) + pastas + avulsos; *Dados* = pastas/avulsos sem saves, sem launcher (cria `savedata/`/`conf/` vazios, que o launcher monta por `bind_directories`); *Saves* = só o identificado com segurança (`isSavePath`: pastas `savedata saves save savegames userdata conf profiles .config .local…`; na raiz `*.sav *.srm *.save`, `savedata*`, `save<N>.dat`, `achievements.bin`, `settings.ini|cfg|json`). Saves fora da pasta do jogo (`~/.config`…) **não** são copiados. `config/` genérico fica em "dados".

**Motor** (mudanças compatíveis): `SelItem{fullTree, filter, mkdirs}` (árvore com ocultos, filtro por caminho, pastas vazias), `Plan.dirs` criadas por `CopyEngine::ensureDir` (O_NOFOLLOW), `PlanFile.conflict` (existe com tamanho diferente: mantido), `copyFile` agora preserva `mode&0777` (só em FS com permissões; bit de execução de binários) — vale também para ROMs.

**Avaliação** (`check`, nada é modificado; scripts nunca são reescritos): *bloqueia* (port não entra no plano): arquivo > 4 GiB em FAT32, sem dados/sem saves no modo pedido, destino somente leitura. *Avisa*: runtime ausente no destino (não é copiado — fica em `PortMaster/libs`), PortMaster ausente no destino (considera a vista Merged `/storage/roms/ports`), caminho de volume fixado em launcher/config (`/storage/games-*`, `/media/*`, `/storage/<x>`) diferente do destino, FAT/exFAT/NTFS (sem bit de execução/symlinks), pasta compartilhada, symlinks ignorados, origem incompleta (itens de `items` ausentes), saves sem o jogo no destino. Estado no destino (`destState`): ausente/parcial/presente (compara nº de arquivos).

**Fora de escopo (deliberado):** copiar/atualizar `PortMaster/` e runtimes; editar `gamelist.xml`; instalar de zip; mover/apagar. Copiar não garante que o port funcione.

## 9. Montar cartao (v0.3.0)
- Motivo: o `automount` do ROCKNIX monta so **um** cartao de jogos (`/storage/games-external`); no X55 (2 slots) o outro fica sem montar e o `StorageDetector` (so volumes montados) nao o ve.
- `PartitionMounter` (src/PartitionMounter.*): `candidates()` le `/proc/partitions` + sysfs + superbloco (ext4/vfat/exfat/ntfs) e oferece particoes reais **desmontadas**, excluindo: disco do sistema (`/`, `/flash`, `/storage`, `/boot`), discos com `boot0/boot1` (eMMC/Android), < 1 GiB, ja montadas (maj:min ou origem), fs desconhecido. Alvo: `/var/media/<rotulo>` (nunca por cima de diretorio nao vazio).
- `mount()` revalida o candidato, cria o alvo, `mount(2)` com `nosuid,nodev,noatime` (+`iocharset=utf8` em fat/exfat/ntfs3, com nova tentativa sem opcoes), remove o alvo se falhar. `unmountAll()` (no fim do `run()` e no destrutor): `sync` + `umount2` sem forcar, so o que o app montou.
- UI: Menu -> "Montar cartao" -> lista -> A abre confirmacao (A monta, B cancela). Indisponivel com `--vol` (testes). Volume montado aparece em L1/R1 pois `mediaRoots` inclui `/var/media` (o `/media` do ROCKNIX e symlink para ele).
- Limite: o app nao monta no boot nem persiste nada; o ROCKNIX/ES nao enxergam o cartao em `/storage/roms` (nao entra no Merged Storage).
