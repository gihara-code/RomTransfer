#include "PartitionMounter.h"

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>

#include "StorageDetector.h"
#include "Util.h"

namespace rt {
namespace {

bool isDir(const std::string& p) {
  struct stat st;
  return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
bool exists(const std::string& p) {
  struct stat st;
  return lstat(p.c_str(), &st) == 0;
}
bool emptyDir(const std::string& p) {
  DIR* d = opendir(p.c_str());
  if (!d) return false;
  bool empty = true;
  while (auto* e = readdir(d))
    if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) { empty = false; break; }
  closedir(d);
  return empty;
}

// mmcblk1p1 -> mmcblk1 ; sda1 -> sda ; nvme0n1p2 -> nvme0n1 ; "" se o nome nao parece particao
std::string diskOf(const std::string& n) {
  size_t e = n.size();
  while (e > 0 && isdigit((unsigned char)n[e - 1])) --e;
  if (e == n.size() || e == 0) return "";
  bool pSuffix = n.compare(0, 6, "mmcblk") == 0 || n.compare(0, 4, "nvme") == 0;
  if (pSuffix) {
    if (n[e - 1] != 'p' || e < 2 || !isdigit((unsigned char)n[e - 2])) return "";
    return n.substr(0, e - 1);
  }
  if (n.compare(0, 2, "sd") == 0 || n.compare(0, 2, "vd") == 0) return n.substr(0, e);
  return "";
}

std::string baseName(const std::string& p) {
  size_t s = p.rfind('/');
  return s == std::string::npos ? p : p.substr(s + 1);
}

std::string labelOf(const std::string& labelDir, const std::string& dev) {
  DIR* d = opendir(labelDir.c_str());
  if (!d) return "";
  std::string found;
  while (auto* e = readdir(d)) {
    if (e->d_name[0] == '.') continue;
    char rp[PATH_MAX];
    std::string l = labelDir + "/" + e->d_name;
    if (realpath(l.c_str(), rp) && dev == rp) { found = e->d_name; break; }
  }
  closedir(d);
  // by-label escapa com \xNN; so mantemos rotulos simples
  return found.find('\\') == std::string::npos ? found : "";
}

}  // namespace

std::string PartitionMounter::sanitizeName(const std::string& s) {
  std::string o;
  for (unsigned char c : s) o += (isalnum(c) || c == '.' || c == '_' || c == '-') ? (char)c : '_';
  if (o.size() > 32) o.resize(32);
  while (!o.empty() && o[0] == '.') o.erase(0, 1);  // nunca "." / ".." / oculto
  return o;
}

std::string PartitionMounter::detectFs(const std::string& devPath) {
  int fd = open(devPath.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return "";
  unsigned char b[2048] = {0};
  ssize_t n = pread(fd, b, sizeof b, 0);
  close(fd);
  if (n < 1100) return "";  // pequeno demais para ter superbloco ext (1080) -> trata so FAT/exFAT/NTFS abaixo
  auto at = [&](size_t o, const char* s) { return memcmp(b + o, s, strlen(s)) == 0; };
  if (at(3, "EXFAT   ")) return "exfat";
  if (at(3, "NTFS    ")) return "ntfs";
  if (b[510] == 0x55 && b[511] == 0xAA && (at(82, "FAT32   ") || at(54, "FAT16   ") || at(54, "FAT12   "))) return "vfat";
  if (b[1080] == 0x53 && b[1081] == 0xEF) return "ext4";  // ext2/3/4 (o kernel monta como ext4)
  return "";
}

std::vector<MountCandidate> PartitionMounter::candidates() const {
  std::vector<MountCandidate> out;
  std::ifstream mf(cfg_.mountinfo);
  std::stringstream ms;
  ms << mf.rdbuf();
  auto mounts = StorageDetector::parseMountinfo(ms.str());

  std::set<std::string> mountedIds, mountedSrc, usedTargets, sysDisks;
  for (const auto& m : mounts) {
    mountedIds.insert(m.id);
    mountedSrc.insert(m.source);
    usedTargets.insert(m.mountPoint);
    // disco do sistema: nunca oferecer nada dele
    if (m.mountPoint == "/" || m.mountPoint == "/flash" || m.mountPoint == "/storage" || m.mountPoint == "/boot") {
      std::string d = diskOf(baseName(m.source));
      if (!d.empty()) sysDisks.insert(d);
    }
  }

  std::ifstream pf(cfg_.partitions);
  std::string line;
  while (std::getline(pf, line)) {
    std::istringstream ls(line);
    unsigned maj = 0, min = 0;
    unsigned long long blocks = 0;
    std::string name;
    if (!(ls >> maj >> min >> blocks >> name)) continue;  // cabecalho / linha vazia
    if (name.empty() || name.find('/') != std::string::npos) continue;
    std::string disk = diskOf(name);
    if (disk.empty() || sysDisks.count(disk)) continue;
    if (!exists(cfg_.sysRoot + "/class/block/" + name + "/partition")) continue;  // so particoes reais
    // eMMC de sistema/Android (como o automount do ROCKNIX): disco com boot0/boot1
    if (exists(cfg_.sysRoot + "/class/block/" + disk + "boot0") || exists(cfg_.sysRoot + "/class/block/" + disk + "boot1")) continue;
    uint64_t bytes = (uint64_t)blocks * 1024;
    if (bytes < cfg_.minBytes) continue;
    std::string dev = cfg_.devRoot + "/" + name;
    if (mountedIds.count(std::to_string(maj) + ":" + std::to_string(min)) || mountedSrc.count(dev)) continue;

    MountCandidate c;
    c.name = name;
    c.dev = dev;
    c.disk = disk;
    c.bytes = bytes;
    c.fstype = detectFs(dev);
    if (c.fstype.empty()) continue;
    c.label = labelOf(cfg_.labelDir, dev);
    std::string leaf = sanitizeName(c.label);
    if (leaf.empty()) leaf = name;
    std::string target = cfg_.mountBase + "/" + leaf;
    if (usedTargets.count(target) || (exists(target) && (!isDir(target) || !emptyDir(target))))
      target = cfg_.mountBase + "/" + leaf + "-" + name;
    if (usedTargets.count(target) || (exists(target) && !isDir(target))) continue;
    c.target = target;
    out.push_back(c);
  }
  return out;
}

bool PartitionMounter::mount(const MountCandidate& c, std::string& err) {
  // revalida: o cartao pode ter sido removido/montado desde que a lista foi montada
  bool ok = false;
  for (const auto& x : candidates())
    if (x.dev == c.dev && x.fstype == c.fstype && x.target == c.target) { ok = true; break; }
  if (!ok) { err = "a particao mudou ou ja esta montada"; return false; }
  struct stat ls;
  if (lstat(cfg_.mountBase.c_str(), &ls) != 0) {
    if (mkdir(cfg_.mountBase.c_str(), 0755) != 0 && errno != EEXIST) { err = std::string("mkdir ") + cfg_.mountBase + ": " + strerror(errno); return false; }
  } else if (S_ISLNK(ls.st_mode) || !S_ISDIR(ls.st_mode)) { err = cfg_.mountBase + " nao e um diretorio"; return false; }
  bool created = false;
  if (!exists(c.target)) {
    if (mkdir(c.target.c_str(), 0755) != 0) { err = std::string("mkdir: ") + strerror(errno); return false; }
    created = true;
  }
  const char* fst = c.fstype == "ntfs" ? "ntfs3" : c.fstype.c_str();
  unsigned long fl = MS_NOSUID | MS_NODEV | MS_NOATIME;
  int rc = -1;
  if (c.fstype == "vfat" || c.fstype == "exfat" || c.fstype == "ntfs")
    rc = ::mount(c.dev.c_str(), c.target.c_str(), fst, fl, "iocharset=utf8");
  if (rc != 0) rc = ::mount(c.dev.c_str(), c.target.c_str(), fst, fl, nullptr);  // sem opcoes (ou 2a tentativa)
  if (rc != 0) {
    err = std::string("mount ") + fst + ": " + strerror(errno);
    if (created) rmdir(c.target.c_str());
    logf("mount %s -> %s FALHOU: %s", c.dev.c_str(), c.target.c_str(), err.c_str());
    return false;
  }
  mounted_.push_back(c.target);
  created_.push_back(created);
  logf("mount %s (%s) -> %s", c.dev.c_str(), c.fstype.c_str(), c.target.c_str());
  return true;
}

int PartitionMounter::unmountAll() {
  int busy = 0;
  for (size_t i = mounted_.size(); i-- > 0;) {
    sync();
    int rc = -1;
    for (int t = 0; t < 10 && rc != 0; ++t) {
      rc = umount2(mounted_[i].c_str(), 0);
      if (rc != 0 && errno == EBUSY) usleep(200000);
      else if (rc != 0) break;
    }
    if (rc == 0) {
      logf("umount %s ok", mounted_[i].c_str());
      if (created_[i]) rmdir(mounted_[i].c_str());
    } else {
      logf("umount %s FALHOU: %s (deixado montado)", mounted_[i].c_str(), strerror(errno));
      ++busy;
    }
  }
  mounted_.clear();
  created_.clear();
  return busy;
}

}  // namespace rt
