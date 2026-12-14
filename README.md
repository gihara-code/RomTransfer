# ROM Transfer — ROCKNIX

Aplicativo leve (C++17 / SDL2) para copiar ROMs entre o microSD e o armazenamento interno em
dispositivos **ROCKNIX** (alvo inicial: Powkiddy X55 e Mangmi Air X), controlado só pelo gamepad. Copia **ROMs** e **ports do PortMaster**.
Não é um gerenciador de arquivos: **não apaga, não move, não formata, não particiona e nunca sobrescreve**.

> **Status: 0.3.0 — pouco testado em hardware.** No X55 (ROCKNIX) foram verificados: abertura sob sway, detecção de volumes e ports reais, e uma cópia de saves por script. **Gamepad físico, cópia de um port inteiro e Air X não foram testados.** Foi validado em testes automatizados no host, em
> emulação ARM64 (qemu-user) e com a interface renderizada sem display. Compatibilidade real com X55/Air X
> só pode ser declarada depois de testar no aparelho (ver "Limitações").

## O que faz
- Detecta os volumes de dados montados (interno `/storage`, cartão em `/storage/games-external`, USB em `/media/*`),
  com tipo de mídia, sistema de arquivos, capacidade e espaço livre — dinamicamente, sem presumir `/dev/mmcblkX`.
- Lista os sistemas (pastas de `roms/`), permite copiar jogos individuais, vários, sistemas inteiros ou tudo.
- Copia **só o que falta** (arquivos existentes são mantidos, inclusive quando o tamanho difere).
- `.cue/.m3u/.gdi/.ccd` levam junto seus `.bin/.chd` (inclusive m3u → cue → bin); referências ausentes ou inseguras são sinalizadas.
- Mostra progresso, velocidade, tempo restante, falhas; cancelamento seguro (descarta só o arquivo em andamento).
- Recusa copiar entre volumes equivalentes (mesmo volume, bind, alias, mesmo filesystem).


## Montar cartão (0.3.0)
O ROCKNIX monta só um cartão de jogos; num aparelho com dois slots (X55) o outro fica sem montar. No **Menu → Montar cartão** o app lista partições de dados presentes e desmontadas (ext4, FAT, exFAT, NTFS), pede confirmação (A) e monta em `/var/media/<rótulo>`; ele então aparece como volume (L1/R1). Nunca formata nem apaga, nunca oferece o disco do sistema e **desmonta ao sair**. O cartão montado não entra no Merged Storage do EmulationStation.
## PortMaster (0.2.0)
No menu inicial escolha **PortMaster**. O app lê `<volume>/roms/ports` (somente leitura) e lista os ports instalados
com tamanho, estado no destino (`sim`/`parcial`/`nao`) e espaço livre. Um port **não é só uma pasta**: o app junta o launcher
`.sh`, as pastas de dados e os arquivos listados em `items` do `port.json` (e, em ports legados sem `port.json`, a pasta citada no script).
`PortMaster/`, `autoinstall/`, `gamelist.xml` e o próprio RomTransfer **nunca** são tratados como jogo nem copiados.

Modos (Esquerda/Direita): **Completo** (launcher + dados + saves), **Dados** (só o jogo, sem launcher nem saves; cria `savedata/` vazio) e
**Saves** (só saves/configurações identificados com segurança: `savedata/`, `saves/`, `conf/`, `*.sav`, `Settings.ini`…). A: detalhes do port
(componentes, runtimes, problemas no destino). Saves existentes **nunca são sobrescritos**; se o arquivo difere, o resumo avisa que foi mantido.

Antes de copiar o resumo mostra o que **pode não funcionar** no destino (os scripts não são alterados): runtime compartilhado
(`PortMaster/libs/*.squashfs`) ou PortMaster ausentes no destino (não são copiados), caminho de volume fixado no launcher
(ex. `/storage/games-external/...`), FAT/exFAT/NTFS (sem bit de execução), pasta compartilhada por vários launchers, symlinks ignorados, instalação incompleta
na origem. Ports com arquivo > 4 GiB num destino FAT32, ou sem dados/saves no modo pedido, **não são copiados** (o motivo aparece em vermelho).
Copiar os arquivos não garante que o port funcione: teste-o no destino e reinicie o EmulationStation. Saves guardados fora da pasta do jogo (`~/.config`...) não são copiados.
Diagnóstico sem interface: `./romtransfer --dump-ports /storage/games-external/roms`.

## Controles
| Botão | Ação |
|---|---|
| D-pad / analógico esquerdo | navegar (Esquerda/Direita no PortMaster: modo Completo/Dados/Saves) |
| A | abrir (menu, sistema, detalhes do port) / marcar (jogos) / confirmar |
| B | voltar (Sistemas/PortMaster → menu) / cancelar (com confirmação) |
| X | marcar item (sistema inteiro na lista de sistemas; port na tela PortMaster) |
| Y | marcar todos / nenhum |
| L1 / R1 | trocar o volume de **origem** / **destino** |
| START | resumo da cópia → START de novo inicia |
| SELECT | mostra a última entrada crua (diagnóstico do mapeamento) |
| SELECT + L1 | alterna o layout A/B (nintendo ↔ xbox), gravado em `romtransfer.cfg` |
| SELECT + START | sair |

O layout padrão é *nintendo* (A = botão da direita). **O mapeamento real precisa ser validado no aparelho:**
se A/B estiverem trocados, use SELECT+L1. Para joysticks sem mapeamento SDL há `js_*` em `romtransfer.cfg`.
`verify=1` no mesmo arquivo liga a verificação CRC32 (relê o arquivo do destino antes de publicá-lo; mais lento).

## Instalação por SSH
Requer SSH habilitado no ROCKNIX (Configurações do sistema → Serviços) e o IP do aparelho.

```sh
unzip RomTransfer-0.3.0-aarch64.zip && cd RomTransfer-0.3.0
./install.sh 192.168.0.42          # Linux/macOS/WSL (usuário padrão: root)
# Windows (OpenSSH):  powershell -ExecutionPolicy Bypass -File install.ps1 -Ip 192.168.0.42
```
O instalador copia **somente** para `/storage/roms/ports/` (`RomTransfer.sh` + `RomTransfer/romtransfer`), envia
como `*.new`, confere o SHA-256 e só então renomeia. Depois: no EmulationStation, atualize as listas de jogos e abra
**Ports → RomTransfer**. Instalação manual: copie a pasta `ports/` do ZIP para `/storage/roms/ports/` e `chmod +x`.
Log do app: `/storage/roms/ports/RomTransfer/log.txt`.

## Segurança (resumo; detalhes em `docs/ARCHITECTURE.md`)
- Só partições de dados já montadas, por *whitelist* de pontos de montagem; nunca `/`, `/flash`, boot, Android, overlay ou o alias `/storage/roms`.
- Todo acesso por `openat(O_NOFOLLOW)`; symlinks, arquivos especiais, `..`, caminhos absolutos e troca de filesystem são rejeitados.
- Cópia em temporário `.rtp-<pid>-<n>.rt-part`, `fsync`, tamanho conferido, publicação por `renameat2(RENAME_NOREPLACE)` (com fallbacks); nunca `O_TRUNC`; a origem é somente leitura.
- Confere o `st_dev` do volume antes e durante a cópia (cartão removido/trocado aborta, sem criar pastas no lugar errado).
- Espaço livre (com margem e arredondamento por cluster), permissões, limite de 4 GiB do FAT32 e nomes inválidos em FAT/exFAT/NTFS são checados no plano.
- SIGTERM/SIGHUP/SIGINT cancelam com limpeza; temporários órfãos de execuções mortas são removidos no início da cópia.
- Com **Merged Storage** ativo o app avisa e exige confirmação (escrever direto num ramo do overlay tem comportamento indefinido; reinicie depois).

## Build
```sh
bash tools/hostbuild.sh     # WSL/Linux: compila (host) e roda os testes
bash tools/crossbuild.sh    # ARM64 (clang + sysroot Debian 10 em /opt/x55, SDL2 2.0.9, libc++ estático)
bash tools/package.sh 0.3.0 # gera dist/RomTransfer-0.3.0-aarch64.zip
```
Flags ARM64: `-march=armv8-a+crc` (sem `-mcpu=cortex-a55`, que dá *Illegal instruction* no A73 do Air X): um binário serve para X55 e Air X.
Dependências em tempo de execução: apenas `libSDL2-2.0.so.0` e a glibc do sistema (símbolos até GLIBC_2.17).

## Relatório de testes
| Verificação | Resultado |
|---|---|
| Testes automatizados (`tests/test_main.cpp`, diretórios temporários): validação de nomes, detecção de volumes com mountinfo/sysfs falsos (bind, overlay/Merged, `/flash`, escapes `\040`), cópia, mtime, existentes (iguais/diferentes/diretório no lugar), symlinks e travessia (origem e destino), FAT32 (4 GiB, nomes inválidos), espaço insuficiente, permissão, cancelamento (sem temporários), volumes equivalentes (id, alias, dev), fila completa, origem intacta (hash), companions encadeados/ausentes/caixa, troca de volume, órfãos, verify CRC | **232 verificações (118 de ROMs + 114 de PortMaster), 0 falhas** |
| Mesmos testes com AddressSanitizer + UBSan e com ThreadSanitizer | 0 falhas, sem relatos |
| Interface sem display (SDL dummy) 640×480 e 1280×720: marcar → resumo → cópia → relatório, com FS "FAT32" simulado | OK (conteúdo copiado, `.bin` do `.cue` junto) |
| Binário ARM64 sob `qemu-aarch64 -cpu cortex-a53` com sysroot Debian 10: cópia real e `cmp` | OK (inclui `renameat2`) |
| Auditoria de segurança (Opus) | 19 achados; os relevantes foram corrigidos e cobertos por testes |
| X55 real (ROCKNIX 20261201): abre sob sway; detecta volumes e os 4 ports instalados; copiou os saves de 1 port para pasta de rascunho (removida) | OK por script |
| **Gamepad físico, cópia de port completo, Merged, Air X** | **não realizado** |

## Limitações conhecidas
- **Sem teste em hardware:** layout A/B, vídeo (sway/Wayland vs KMSDRM), mountinfo/sysfs reais, classificação eMMC/UFS, `RENAME_NOREPLACE` e nomes não-ASCII em vfat/exfat/ntfs3, desempenho de `fsync` em SD lento, comportamento com Merged ativo, USB em `/media`, suspensão/bateria baixa durante a cópia.
- No X55 com ROCKNIX instalado no próprio SD, "interno" é o mesmo cartão: a cópia é recusada (esperado).
- Cartões ≤ 8 GB não são montados pelo ROCKNIX (automount) e não aparecem.
- Só copia dentro de `roms/`; `ports/` e `bios/` de ações em lote não são tratados de forma especial (bios aparece como um "sistema").
- "Já existe" compara só o tamanho (a verificação CRC cobre o arquivo recém-copiado, não os preexistentes).
- Se o cartão for arrancado no meio da cópia, a thread pode ficar bloqueada no kernel até o dispositivo falhar.
- Mensagens da interface em português, sem acentos (fonte bitmap Latin-1 embutida; nomes de arquivo com acentos aparecem normalmente).
- Menu "Tools" do ROCKNIX não verificado: o app é lançado por Ports.

## Licença
MIT, ver [LICENSE](LICENSE). Componentes de terceiros (fonte DejaVu, SDL2): [THIRD-PARTY.md](THIRD-PARTY.md).
