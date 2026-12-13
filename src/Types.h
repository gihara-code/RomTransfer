// Tipos compartilhados do nucleo (sem SDL).
#pragma once
#include <sys/types.h>

#include <cstdint>
#include <string>

namespace rt {

enum class Media { MicroSD, eMMC, UFS, USB, Unknown };
enum class FsKind { Vfat, Exfat, Ext4, Ntfs, Btrfs, Other };

inline bool isFatLike(FsKind f) { return f == FsKind::Vfat || f == FsKind::Exfat || f == FsKind::Ntfs; }

struct Volume {
  std::string id;          // "maj:min" (vazio em volumes montados a mao)
  std::string label;       // texto para a UI
  std::string mountPoint;  // ponto de montagem real (nunca /storage/roms)
  std::string romsRoot;    // diretorio de ROMs real deste volume
  std::string source;      // /dev/... (informativo)
  Media media = Media::Unknown;
  FsKind fs = FsKind::Other;
  uint64_t total = 0;
  uint64_t avail = 0;
  dev_t dev = 0;           // st_dev do mountPoint na deteccao (0 = nao verificar)
  bool readOnly = false;
  bool hasRoms = false;        // romsRoot existe
  bool isStorage = false;      // e o /storage do ROCKNIX ("Interno")
};

const char* mediaName(Media m);
const char* fsName(FsKind f);

}  // namespace rt
