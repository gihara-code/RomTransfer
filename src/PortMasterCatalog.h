// Catalogo de ports do PortMaster em <romsRoot>/ports. Somente leitura: nunca altera scripts nem o PortMaster.
//
// Estrutura real (verificada no X55/ROCKNIX e na documentacao de empacotamento):
//   ports/<Nome>.sh          launcher (cabecalho "# PORTMASTER: <zip>, <Nome>.sh" nos ports instalados)
//   ports/<pasta>/           dados do jogo; contem port.json (campo "items" = launcher + pasta), gameinfo.xml,
//                            libs/, savedata/ ou conf/ (saves), arquivos ocultos (.installed ...)
//   ports/PortMaster/        INFRAESTRUTURA (control.txt, libs/*.squashfs = runtimes compartilhados): nunca copiada
//   ports/autoinstall, gamelist.xml*, outras pastas de midia do ES: nao sao jogos
// Um port pode ter varios launchers e varias pastas; ports legados nao tem port.json.
#pragma once
#include <string>
#include <vector>

#include "TransferQueue.h"
#include "Types.h"

namespace rt {

enum class PortMode { Full, Data, Saves };
const char* portModeName(PortMode m);  // "Completo", "Dados", "Saves"

struct PortPart {
  std::string name;  // entrada de nivel superior em ports/ (sem barra)
  bool isDir = false;
  bool isLauncher = false;
  uint64_t size = 0, saveSize = 0;
  uint32_t files = 0, saveFiles = 0;
  std::vector<std::string> saveDirs;  // pastas de nivel superior identificadas como saves (mesmo vazias)
};

struct PortInfo {
  std::string id;        // chave estavel (launcher ou pasta)
  std::string title;     // attr.title do port.json ou nome do launcher
  std::string launcher;  // launcher principal (pode nao existir: missingLauncher)
  std::vector<PortPart> parts;  // o que existe na origem: launchers, pastas e arquivos de "items"
  bool hasPortJson = false;     // false = port legado/sem metadados
  bool missingLauncher = false;
  bool missingData = false;     // nenhuma pasta de dados encontrada
  std::vector<std::string> missingItems;  // listados em port.json "items" mas ausentes na origem
  std::vector<std::string> runtimes;      // runtimes compartilhados exigidos (port.json + launcher)
  std::vector<std::string> fixedPaths;    // volumes fixados em scripts/configs (/storage/games-external ...)
  std::vector<std::string> sharedWith;    // outros launchers que usam as mesmas pastas
  uint64_t sizeAll = 0, sizeData = 0, sizeSaves = 0;
  uint64_t maxFileData = 0, maxFileSaves = 0;
  uint32_t filesAll = 0, saveFiles = 0, ignored = 0;  // ignored: symlinks/especiais
};

struct DestEnv {
  std::string mergedPortsRoot;  // vista Merged (ex. /storage/roms/ports) quando ativa; vazio caso contrario
};

struct PortCheck {
  std::vector<std::string> blockers;  // se nao vazio, o port NAO sera copiado neste modo
  std::vector<std::string> warnings;  // copia permitida, mas pode nao funcionar
};

enum class DestState { Absent, Partial, Present };

class PortMasterCatalog {
 public:
  // Ports encontrados em romsRoot/ports, ordenados por titulo. Vazio se nao houver pasta ports.
  static std::vector<PortInfo> scan(const std::string& romsRoot);
  // Itens de selecao (relativos a romsRoot) para o modo pedido. Vazio se nada a copiar.
  static std::vector<SelItem> selection(const PortInfo& p, PortMode mode);
  // Avalia a copia deste port de src para dst. Nao toca em nada.
  static PortCheck check(const PortInfo& p, PortMode mode, const Volume& src, const Volume& dst, const DestEnv& env = {});
  // Presenca do port no destino (launcher + pastas de nivel superior).
  static DestState destState(const PortInfo& p, const Volume& dst);
  // rel relativo a pasta do jogo ("savedata/slot1.sav", "Settings.ini"): save/configuracao identificado com seguranca?
  static bool isSavePath(const std::string& relInGameDir);
  // Infraestrutura/arquivos que nunca sao um jogo (PortMaster, autoinstall, gamelist, RomTransfer, midia).
  static bool isInfraName(const std::string& name);
};

}  // namespace rt
