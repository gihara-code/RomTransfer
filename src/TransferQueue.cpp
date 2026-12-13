#include "TransferQueue.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cerrno>
#include <cstring>
#include <set>

#include "StorageDetector.h"
#include "Util.h"

namespace rt {

static double nowSec() {
  using namespace std::chrono;
  return duration<double>(steady_clock::now().time_since_epoch()).count();
}

TransferQueue::~TransferQueue() {
  cancel_ = true;
  join();
}

namespace {
struct Walker {
  int rootFd;
  dev_t dev;
  FsKind dstFs;
  std::vector<PlanFile>* out;
  std::set<std::string>* seen;
  uint32_t* ignored;
  std::vector<std::string>* warnings;
  std::vector<std::string>* dirs = nullptr;
  std::set<std::string>* seenDirs = nullptr;
  const SelItem* item = nullptr;  // item em andamento (flags/filtro)

  void add(const std::string& rel, uint64_t size) {
    if (seen->insert(rel).second) out->push_back({rel, size, false});
  }
  void addDir(const std::string& rel) {
    if (dirs && seenDirs->insert(rel).second) dirs->push_back(rel);
  }

  void walkDir(int dirFd, const std::string& rel, int depth) {
    if (depth > 32) { warnings->push_back("profundidade excedida: " + rel); close(dirFd); return; }
    DIR* d = fdopendir(dirFd);
    if (!d) { close(dirFd); return; }
    const bool full = item && item->fullTree;
    std::vector<std::string> names;
    while (auto* e = readdir(d)) {
      const char* nm = e->d_name;
      if (!strcmp(nm, ".") || !strcmp(nm, "..")) continue;
      if (nm[0] == '.' && !full) continue;  // ocultos (ports precisam deles: .installed, .config...)
      size_t ln = strlen(nm), ls = strlen(kTempSuffix);
      if (full && ln >= ls && !strcmp(nm + ln - ls, kTempSuffix)) continue;  // temporarios de copias interrompidas
      names.push_back(nm);
    }
    int fd = dirfd(d);
    std::sort(names.begin(), names.end());
    for (const auto& n : names) {
      std::string r = rel + "/" + n;
      struct stat st;
      if (fstatat(fd, n.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
      if (item && item->filter && !item->filter(r, S_ISDIR(st.st_mode))) continue;
      if (S_ISREG(st.st_mode)) add(r, (uint64_t)st.st_size);
      else if (S_ISDIR(st.st_mode)) {
        if (st.st_dev != dev) { ++*ignored; warnings->push_back("outro filesystem ignorado: " + r); continue; }
        int sub = openat(fd, n.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (sub >= 0) {
          if (full) addDir(r);
          walkDir(sub, r, depth + 1);
        }
      } else { ++*ignored; warnings->push_back("ignorado (symlink/especial): " + r); }
    }
    closedir(d);
  }

  void walkItem(const std::string& rel) {
    if (!validRelPath(rel, FsKind::Ext4)) { ++*ignored; warnings->push_back("caminho invalido: " + rel); return; }
    auto parts = splitPath(rel);
    int cur = dup(rootFd);
    for (size_t i = 0; i + 1 < parts.size(); ++i) {
      int n = openat(cur, parts[i].c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      close(cur);
      if (n < 0) { ++*ignored; warnings->push_back("inacessivel: " + rel); return; }
      cur = n;
    }
    struct stat st;
    if (fstatat(cur, parts.back().c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) { close(cur); return; }
    if (S_ISREG(st.st_mode)) add(rel, (uint64_t)st.st_size);
    else if (S_ISDIR(st.st_mode)) {
      int sub = openat(cur, parts.back().c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      if (sub >= 0) {
        if (item && item->fullTree) addDir(rel);
        walkDir(sub, rel, 0);
      }
    } else { ++*ignored; warnings->push_back("ignorado (symlink/especial): " + rel); }
    close(cur);
  }
};
}  // namespace

Plan TransferQueue::plan(const Volume& src, const Volume& dst, const std::vector<SelItem>& sel) const {
  Plan p;
  if (sel.empty()) { p.error = "Nada selecionado"; return p; }
  if (StorageDetector::equivalent(src, dst, cfg_.requireDistinctDev)) {
    p.error = "Origem e destino sao o mesmo volume";
    return p;
  }
  if (dst.readOnly) { p.error = "Destino somente leitura"; return p; }

  struct stat st;
  int srcFd = CopyEngine::openRoot(src.romsRoot);
  if (srcFd < 0) { p.error = "Pasta de ROMs da origem inacessivel"; return p; }
  struct stat rs;
  fstat(srcFd, &rs);

  std::set<std::string> seen, seenDirs;
  Walker w{srcFd, rs.st_dev, dst.fs, &p.files, &seen, &p.ignored, &p.warnings};
  w.dirs = &p.dirs;
  w.seenDirs = &seenDirs;
  for (const auto& it : sel) {
    w.item = &it;
    w.walkItem(it.relPath);
    for (const auto& e : it.extra) w.walkItem(e);
    for (const auto& m : it.mkdirs) {
      if (validRelPath(m, FsKind::Ext4)) w.addDir(m);
      else { ++p.ignored; p.warnings.push_back("pasta invalida ignorada: " + m); }
    }
  }
  close(srcFd);
  if (p.files.empty() && p.dirs.empty()) { p.error = "Nenhum arquivo copiavel na selecao"; return p; }
  // pastas com nome invalido no destino nao sao criadas (os arquivos dentro delas caem em "bad")
  {
    std::vector<std::string> okDirs;
    for (auto& d : p.dirs) if (validRelPath(d, dst.fs)) okDirs.push_back(d);
    p.dirs.swap(okDirs);
  }

  // destino
  bool rootExists = stat(dst.romsRoot.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
  std::string probe = rootExists ? dst.romsRoot : dst.mountPoint;
  if (!rootExists) {
    p.createDstRoot = true;
    p.warnings.push_back("Pasta de ROMs do destino sera criada");
  }
  if (access(probe.c_str(), W_OK | X_OK) != 0) { p.error = "Sem permissao de escrita no destino"; return p; }

  struct statvfs sv;
  uint64_t avail = 0, total = 0, bsz = 4096;
  if (statvfs(probe.c_str(), &sv) == 0) {
    avail = (uint64_t)sv.f_bavail * sv.f_frsize;
    total = (uint64_t)sv.f_blocks * sv.f_frsize;
    bsz = std::max<uint64_t>(4096, sv.f_bsize ? sv.f_bsize : 4096);  // cluster FAT pode ser 32-128 KiB
  }
  if (cfg_.copy.availFn) {
    int fd = open(probe.c_str(), O_RDONLY | O_DIRECTORY);
    avail = cfg_.copy.availFn(fd);
    if (fd >= 0) close(fd);
  }
  uint64_t need = 0;
  for (auto& f : p.files) {
    struct stat ds;
    std::string full = dst.romsRoot + "/" + f.rel;
    if (rootExists && lstat(full.c_str(), &ds) == 0) {
      f.exists = true;
      if (!S_ISREG(ds.st_mode) || (uint64_t)ds.st_size != f.size) { f.conflict = true; ++p.conflicts; }
      ++p.existingCount;
      p.existingBytes += f.size;
      continue;
    }
    if (!validRelPath(f.rel, dst.fs)) { f.bad = true; ++p.badNames; continue; }
    if (dst.fs == FsKind::Vfat && f.size > kFatMaxFile) { f.tooBig = true; ++p.tooBigForFat; continue; }
    p.totalBytes += f.size;
    need += (f.size + bsz - 1) / bsz * bsz;
  }
  uint64_t reserve = std::max<uint64_t>(cfg_.reserveMin, total / 100);
  p.needBytes = need + reserve;
  p.dstAvail = avail;
  if (need + reserve > avail) {
    p.error = "Espaco insuficiente: precisa " + humanBytes(need + reserve) + ", livre " + humanBytes(avail);
    return p;
  }
  if (p.conflicts)
    p.warnings.push_back(std::to_string(p.conflicts) + " arquivo(s) ja existem no destino com tamanho diferente: serao mantidos (nada e sobrescrito)");
  if (p.tooBigForFat)
    p.warnings.push_back(std::to_string(p.tooBigForFat) + " arquivo(s) > 4 GiB nao cabem em FAT32 e serao pulados");
  if (p.badNames)
    p.warnings.push_back(std::to_string(p.badNames) + " arquivo(s) com nome invalido para " + fsName(dst.fs) + " serao pulados");
  p.ok = true;
  return p;
}

bool TransferQueue::start(const Volume& src, const Volume& dst, const Plan& plan) {
  if (!plan.ok || running_.exchange(true)) return false;
  join();
  cancel_ = false;
  doneBytes_ = 0;
  curBytes_ = 0;
  {
    std::lock_guard<std::mutex> l(mu_);
    snap_ = Snapshot();
    snap_.state = QState::Running;
    snap_.bytesTotal = plan.totalBytes;
    snap_.filesTotal = (uint32_t)plan.files.size();
    t0_ = lastT_ = nowSec();
    lastB_ = 0;
    ema_ = 0;
  }
  th_ = std::thread(&TransferQueue::worker, this, src, dst, plan);
  return true;
}

void TransferQueue::join() {
  if (th_.joinable()) th_.join();
}

// Abre a pasta de ROMs do volume descendo do mountPoint por fd com O_NOFOLLOW, exigindo o mesmo st_dev
// do volume detectado (cartao removido => outro st_dev). create=true cria os niveis que faltam.
static int openVolumeRoot(const Volume& v, bool create, std::string* err) {
  const std::string& base = v.mountPoint;
  if (v.romsRoot.size() <= base.size() + 1 || v.romsRoot.compare(0, base.size() + 1, base + "/") != 0) {
    *err = "pasta de ROMs fora do ponto de montagem";
    return -1;
  }
  int cur = open(base.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (cur < 0) { *err = std::string("abrir volume: ") + strerror(errno); return -1; }
  struct stat st;
  fstat(cur, &st);
  if (v.dev && st.st_dev != v.dev) { close(cur); *err = "o volume mudou (cartao removido?)"; return -1; }
  dev_t dev = st.st_dev;
  for (const auto& c : splitPath(v.romsRoot.substr(base.size() + 1))) {
    if (c.empty()) continue;
    if (create && mkdirat(cur, c.c_str(), 0755) == 0) fsync(cur);
    int n = openat(cur, c.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    int e = errno;
    close(cur);
    if (n < 0) { *err = c + ": " + strerror(e); return -1; }
    cur = n;
    fstat(cur, &st);
    if (st.st_dev != dev) { close(cur); *err = "pasta em outro filesystem: " + c; return -1; }
  }
  return cur;
}

// Remove temporarios .rtp-<pid>-<n>.rt-part de execucoes anteriores mortas, so nos diretorios do plano.
static uint32_t cleanOrphans(int rootFd, const Plan& plan) {
  std::set<std::string> dirs(plan.dirs.begin(), plan.dirs.end());
  for (const auto& f : plan.files) {
    size_t i = f.rel.rfind('/');
    dirs.insert(i == std::string::npos ? "" : f.rel.substr(0, i));
  }
  uint32_t removed = 0;
  for (const auto& d : dirs) {
    int cur = dup(rootFd);
    bool ok = true;
    if (!d.empty())
      for (const auto& c : splitPath(d)) {
        int n = openat(cur, c.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        close(cur);
        if (n < 0) { ok = false; cur = -1; break; }
        cur = n;
      }
    if (!ok) continue;
    DIR* dd = fdopendir(cur);
    if (!dd) { close(cur); continue; }
    std::vector<std::string> kill_;
    while (auto* e = readdir(dd)) {
      int pid = 0; unsigned n = 0; char tail[16] = {0};
      if (sscanf(e->d_name, ".rtp-%d-%u%15s", &pid, &n, tail) == 3 && std::string(tail) == kTempSuffix && pid > 0 &&
          pid != (int)getpid() && kill(pid, 0) != 0 && errno == ESRCH)
        kill_.push_back(e->d_name);
    }
    for (const auto& k : kill_)
      if (unlinkat(dirfd(dd), k.c_str(), 0) == 0) { ++removed; logf("temporario orfao removido: %s/%s", d.c_str(), k.c_str()); }
    closedir(dd);
  }
  return removed;
}

void TransferQueue::worker(Volume src, Volume dst, Plan plan) {
  QState final = QState::Done;
  auto pushErr = [&](const std::string& s) {
    std::lock_guard<std::mutex> l(mu_);
    if (snap_.errors.size() >= 100) snap_.errors.erase(snap_.errors.begin());
    snap_.errors.push_back(s);
  };
  int srcFd = -1, dstFd = -1;
  std::string err;
  dstFd = openVolumeRoot(dst, plan.createDstRoot, &err);
  if (dstFd < 0) { pushErr("Destino: " + err); final = QState::Aborted; }
  if (final == QState::Done) {
    srcFd = openVolumeRoot(src, false, &err);
    if (srcFd < 0) { pushErr("Origem: " + err); final = QState::Aborted; }
  }
  if (final == QState::Done) {
    struct stat a, b;
    fstat(srcFd, &a);
    fstat(dstFd, &b);
    if ((a.st_dev == b.st_dev && a.st_ino == b.st_ino) || (cfg_.requireDistinctDev && a.st_dev == b.st_dev)) {
      pushErr("Origem e destino sao o mesmo volume");
      final = QState::Aborted;
    }
  }
  if (final == QState::Done) {
    uint32_t n = cleanOrphans(dstFd, plan);
    if (n) pushErr(std::to_string(n) + " temporario(s) orfao(s) de execucao anterior removido(s)");
  }
  uint64_t reserve = std::max<uint64_t>(cfg_.reserveMin, dst.total / 100);
  CopyOptions opt = cfg_.copy;
  opt.reserve = std::max(opt.reserve, reserve);
  opt.onBytes = [&](uint64_t b) {
    curBytes_ = b;
    if (cfg_.copy.onBytes) cfg_.copy.onBytes(b);
  };

  // pastas dos ports (inclui vazias, ex. savedata/ que o launcher monta com bind)
  for (const auto& d : plan.dirs) {
    if (final != QState::Done) break;
    if (cancel_) { final = QState::Canceled; break; }
    std::string detail;
    CopyResult r = CopyEngine::ensureDir(dstFd, d, dst.fs, &detail);
    if (r == CopyResult::Copied) continue;
    pushErr(d + ": pasta nao criada: " + resultText(r) + (detail.empty() ? "" : " - " + detail));
    if (r == CopyResult::NoSpace || r == CopyResult::ReadOnly) final = QState::Aborted;
  }

  int ioStreak = 0;
  for (const auto& f : plan.files) {
    if (final != QState::Done) break;
    if (cancel_) { final = QState::Canceled; break; }
    {
      std::lock_guard<std::mutex> l(mu_);
      snap_.current = f.rel;
    }
    if (f.exists || f.tooBig || f.bad) {
      {
        std::lock_guard<std::mutex> l(mu_);
        if (f.exists) ++snap_.skipped; else ++snap_.failed;
        ++snap_.filesDone;
      }
      if (f.tooBig) pushErr(f.rel + ": maior que 4 GiB (FAT32), pulado");
      if (f.bad) pushErr(f.rel + ": nome invalido para o destino, pulado");
      continue;
    }
    if (cfg_.onFileStart) cfg_.onFileStart(f.rel);
    curBytes_ = 0;
    std::string detail;
    CopyResult r = CopyEngine::copyFile(srcFd, dstFd, f.rel, dst.fs, cancel_, opt, &detail);
    curBytes_ = 0;
    doneBytes_ += f.size;
    {
      std::lock_guard<std::mutex> l(mu_);
      ++snap_.filesDone;
      switch (r) {
        case CopyResult::Copied: ++snap_.copied; break;
        case CopyResult::SkippedExists:
        case CopyResult::SkippedDiffers: ++snap_.skipped; break;
        case CopyResult::Canceled: break;
        default: ++snap_.failed; break;
      }
    }
    if (r == CopyResult::SkippedDiffers) pushErr(f.rel + ": ja existe e difere (mantido): " + detail);
    if (r == CopyResult::Canceled) { final = QState::Canceled; break; }
    if (r != CopyResult::Copied && r != CopyResult::SkippedExists && r != CopyResult::SkippedDiffers) {
      pushErr(f.rel + ": " + resultText(r) + (detail.empty() ? "" : " - " + detail));
      logf("falha %s: %s %s", f.rel.c_str(), resultText(r), detail.c_str());
    }
    if (r == CopyResult::NoSpace || r == CopyResult::ReadOnly) { final = QState::Aborted; break; }
    if (r == CopyResult::IoError) {
      if (++ioStreak >= 5) { pushErr("Muitos erros de E/S seguidos; abortado (cartao removido?)"); final = QState::Aborted; }
    } else ioStreak = 0;
  }
  if (srcFd >= 0) close(srcFd);
  if (dstFd >= 0) close(dstFd);
  {
    std::lock_guard<std::mutex> l(mu_);
    snap_.state = final;
    lastT_ = nowSec();
    snap_.bytesDone = final == QState::Done ? plan.totalBytes : doneBytes_.load();
    snap_.current.clear();
  }
  running_ = false;
}

Snapshot TransferQueue::snapshot() {
  std::lock_guard<std::mutex> l(mu_);
  Snapshot s = snap_;
  if (s.state == QState::Running) {
    s.bytesDone = std::min(doneBytes_.load() + curBytes_.load(), s.bytesTotal);
    double t = nowSec();
    s.elapsed = t - t0_;
    if (t - lastT_ >= 0.5) {
      double inst = ((double)s.bytesDone - lastB_) / (t - lastT_);
      ema_ = ema_ == 0 ? inst : ema_ * 0.7 + inst * 0.3;
      lastT_ = t;
      lastB_ = (double)s.bytesDone;
    }
    s.speed = ema_;
  } else {
    s.elapsed = lastT_ - t0_;
    if (s.elapsed > 0) s.speed = (double)s.bytesDone / s.elapsed;
  }
  return s;
}

}  // namespace rt
