#pragma once
#include <string>
#include <vector>

#include "Types.h"

namespace rt {

struct MountEntry {
  std::string id;  // "maj:min"
  std::string root, mountPoint, fstype, source;
  bool ro = false;
};

struct DetectorConfig {
  std::string mountinfo = "/proc/self/mountinfo";
  std::string sysRoot = "/sys";
  std::string labelDir = "/dev/disk/by-label";
  std::string storage = "/storage";  // /storage/games-internal/roms e /storage/games-external derivam daqui
  std::vector<std::string> mediaRoots = {"/media", "/run/media", "/var/media"};  // /media -> /var/media no ROCKNIX (mountinfo mostra o caminho real)
};

class StorageDetector {
 public:
  explicit StorageDetector(DetectorConfig cfg = {}) : cfg_(std::move(cfg)) {}
  // Volumes de dados montados (whitelist). Nunca inclui /, /flash, boot, overlay, aliases.
  std::vector<Volume> scan();
  // Overlay montado em /storage/roms (Merged Storage) na ultima varredura.
  bool mergedActive() const { return merged_; }

  static std::vector<MountEntry> parseMountinfo(const std::string& text);
  // Volumes equivalentes (mesma origem fisica ou raizes iguais). Re-le stat() das raizes.
  // requireDistinctDev=false so para testes (diretorios temporarios no mesmo filesystem).
  static bool equivalent(const Volume& a, const Volume& b, bool requireDistinctDev = true);

 private:
  DetectorConfig cfg_;
  bool merged_ = false;
};

FsKind fsKindFromName(const std::string& fstype);
// Tipo real do filesystem de um caminho (statfs); Other se desconhecido.
FsKind fsKindOfPath(const std::string& path);

}  // namespace rt
