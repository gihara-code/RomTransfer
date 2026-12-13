# ROM Transfer — ROCKNIX

App leve C++17/SDL2, tela cheia, controlado por gamepad, para copiar ROMs entre microSD e eMMC/UFS
em dispositivos ROCKNIX (Powkiddy X55, Mangmi Air X). NAO e um gerenciador de arquivos: sem exclusao,
formatacao, particionamento, mover ou sobrescrever.

## Agentes (modelo economico)
- **Sonnet (agente principal)**: coordena, implementa, compila, testa, depura.
- **`rocknix-architect` (Opus, effort high, somente leitura)**: arquitetura/compatibilidade/auditoria.
  So no inicio e na revisao final. Nunca para problemas triviais.
- **`rocknix-assistant` (Haiku, effort low)**: docs, checklists, tarefas mecanicas — so quando compensar.
- Proibido: Agent Teams, subagente Sonnet, repetir pesquisas ja feitas (ver docs/ARCHITECTURE.md),
  enviar logs extensos (use `tail`/`grep`).

## Contexto persistente (somente estes arquivos de documentacao de trabalho)
`CLAUDE.md`, `docs/ARCHITECTURE.md`, `docs/PROGRESS.md` (+ `README.md` como entrega). Atualize PROGRESS.md a cada marco.

## Invariantes de seguranca
- Nunca apagar origem, nunca sobrescrever sem autorizacao; padrao = pular existentes.
- Copia via arquivo temporario `.rt-part` + fsync + rename atomico; limpar temporarios ao cancelar/falhar.
- Rejeitar symlinks e travessia (`..`); nunca sair da raiz de ROMs do volume.
- Recusar origem == destino (mesmo dev/inode da raiz ou mesmo filesystem de backing).
- Somente particoes de dados; nunca sistema/boot/Android; nao presumir /dev/mmcblkX. Particao desmontada so e montada pelo item "Montar cartao" do Menu, com confirmacao do usuario (PartitionMounter): nunca formata, nunca monta o disco do sistema, desmonta ao sair.
- Verificar espaco livre, permissoes e limite FAT32 (4 GiB-1) antes de copiar.
- Nao declarar compatibilidade real sem teste em hardware.

## Build
Testes no host (WSL): `cmake -S . -B build-host && cmake --build build-host && ctest --test-dir build-host`.
Cross ARM64 (X55 + Air X): `cmake/aarch64-rocknix.cmake` (clang + sysroot /opt/x55) no WSL; ver tools/*.sh.
Ver docs/PROGRESS.md para comandos exatos e estado atual.

## PortMaster (0.2.0)
- `PortMasterCatalog` identifica ports (launcher + pastas + `items` do port.json) e avalia o destino; ver `docs/ARCHITECTURE.md` §8.
- Invariantes extras: nunca copiar `PortMaster/` nem runtimes (`libs/*.squashfs`); nunca editar scripts; saves existentes nunca sobrescritos; ports que não cabem (FAT32 > 4 GiB) são bloqueados, não copiados pela metade.
- Tela inicial agora é o Menu: scripts `RT_SCRIPT` começam com `a` (ROMs) ou `d,a` (PortMaster).
