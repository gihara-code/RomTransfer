#pragma once
#include <atomic>
#include <functional>
#include <string>

#include "Types.h"

namespace rt {

enum class CopyResult {
  Copied,
  SkippedExists,    // destino ja tem o arquivo (mesmo tamanho)
  SkippedDiffers,   // destino ja tem arquivo com tamanho diferente (nunca sobrescreve)
  NoSpace,
  TooBigForFat,
  BadName,
  Unsafe,           // symlink, nao-regular, travessia
  PermissionDenied,
  IoError,
  ReadOnly,         // FS remontado somente leitura: aborta a fila
  Canceled
};
const char* resultText(CopyResult r);

struct CopyOptions {
  size_t chunk = 1u << 20;
  uint64_t reserve = 0;  // folga exigida alem do tamanho do arquivo
  bool verify = false;   // CRC32 da origem vs releitura do temporario antes de publicar
  // Chamado a cada chunk com bytes ja copiados do arquivo atual.
  std::function<void(uint64_t)> onBytes;
  // Espaco livre do destino (padrao: fstatvfs). Injetavel em testes.
  std::function<uint64_t(int dstDirFd)> availFn;
};

class CopyEngine {
 public:
  // Abre uma raiz de diretorios (O_NOFOLLOW). create=true cria so o ultimo nivel. -1 em erro.
  static int openRoot(const std::string& path);
  // Cria (se faltar) o diretorio rel sob dstRoot sem seguir symlinks; Copied = existe. Nunca apaga nada.
  static CopyResult ensureDir(int dstRootFd, const std::string& rel, FsKind dstFs, std::string* detail = nullptr);
  // Copia rel (relativo as raizes) sem nunca sobrescrever. Cria diretorios de destino.
  static CopyResult copyFile(int srcRootFd, int dstRootFd, const std::string& rel, FsKind dstFs,
                             const std::atomic<bool>& cancel, const CopyOptions& opt, std::string* detail = nullptr);
};

}  // namespace rt
