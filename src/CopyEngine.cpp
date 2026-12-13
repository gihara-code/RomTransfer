#include "CopyEngine.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <vector>

#include "Util.h"

#ifndef RENAME_NOREPLACE
#define RENAME_NOREPLACE (1 << 0)
#endif

namespace rt {

const char* resultText(CopyResult r) {
  switch (r) {
    case CopyResult::Copied: return "copiado";
    case CopyResult::SkippedExists: return "ja existe";
    case CopyResult::SkippedDiffers: return "existe (tamanho diferente)";
    case CopyResult::NoSpace: return "sem espaco";
    case CopyResult::TooBigForFat: return "maior que 4 GiB (FAT)";
    case CopyResult::BadName: return "nome invalido no destino";
    case CopyResult::Unsafe: return "inseguro (symlink/especial)";
    case CopyResult::PermissionDenied: return "sem permissao";
    case CopyResult::IoError: return "erro de E/S";
    case CopyResult::ReadOnly: return "destino ficou somente leitura";
    case CopyResult::Canceled: return "cancelado";
  }
  return "?";
}

int CopyEngine::openRoot(const std::string& path) {
  return open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
}

static CopyResult mapErrno(int e) {
  if (e == ENOSPC || e == EDQUOT || e == EFBIG) return CopyResult::NoSpace;
  if (e == EROFS) return CopyResult::ReadOnly;
  if (e == EACCES || e == EPERM) return CopyResult::PermissionDenied;
  if (e == ELOOP || e == ENOTDIR) return CopyResult::Unsafe;
  if (e == EINVAL || e == EILSEQ || e == ENAMETOOLONG) return CopyResult::BadName;
  return CopyResult::IoError;
}

// Garante rel (diretorio) sob dstRoot, descendo com O_NOFOLLOW. Copied = existe/criado.
CopyResult CopyEngine::ensureDir(int dstRoot, const std::string& rel, FsKind dstFs, std::string* detail) {
  auto fail = [&](CopyResult r, const std::string& d) {
    if (detail) *detail = d;
    return r;
  };
  if (!validRelPath(rel, FsKind::Ext4)) return fail(CopyResult::Unsafe, "caminho invalido");
  if (!validRelPath(rel, dstFs)) return fail(CopyResult::BadName, "caracteres invalidos para " + std::string(fsName(dstFs)));
  int cur = dup(dstRoot);
  if (cur < 0) return fail(CopyResult::IoError, strerror(errno));
  for (const auto& p : splitPath(rel)) {
    if (mkdirat(cur, p.c_str(), 0755) == 0) fsync(cur);
    else if (errno != EEXIST) { int e = errno; close(cur); return fail(mapErrno(e), "mkdir " + p + ": " + strerror(e)); }
    int n = openat(cur, p.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    int e = errno;
    close(cur);
    if (n < 0) return fail(mapErrno(e), "destino: " + p + ": " + strerror(e));
    cur = n;
  }
  close(cur);
  return CopyResult::Copied;
}

static bool writeAll(int fd, const char* p, size_t n, int* err) {
  while (n) {
    ssize_t w = write(fd, p, n);
    if (w < 0) {
      if (errno == EINTR) continue;
      *err = errno;
      return false;
    }
    p += w;
    n -= (size_t)w;
  }
  return true;
}

// Publica tmp como final SEM sobrescrever. Retorna 0, EEXIST, ou outro errno.
static int publishNoReplace(int dirfd, const char* tmp, const char* fin) {
  if (syscall(SYS_renameat2, dirfd, tmp, dirfd, fin, RENAME_NOREPLACE) == 0) return 0;
  int e = errno;
  if (e == EEXIST) return EEXIST;
  if (e != EINVAL && e != ENOSYS && e != ENOTSUP && e != EOPNOTSUPP) return e;
  if (linkat(dirfd, tmp, dirfd, fin, 0) == 0) {
    unlinkat(dirfd, tmp, 0);
    return 0;
  }
  e = errno;
  if (e == EEXIST) return EEXIST;
  if (e != EPERM && e != EINVAL && e != ENOTSUP && e != EOPNOTSUPP && e != EMLINK) return e;
  // FAT/exFAT: sem hardlink. Janela TOCTOU aceita: somos o unico escritor.
  struct stat st;
  if (fstatat(dirfd, fin, &st, AT_SYMLINK_NOFOLLOW) == 0) return EEXIST;
  if (renameat(dirfd, tmp, dirfd, fin) == 0) return 0;
  return errno;
}

static std::atomic<unsigned> g_tmpCounter{0};

CopyResult CopyEngine::copyFile(int srcRoot, int dstRoot, const std::string& rel, FsKind dstFs,
                                const std::atomic<bool>& cancel, const CopyOptions& opt, std::string* detail) {
  auto fail = [&](CopyResult r, const std::string& d) {
    if (detail) *detail = d;
    return r;
  };
  if (!validRelPath(rel, FsKind::Ext4)) return fail(CopyResult::Unsafe, "caminho invalido");
  if (!validRelPath(rel, dstFs)) return fail(CopyResult::BadName, "caracteres invalidos para " + std::string(fsName(dstFs)));
  if (cancel.load()) return CopyResult::Canceled;

  std::vector<std::string> parts = splitPath(rel);
  std::string leaf = parts.back();
  parts.pop_back();

  // --- origem: desce com O_NOFOLLOW ---
  int sdir = dup(srcRoot);
  if (sdir < 0) return fail(CopyResult::IoError, strerror(errno));
  for (const auto& p : parts) {
    int n = openat(sdir, p.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    int e = errno;
    close(sdir);
    if (n < 0) return fail(e == ENOENT ? CopyResult::IoError : mapErrno(e), "origem: " + p + ": " + strerror(e));
    sdir = n;
  }
  struct stat lst;
  if (fstatat(sdir, leaf.c_str(), &lst, AT_SYMLINK_NOFOLLOW) != 0) {
    int e = errno; close(sdir);
    return fail(CopyResult::IoError, std::string("origem: ") + strerror(e));
  }
  if (!S_ISREG(lst.st_mode)) { close(sdir); return fail(CopyResult::Unsafe, "origem nao e arquivo regular"); }
  int sfd = openat(sdir, leaf.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
  int se = errno;
  close(sdir);
  if (sfd < 0) return fail(mapErrno(se), std::string("abrir origem: ") + strerror(se));
  struct stat sst;
  if (fstat(sfd, &sst) != 0 || !S_ISREG(sst.st_mode)) { close(sfd); return fail(CopyResult::Unsafe, "origem nao regular"); }
  const uint64_t size = (uint64_t)sst.st_size;

  if (dstFs == FsKind::Vfat && size > kFatMaxFile) {
    close(sfd);
    return fail(CopyResult::TooBigForFat, humanBytes(size));
  }

  // --- destino: cria/desce diretorios ---
  int ddir = dup(dstRoot);
  if (ddir < 0) { close(sfd); return fail(CopyResult::IoError, strerror(errno)); }
  for (const auto& p : parts) {
    if (mkdirat(ddir, p.c_str(), 0755) == 0) fsync(ddir);  // diretorio novo: persiste a entrada no pai
    else if (errno != EEXIST) {
      int e = errno; close(ddir); close(sfd);
      return fail(mapErrno(e), "mkdir " + p + ": " + strerror(e));
    }
    int n = openat(ddir, p.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    int e = errno;
    close(ddir);
    if (n < 0) { close(sfd); return fail(mapErrno(e), "destino: " + p + ": " + strerror(e)); }
    ddir = n;
  }
  auto done = [&](CopyResult r, const std::string& d) { close(ddir); close(sfd); return fail(r, d); };

  struct stat dst;
  if (fstatat(ddir, leaf.c_str(), &dst, AT_SYMLINK_NOFOLLOW) == 0) {
    if (!S_ISREG(dst.st_mode)) return done(CopyResult::SkippedDiffers, "destino existe e nao e arquivo regular");
    if ((uint64_t)dst.st_size == size) return done(CopyResult::SkippedExists, "");
    return done(CopyResult::SkippedDiffers, "destino: " + humanBytes((uint64_t)dst.st_size) + " / origem: " + humanBytes(size));
  }

  uint64_t avail;
  if (opt.availFn) avail = opt.availFn(ddir);
  else {
    struct statvfs sv;
    avail = fstatvfs(ddir, &sv) == 0 ? (uint64_t)sv.f_bavail * sv.f_frsize : UINT64_MAX;
  }
  if (avail < size + opt.reserve) return done(CopyResult::NoSpace, "livre " + humanBytes(avail) + ", precisa " + humanBytes(size));

  // --- arquivo temporario no diretorio final ---
  char tmp[64];
  snprintf(tmp, sizeof tmp, ".rtp-%d-%u%s", (int)getpid(), g_tmpCounter.fetch_add(1), kTempSuffix);
  int tfd = openat(ddir, tmp, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
  if (tfd < 0) { int e = errno; return done(mapErrno(e), std::string("criar temp: ") + strerror(e)); }

  auto abort_ = [&](CopyResult r, const std::string& d) {
    close(tfd);
    unlinkat(ddir, tmp, 0);
    return done(r, d);
  };

  std::vector<char> buf(opt.chunk ? opt.chunk : (1u << 20));
  uint64_t copied = 0, sinceSync = 0;
  uint32_t crc = 0;
  for (;;) {
    if (cancel.load()) return abort_(CopyResult::Canceled, "");
    ssize_t r = read(sfd, buf.data(), buf.size());
    if (r < 0) {
      if (errno == EINTR) continue;
      if (errno == EAGAIN) { usleep(1000); continue; }
      int e = errno;
      return abort_(CopyResult::IoError, std::string("leitura: ") + strerror(e));
    }
    if (r == 0) break;
    int we = 0;
    if (!writeAll(tfd, buf.data(), (size_t)r, &we)) return abort_(mapErrno(we), std::string("escrita: ") + strerror(we));
    if (opt.verify) crc = crc32Update(crc, buf.data(), (size_t)r);
    copied += (uint64_t)r;
    sinceSync += (uint64_t)r;
    if (sinceSync >= (16u << 20)) { fdatasync(tfd); sinceSync = 0; }
    if (opt.onBytes) opt.onBytes(copied);
  }
  if (cancel.load()) return abort_(CopyResult::Canceled, "");
  struct stat fin;
  if (fstat(sfd, &fin) != 0 || (uint64_t)fin.st_size != copied || copied != size)
    return abort_(CopyResult::IoError, "origem mudou durante a copia");
  struct timespec ts[2] = {sst.st_atim, sst.st_mtim};
  futimens(tfd, ts);  // melhor esforco (antes do fsync para persistir junto)
  // Permissoes (bit de execucao de launchers/binarios de ports) so onde o FS as suporta; sem setuid/setgid/sticky.
  if (!isFatLike(dstFs)) fchmod(tfd, sst.st_mode & 0777);
  if (fsync(tfd) != 0) { int e = errno; return abort_(mapErrno(e), std::string("fsync: ") + strerror(e)); }
  if (opt.verify) {
    posix_fadvise(tfd, 0, 0, POSIX_FADV_DONTNEED);
    if (lseek(tfd, 0, SEEK_SET) != 0) return abort_(CopyResult::IoError, "verificacao: lseek");
    uint32_t c2 = 0;
    uint64_t got = 0;
    for (;;) {
      if (cancel.load()) return abort_(CopyResult::Canceled, "");
      ssize_t r = read(tfd, buf.data(), buf.size());
      if (r < 0) { if (errno == EINTR) continue; return abort_(CopyResult::IoError, std::string("verificacao: ") + strerror(errno)); }
      if (r == 0) break;
      c2 = crc32Update(c2, buf.data(), (size_t)r);
      got += (uint64_t)r;
    }
    if (got != copied || c2 != crc) return abort_(CopyResult::IoError, "verificacao CRC32 falhou (cartao com defeito?)");
  }
  if (close(tfd) != 0) { int e = errno; unlinkat(ddir, tmp, 0); return done(mapErrno(e), std::string("close: ") + strerror(e)); }
  tfd = -1;

  int pe = publishNoReplace(ddir, tmp, leaf.c_str());
  if (pe == EEXIST) { unlinkat(ddir, tmp, 0); return done(CopyResult::SkippedExists, ""); }
  if (pe != 0) { unlinkat(ddir, tmp, 0); return done(mapErrno(pe), std::string("publicar: ") + strerror(pe)); }
  fsync(ddir);
  return done(CopyResult::Copied, "");
}

}  // namespace rt
