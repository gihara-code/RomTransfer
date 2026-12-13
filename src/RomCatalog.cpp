#include "RomCatalog.h"

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <set>
#include <sstream>

#include "Util.h"

namespace rt {

bool RomCatalog::isMetaName(const std::string& n) {
  return n == "gamelist.xml" || n == "images" || n == "videos" || n == "manuals" || n == "media";
}

static bool isSpecialSystem(const std::string& n) { return n == "ports"; }

std::vector<SystemDir> RomCatalog::systems(const std::string& root) {
  std::vector<SystemDir> out;
  DIR* d = opendir(root.c_str());
  if (!d) return out;
  while (auto* e = readdir(d)) {
    std::string n = e->d_name;
    if (n[0] == '.' || isSpecialSystem(n)) continue;
    std::string p = root + "/" + n;
    struct stat st;
    if (lstat(p.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) continue;
    SystemDir s;
    s.name = n;
    if (DIR* sd = opendir(p.c_str())) {
      while (auto* se = readdir(sd))
        if (se->d_name[0] != '.') ++s.count;
      closedir(sd);
    }
    if (s.count > 0) out.push_back(s);
  }
  closedir(d);
  std::sort(out.begin(), out.end(), [](const SystemDir& a, const SystemDir& b) { return a.name < b.name; });
  return out;
}

static uint64_t dirSize(const std::string& p, int depth, uint32_t& budget) {
  if (depth > 16) return 0;
  uint64_t total = 0;
  DIR* d = opendir(p.c_str());
  if (!d) return 0;
  while (auto* e = readdir(d)) {
    if (e->d_name[0] == '.') continue;
    if (budget == 0) break;
    --budget;
    std::string c = p + "/" + e->d_name;
    struct stat st;
    if (lstat(c.c_str(), &st) != 0) continue;
    if (S_ISREG(st.st_mode)) total += (uint64_t)st.st_size;
    else if (S_ISDIR(st.st_mode)) total += dirSize(c, depth + 1, budget);
  }
  closedir(d);
  return total;
}

static std::string lower(std::string s) {
  for (auto& c : s) c = (char)tolower((unsigned char)c);
  return s;
}

static std::string extOf(const std::string& n) {
  size_t i = n.rfind('.');
  return i == std::string::npos ? "" : lower(n.substr(i));
}

static std::string readSmall(const std::string& p) {
  std::ifstream f(p, std::ios::binary);
  std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  if (s.size() > (1u << 20)) s.resize(1u << 20);
  return s;
}

static std::string dirOf(const std::string& rel) {
  size_t i = rel.rfind('/');
  return i == std::string::npos ? "" : rel.substr(0, i + 1);
}

// Referencias (cruas) contidas em cue/m3u/gdi/ccd. Outras extensoes: nenhuma.
static void parseRefs(const std::string& path, const std::string& fname, std::vector<std::string>& refs) {
  std::string ext = extOf(fname);
  std::string base = fname.substr(0, fname.size() - ext.size());
  if (ext == ".ccd") { refs = {base + ".img", base + ".sub"}; return; }
  if (ext != ".cue" && ext != ".m3u" && ext != ".gdi") return;
  std::istringstream in(readSmall(path));
  std::string line;
  bool first = true;
  while (std::getline(in, line)) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    if (first && line.size() >= 3 && (unsigned char)line[0] == 0xEF) line = line.substr(3);  // BOM
    first = false;
    if (line.empty() || line[0] == '#') continue;
    if (ext == ".m3u") { refs.push_back(line); continue; }
    std::string ref;
    size_t q1 = line.find('"');
    if (ext == ".cue") {
      size_t k = line.find_first_not_of(" \t");
      if (k == std::string::npos || lower(line.substr(k, 4)) != "file") continue;
      if (q1 != std::string::npos) {
        size_t q2 = line.find('"', q1 + 1);
        if (q2 == std::string::npos) continue;
        ref = line.substr(q1 + 1, q2 - q1 - 1);
      } else {
        std::istringstream ls(line);
        std::string tok, nm;
        ls >> tok >> nm;
        ref = nm;
      }
    } else {  // gdi: "n lba tipo setor arquivo [offset]"
      if (q1 != std::string::npos) {
        size_t q2 = line.find('"', q1 + 1);
        if (q2 == std::string::npos) continue;
        ref = line.substr(q1 + 1, q2 - q1 - 1);
      } else {
        std::istringstream ls(line);
        std::string tok;
        std::vector<std::string> t;
        while (ls >> tok) t.push_back(tok);
        if (t.size() >= 5) ref = t[4]; else continue;
      }
    }
    if (!ref.empty()) refs.push_back(ref);
  }
}

static std::string findCaseInsensitive(const std::string& dir, const std::string& name) {
  DIR* d = opendir(dir.c_str());
  if (!d) return "";
  std::string ln = lower(name), found;
  while (auto* e = readdir(d))
    if (lower(e->d_name) == ln) { found = e->d_name; break; }
  closedir(d);
  return found;
}

// Resolve companions de 'rel' (relativo a sysDir) em cadeia (m3u -> cue -> bin), profundidade <= 3.
// false = referencia insegura (absoluta, "..", nao-regular).
static bool collect(const std::string& sysDir, const std::string& rel, int depth, std::vector<std::string>& out,
                    std::set<std::string>& seen, bool& missing) {
  std::string prefix = dirOf(rel), fname = rel.substr(prefix.size());
  std::vector<std::string> refs;
  parseRefs(sysDir + "/" + rel, fname, refs);
  bool optional = extOf(fname) == ".ccd";
  for (const auto& r : refs) {
    std::string full = prefix + r;
    if (!validRelPath(full, FsKind::Ext4)) return false;
    std::string actual = full;
    struct stat st;
    if (lstat((sysDir + "/" + full).c_str(), &st) != 0) {
      std::string pd = dirOf(full), alt = findCaseInsensitive(sysDir + "/" + pd, full.substr(pd.size()));
      actual = pd + alt;
      if (alt.empty() || lstat((sysDir + "/" + actual).c_str(), &st) != 0) {
        if (!optional) missing = true;
        continue;
      }
    }
    if (!S_ISREG(st.st_mode)) return false;
    if (!seen.insert(actual).second) continue;
    out.push_back(actual);
    std::string e = extOf(actual);
    if (depth < 3 && (e == ".cue" || e == ".gdi" || e == ".ccd" || e == ".m3u"))
      if (!collect(sysDir, actual, depth + 1, out, seen, missing)) return false;
  }
  return true;
}

std::vector<RomEntry> RomCatalog::games(const std::string& root, const std::string& system) {
  std::vector<RomEntry> out;
  std::string dir = root + "/" + system;
  DIR* d = opendir(dir.c_str());
  if (!d) return out;
  std::set<std::string> hidden;  // companions de outros itens
  while (auto* e = readdir(d)) {
    std::string n = e->d_name;
    if (n[0] == '.') continue;
    std::string p = dir + "/" + n;
    struct stat st;
    if (lstat(p.c_str(), &st) != 0) continue;
    RomEntry r;
    r.name = n;
    r.isMeta = isMetaName(n);
    if (S_ISREG(st.st_mode)) {
      r.size = (uint64_t)st.st_size;
      std::set<std::string> seen;
      if (!collect(dir, n, 0, r.companions, seen, r.missing)) r.unsafe = true;
      for (const auto& c : r.companions) {
        struct stat cs;
        if (lstat((dir + "/" + c).c_str(), &cs) == 0) r.size += (uint64_t)cs.st_size;
        if (c.find('/') == std::string::npos) hidden.insert(c);
      }
    } else if (S_ISDIR(st.st_mode)) {
      r.isDir = true;
      uint32_t budget = 200000;
      r.size = dirSize(p, 0, budget);
    } else continue;  // symlink / especial
    out.push_back(r);
  }
  closedir(d);
  out.erase(std::remove_if(out.begin(), out.end(), [&](const RomEntry& r) { return hidden.count(r.name) > 0; }), out.end());
  std::sort(out.begin(), out.end(), [](const RomEntry& a, const RomEntry& b) {
    if (a.isMeta != b.isMeta) return !a.isMeta;
    return lower(a.name) < lower(b.name);
  });
  return out;
}

}  // namespace rt
