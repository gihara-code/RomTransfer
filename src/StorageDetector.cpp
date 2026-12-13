#include "StorageDetector.h"

#include <dirent.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <fstream>
#include <map>
#include <sstream>

#include "Util.h"

namespace rt {

const char* mediaName(Media m) {
  switch (m) {
    case Media::MicroSD: return "microSD";
    case Media::eMMC: return "eMMC";
    case Media::UFS: return "UFS";
    case Media::USB: return "USB";
    default: return "?";
  }
}
const char* fsName(FsKind f) {
  switch (f) {
    case FsKind::Vfat: return "FAT32";
    case FsKind::Exfat: return "exFAT";
    case FsKind::Ext4: return "ext4";
    case FsKind::Ntfs: return "NTFS";
    case FsKind::Btrfs: return "btrfs";
    default: return "?";
  }
}

FsKind fsKindFromName(const std::string& t) {
  if (t == "vfat" || t == "msdos") return FsKind::Vfat;
  if (t == "exfat") return FsKind::Exfat;
  if (t == "ext4" || t == "ext3" || t == "ext2") return FsKind::Ext4;
  if (t == "ntfs" || t == "ntfs3" || t == "fuseblk.ntfs") return FsKind::Ntfs;
  if (t == "btrfs") return FsKind::Btrfs;
  return FsKind::Other;
}

FsKind fsKindOfPath(const std::string& path) {
  struct statfs s;
  if (statfs(path.c_str(), &s) != 0) return FsKind::Other;
  switch ((unsigned long)s.f_type) {
    case 0x4d44: return FsKind::Vfat;
    case 0x2011BAB0: return FsKind::Exfat;
    case 0xEF53: return FsKind::Ext4;
    case 0x7366746e:
    case 0x5346544e: return FsKind::Ntfs;
    case 0x9123683E: return FsKind::Btrfs;
    default: return FsKind::Other;
  }
}

static std::string unescapeOctal(const std::string& s) {
  std::string o;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 3 < s.size() + 0 && isdigit((unsigned char)s[i + 1]) && isdigit((unsigned char)s[i + 2]) &&
        isdigit((unsigned char)s[i + 3])) {
      o += (char)(((s[i + 1] - '0') << 6) | ((s[i + 2] - '0') << 3) | (s[i + 3] - '0'));
      i += 3;
    } else o += s[i];
  }
  return o;
}

std::vector<MountEntry> StorageDetector::parseMountinfo(const std::string& text) {
  std::vector<MountEntry> out;
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    std::istringstream ls(line);
    std::vector<std::string> f;
    std::string t;
    while (ls >> t) f.push_back(t);
    size_t dash = 0;
    for (size_t i = 6; i < f.size(); ++i)
      if (f[i] == "-") { dash = i; break; }
    if (!dash || dash + 2 >= f.size() + 0 || f.size() < 10) continue;
    MountEntry m;
    m.id = f[2];
    m.root = unescapeOctal(f[3]);
    m.mountPoint = unescapeOctal(f[4]);
    m.ro = f[5].compare(0, 2, "ro") == 0;
    m.fstype = f[dash + 1];
    m.source = unescapeOctal(f[dash + 2]);
    out.push_back(m);
  }
  return out;
}

static std::string readFirstLine(const std::string& p) {
  std::ifstream f(p);
  std::string s;
  std::getline(f, s);
  return s;
}

// Classifica a midia pelo caminho real em /sys/dev/block/MAJ:MIN.
static Media classify(const std::string& sysRoot, const std::string& id) {
  char rp[PATH_MAX];
  std::string link = sysRoot + "/dev/block/" + id;
  if (!realpath(link.c_str(), rp)) return Media::Unknown;
  std::string p = rp;
  size_t b = p.find("/block/");
  if (b == std::string::npos) return Media::Unknown;
  size_t s = b + 7, e = p.find('/', s);
  std::string disk = p.substr(s, e == std::string::npos ? std::string::npos : e - s);
  std::string diskDir = p.substr(0, s) + disk;
  std::string type = readFirstLine(diskDir + "/device/type");
  if (type == "SD") return Media::MicroSD;
  if (type == "MMC") return Media::eMMC;
  if (p.find("ufs") != std::string::npos) return Media::UFS;
  if (p.find("/usb") != std::string::npos) return Media::USB;
  return Media::Unknown;
}

static std::string labelFor(const std::string& labelDir, const std::string& source) {
  if (source.compare(0, 5, "/dev/") != 0) return "";
  DIR* d = opendir(labelDir.c_str());
  if (!d) return "";
  std::string found;
  while (auto* e = readdir(d)) {
    if (e->d_name[0] == '.') continue;
    char rp[PATH_MAX];
    std::string l = labelDir + "/" + e->d_name;
    if (realpath(l.c_str(), rp) && source == rp) { found = unescapeOctal(e->d_name); break; }
  }
  closedir(d);
  // by-label escapa com \xNN; mantemos simples
  return found;
}

std::vector<Volume> StorageDetector::scan() {
  merged_ = false;
  std::ifstream f(cfg_.mountinfo);
  std::stringstream ss;
  ss << f.rdbuf();
  auto mounts = parseMountinfo(ss.str());

  const std::string intMp = cfg_.storage;
  const std::string extMp = cfg_.storage + "/games-external";
  const std::string alias = cfg_.storage + "/roms";

  // candidatos whitelisted, agrupados por maj:min
  struct Cand { MountEntry m; std::string romsRoot; std::string kind; };
  std::map<std::string, Cand> byId;
  std::vector<std::string> order;
  for (const auto& m : mounts) {
    if (m.fstype == "overlay" && m.mountPoint == alias) merged_ = true;
    if (fsKindFromName(m.fstype) == FsKind::Other) continue;
    std::string roms, kind;
    if (m.mountPoint == intMp) { roms = intMp + "/games-internal/roms"; kind = "int"; }
    else if (m.mountPoint == extMp) { roms = extMp + "/roms"; kind = "ext"; }
    else {
      for (const auto& mr : cfg_.mediaRoots) {
        if (m.mountPoint.size() > mr.size() + 1 && m.mountPoint.compare(0, mr.size() + 1, mr + "/") == 0 &&
            m.mountPoint.find('/', mr.size() + 1) == std::string::npos) {
          roms = m.mountPoint + "/roms"; kind = "media"; break;
        }
      }
    }
    if (roms.empty()) continue;
    auto it = byId.find(m.id);
    if (it == byId.end()) { byId[m.id] = {m, roms, kind}; order.push_back(m.id); }
    else if (it->second.m.root != "/" && m.root == "/") it->second = {m, roms, kind};
  }

  std::vector<Volume> vols;
  for (const auto& id : order) {
    const Cand& c = byId[id];
    Volume v;
    v.id = id;
    v.mountPoint = c.m.mountPoint;
    v.romsRoot = c.romsRoot;
    v.source = c.m.source;
    v.fs = fsKindFromName(c.m.fstype);
    v.readOnly = c.m.ro;
    v.isStorage = c.kind == "int";
    v.media = classify(cfg_.sysRoot, id);
    struct stat mps;
    if (stat(v.mountPoint.c_str(), &mps) == 0) v.dev = mps.st_dev;
    struct statvfs sv;
    if (statvfs(v.mountPoint.c_str(), &sv) == 0) {
      v.total = (uint64_t)sv.f_blocks * sv.f_frsize;
      v.avail = (uint64_t)sv.f_bavail * sv.f_frsize;
      if (sv.f_flag & ST_RDONLY) v.readOnly = true;
    }
    struct stat st;
    v.hasRoms = stat(v.romsRoot.c_str(), &st) == 0 && S_ISDIR(st.st_mode) && !([&] {
      struct stat l; return lstat(v.romsRoot.c_str(), &l) == 0 && S_ISLNK(l.st_mode); }());
    std::string lab = labelFor(cfg_.labelDir, v.source);
    std::string base = c.kind == "int" ? "Interno" : c.kind == "ext" ? "Externo" : v.media == Media::MicroSD ? "SD" : "USB";
    if (!lab.empty()) base += " " + lab;
    std::string tag = v.media != Media::Unknown ? std::string(mediaName(v.media)) + "/" : "";
    v.label = base + " (" + tag + fsName(v.fs) + ")";
    vols.push_back(v);
  }
  return vols;
}

bool StorageDetector::equivalent(const Volume& a, const Volume& b, bool requireDistinctDev) {
  if (!a.id.empty() && a.id == b.id) return true;
  auto statRoot = [](const Volume& v, struct stat* st) {
    if (stat(v.romsRoot.c_str(), st) == 0) return true;
    return stat(v.mountPoint.c_str(), st) == 0;
  };
  struct stat sa, sb;
  if (!statRoot(a, &sa) || !statRoot(b, &sb)) return true;  // na duvida, recusa
  if (sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino) return true;
  if (requireDistinctDev && sa.st_dev == sb.st_dev) return true;
  return false;
}

}  // namespace rt
