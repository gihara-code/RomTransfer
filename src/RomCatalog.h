#pragma once
#include <string>
#include <vector>

#include "Types.h"

namespace rt {

struct SystemDir {
  std::string name;
  uint32_t count = 0;  // entradas no nivel superior
};

struct RomEntry {
  std::string name;  // nome no diretorio do sistema
  uint64_t size = 0; // inclui diretorio recursivo e companions
  bool isDir = false;
  bool isMeta = false;     // gamelist.xml, images, videos, manuals...
  bool missing = false;    // referencia ausente (jogo possivelmente incompleto)
  bool unsafe = false;     // companion invalido/fora da raiz -> nao selecionavel
  std::vector<std::string> companions;  // relativos ao diretorio do sistema (cue->bin, m3u->discos...)
};

class RomCatalog {
 public:
  // Subdiretorios de romsRoot (sem ocultos, sem symlinks, sem "ports").
  static std::vector<SystemDir> systems(const std::string& romsRoot);
  // Entradas de um sistema; arquivos que sao companions de outro (bin de um cue) ficam ocultos.
  static std::vector<RomEntry> games(const std::string& romsRoot, const std::string& system);
  static bool isMetaName(const std::string& n);
};

}  // namespace rt
