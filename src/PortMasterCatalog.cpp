#include "PortMasterCatalog.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <map>
#include <set>

#include "MiniJson.h"
#include "RomCatalog.h"
#include "Util.h"

namespace rt {

const char* portModeName(PortMode m) {
  switch (m) {
    case PortMode::Full: return "Completo";
    case PortMode::Data: return "Dados";
    case PortMode::Saves: return "Saves";
  }
  return "?";
}

namespace {

std::string lower(std::string s) {
  for (auto& c : s) c = (char)tolower((unsigned char)c);
  return s;
}
bool endsWith(const std::string& s, const std::string& suf) {
  return s.size() >= suf.size() && s.compare(s.size() - suf.size(), suf.size(), suf) == 0;
}
bool startsWith(const std::string& s, const std::string& pre) { return s.compare(0, pre.size(), pre) == 0; }
std::string stem(const std::string& n) {
  size_t i = n.rfind('.');
  return i == std::string::npos || i == 0 ? n : n.substr(0, i);
}
// "nome" para comparacao frouxa (launcher x pasta): minusculas, so alfanumericos
std::string norm(const std::string& s) {
  std::string o;
  for (unsigned char c : s)
    if (isalnum(c)) o += (char)tolower(c);
  return o;
}
// item de port.json -> nome de nivel superior ("./dir/" -> "dir")
std::string normItem(std::string s) {
  while (startsWith(s, "./")) s = s.substr(2);
  size_t i = s.find('/');
  if (i != std::string::npos) s = s.substr(0, i);
  return s;
}

bool readSmall(int dirFd, const std::string& name, size_t maxBytes, std::string& out) {
  int fd = openat(dirFd, name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
  if (fd < 0) return false;
  struct stat st;
  if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || (uint64_t)st.st_size > maxBytes) { close(fd); return false; }
  out.assign((size_t)st.st_size, '\0');
  size_t got = 0;
  while (got < out.size()) {
    ssize_t r = read(fd, &out[got], out.size() - got);
    if (r < 0 && errno == EINTR) continue;
    if (r <= 0) break;
    got += (size_t)r;
  }
  close(fd);
  out.resize(got);
  return true;
}

const char* const kSaveDirs[] = {"savedata", "saves", "save", "savegames", "savegame", "saved", "userdata",
                                 "conf",     "profiles", ".config", ".local", ".saves"};

// Pasta/arquivo na raiz de ports/ que nunca e um jogo.
bool infra(const std::string& n) {
  std::string l = lower(n);
  if (l == "portmaster" || l == "autoinstall" || l == "romtransfer" || l == "romtransfer.sh" || l == "portmaster.sh") return true;
  if (startsWith(l, "gamelist.xml")) return true;
  return RomCatalog::isMetaName(l);
}

// Caminho "mencionado" no script: precedido por / ' " = e seguido por delimitador.
bool referenced(const std::string& text, const std::string& name) {
  if (name.empty()) return false;
  for (size_t pos = text.find(name); pos != std::string::npos; pos = text.find(name, pos + 1)) {
    char prev = pos == 0 ? '\0' : text[pos - 1];
    size_t e = pos + name.size();
    char next = e >= text.size() ? '\0' : text[e];
    bool okPrev = prev == '/' || prev == '\'' || prev == '"' || prev == '=';
    bool okNext = next == '\0' || strchr("/\"' \t\r\n$)};`\\&|", next) != nullptr;
    if (okPrev && okNext) return true;
  }
  return false;
}

// tokens "*.squashfs" citados no script
void squashTokens(const std::string& text, std::vector<std::string>& out) {
  for (size_t pos = text.find(".squashfs"); pos != std::string::npos; pos = text.find(".squashfs", pos + 1)) {
    size_t b = pos;
    while (b > 0 && (isalnum((unsigned char)text[b - 1]) || strchr("._+-", text[b - 1]))) --b;
    std::string tok = text.substr(b, pos + 9 - b);
    if (tok.size() > 9 && std::find(out.begin(), out.end(), tok) == out.end()) out.push_back(tok);
  }
}

// Prefixos de volume fixados em texto (so os relevantes ao ROCKNIX; caminhos de outros CFW sao candidatos inofensivos).
void fixedVolumes(const std::string& text, std::set<std::string>& out) {
  size_t i = 0;
  while ((i = text.find("/", i)) != std::string::npos) {
    size_t e = i + 1;
    while (e < text.size() && !strchr(" \t\r\n\"'$)(;`*\\&|<>{},", text[e])) ++e;
    std::string tok = text.substr(i, e - i);
    auto comps = splitPath(tok.substr(1));
    std::string pre;
    if (comps.size() >= 2 && comps[0] == "storage") {
      const std::string& c = comps[1];
      if (c == "games-internal" || c == "games-external") pre = "/storage/" + c;
      else if (!c.empty() && c[0] != '.' && c != "roms") pre = "/storage/" + c;
    } else if (comps.size() >= 2 && comps[0] == "media") pre = "/media/" + comps[1];
    else if (comps.size() >= 3 && comps[0] == "run" && comps[1] == "media") pre = "/run/media/" + comps[2];
    else if (comps.size() >= 3 && comps[0] == "var" && comps[1] == "media") pre = "/var/media/" + comps[2];
    if (!pre.empty() && pre.find_first_of("$*{") == std::string::npos) out.insert(pre);
    i = e;
  }
}

struct DirData {
  std::string name;
  bool hasJson = false, hasGameinfo = false;
  Json j;
  std::vector<std::string> items, itemsOpt, runtimes;
  std::string title;
  std::string cfgText;  // launchers/configs de nivel superior da pasta (para caminhos fixos)
  bool claimed = false;
};

struct LaunchData {
  std::string name, text, zip;
  bool pm = false;
};

void walkTree(int dirFd, const std::string& rel, int depth, PortPart& part, PortInfo& pi, uint32_t& budget) {
  DIR* d = fdopendir(dirFd);
  if (!d) { close(dirFd); return; }
  std::vector<std::string> names;
  while (auto* e = readdir(d)) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    names.push_back(e->d_name);
  }
  int fd = dirfd(d);
  for (const auto& n : names) {
    if (budget == 0) break;
    --budget;
    std::string r = rel.empty() ? n : rel + "/" + n;
    struct stat st;
    if (fstatat(fd, n.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
    if (S_ISREG(st.st_mode)) {
      if (endsWith(n, kTempSuffix)) continue;
      uint64_t sz = (uint64_t)st.st_size;
      bool sv = PortMasterCatalog::isSavePath(r);
      part.size += sz;
      ++part.files;
      if (sv) { part.saveSize += sz; ++part.saveFiles; pi.maxFileSaves = std::max(pi.maxFileSaves, sz); }
      else pi.maxFileData = std::max(pi.maxFileData, sz);
    } else if (S_ISDIR(st.st_mode)) {
      if (depth >= 24) { ++pi.ignored; continue; }
      if (depth == 0 && PortMasterCatalog::isSavePath(r)) part.saveDirs.push_back(n);
      int sub = openat(fd, n.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      if (sub >= 0) walkTree(sub, r, depth + 1, part, pi, budget);
    } else ++pi.ignored;
  }
  closedir(d);
}

}  // namespace

bool PortMasterCatalog::isInfraName(const std::string& name) { return infra(name); }

bool PortMasterCatalog::isSavePath(const std::string& rel) {
  auto parts = splitPath(rel);
  if (parts.empty() || parts[0].empty()) return false;
  const std::string first = lower(parts[0]);
  for (const char* d : kSaveDirs)
    if (first == d) return true;
  if (parts.size() != 1) return false;
  // arquivos de save/configuracao na raiz da pasta do jogo
  if (endsWith(first, ".sav") || endsWith(first, ".srm") || endsWith(first, ".save") || endsWith(first, ".sa1")) return true;
  if (startsWith(first, "savedata") || startsWith(first, "savegame")) return true;
  if (first == "achievements.bin" || first == "settings.ini" || first == "settings.cfg" || first == "settings.json") return true;
  if (startsWith(first, "save")) {  // save1.dat, save_02.bin ...
    size_t i = 4;
    while (i < first.size() && strchr("0123456789_- ", first[i])) ++i;
    if (i < first.size() && first[i] == '.') {
      std::string ext = first.substr(i + 1);
      if (ext == "bin" || ext == "dat" || ext == "sav" || ext == "json" || ext == "xml" || ext == "db" || ext == "sqlite") return true;
    }
  }
  return false;
}

std::vector<PortInfo> PortMasterCatalog::scan(const std::string& romsRoot) {
  std::vector<PortInfo> out;
  const std::string portsDir = romsRoot + "/ports";
  int pfd = open(portsDir.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (pfd < 0) return out;

  // ---- entradas de nivel superior
  std::vector<std::string> files, dirs;
  {
    DIR* d = fdopendir(dup(pfd));
    if (!d) { close(pfd); return out; }
    while (auto* e = readdir(d)) {
      std::string n = e->d_name;
      if (n[0] == '.') continue;
      struct stat st;
      if (fstatat(pfd, n.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
      if (S_ISREG(st.st_mode)) files.push_back(n);
      else if (S_ISDIR(st.st_mode)) dirs.push_back(n);
    }
    closedir(d);
  }
  std::sort(files.begin(), files.end());
  std::sort(dirs.begin(), dirs.end());
  std::set<std::string> topNames(files.begin(), files.end());
  topNames.insert(dirs.begin(), dirs.end());

  // ---- pastas candidatas: port.json / gameinfo.xml / configs de nivel superior
  std::map<std::string, DirData> dd;
  for (const auto& n : dirs) {
    if (infra(n)) continue;
    DirData& D = dd[n];
    D.name = n;
    int fd = openat(pfd, n.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) continue;
    std::string js;
    if (readSmall(fd, "port.json", 512 << 10, js)) {
      D.hasJson = JsonParser::parse(js, D.j) && D.j.type == Json::Obj;
      if (D.hasJson) {
        if (auto* it = D.j.get("items")) for (auto& s : it->strings()) D.items.push_back(normItem(s));
        if (auto* it = D.j.get("items_opt")) for (auto& s : it->strings()) D.itemsOpt.push_back(normItem(s));
        if (auto* at = D.j.get("attr")) {
          if (auto* t = at->get("title")) if (t->isStr()) D.title = t->s;
          if (auto* r = at->get("runtime")) D.runtimes = r->strings();
        }
      }
    }
    struct stat gs;
    D.hasGameinfo = fstatat(fd, "gameinfo.xml", &gs, AT_SYMLINK_NOFOLLOW) == 0;
    // textos pequenos de nivel superior que podem fixar caminhos de volume (nao le logs)
    if (DIR* td = fdopendir(dup(fd))) {
      int cnt = 0;
      while (auto* e = readdir(td)) {
        std::string f = e->d_name, lf = lower(f);
        if (f[0] == '.' || cnt >= 12 || lf == "port.json" || startsWith(lf, "log") || startsWith(lf, "patchlog")) continue;
        if (!(endsWith(lf, ".sh") || endsWith(lf, ".ini") || endsWith(lf, ".cfg") || endsWith(lf, ".conf") || endsWith(lf, ".gptk"))) continue;
        std::string t;
        if (readSmall(fd, f, 64 << 10, t)) { D.cfgText += t; D.cfgText += '\n'; ++cnt; }
      }
      closedir(td);
    }
    close(fd);
  }

  // ---- launchers
  std::vector<LaunchData> launchers;
  for (const auto& n : files) {
    if (!endsWith(lower(n), ".sh") || infra(n)) continue;
    LaunchData L;
    L.name = n;
    if (!readSmall(pfd, n, 512 << 10, L.text)) continue;
    // cabecalho "# PORTMASTER: <zip>, <launcher>" nas primeiras linhas
    size_t p = L.text.find("PORTMASTER:");
    if (p != std::string::npos && p < 400) {
      size_t e = L.text.find('\n', p);
      std::string line = L.text.substr(p + 11, e == std::string::npos ? std::string::npos : e - p - 11);
      while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
      size_t c = line.find(',');
      std::string z = c == std::string::npos ? line : line.substr(0, c);
      while (!z.empty() && z[0] == ' ') z.erase(0, 1);
      while (!z.empty() && z.back() == ' ') z.pop_back();
      L.zip = z;
      L.pm = true;
    }
    if (!L.pm && (L.text.find("PortMaster") != std::string::npos || L.text.find("controlfolder") != std::string::npos ||
                  L.text.find("control.txt") != std::string::npos))
      L.pm = true;
    if (lower(L.zip) == "portmaster.zip") continue;  // o proprio PortMaster
    launchers.push_back(std::move(L));
  }

  // quais launchers sao reivindicados por algum port.json (mesmo sem marcador PortMaster)
  auto itemsContain = [](const DirData& D, const std::string& n) {
    return std::find(D.items.begin(), D.items.end(), n) != D.items.end() ||
           std::find(D.itemsOpt.begin(), D.itemsOpt.end(), n) != D.itemsOpt.end();
  };

  std::map<std::string, std::vector<std::string>> dirUsers;  // pasta -> launchers
  for (const auto& L : launchers) {
    bool jsonClaim = false;
    for (auto& kv : dd)
      if (kv.second.hasJson && itemsContain(kv.second, L.name)) jsonClaim = true;
    if (!L.pm && !jsonClaim) continue;  // script comum (nao e um port do PortMaster)

    PortInfo pi;
    pi.id = L.name;
    pi.launcher = L.name;
    std::set<std::string> dset, xset;  // pastas / arquivos extras
    for (auto& kv : dd) {
      DirData& D = kv.second;
      if (D.hasJson && itemsContain(D, L.name)) {
        dset.insert(D.name);
        for (const auto* lst : {&D.items, &D.itemsOpt})
          for (const auto& it : *lst) {
            if (it == L.name || it.empty() || it == D.name) continue;
            if (!topNames.count(it) || infra(it)) continue;
            if (std::find(dirs.begin(), dirs.end(), it) != dirs.end()) dset.insert(it);
            else xset.insert(it);
          }
      }
    }
    if (!L.zip.empty()) {
      std::string zs = lower(endsWith(lower(L.zip), ".zip") ? L.zip.substr(0, L.zip.size() - 4) : L.zip);
      for (auto& kv : dd)
        if (lower(kv.first) == zs) dset.insert(kv.first);
    }
    for (auto& kv : dd)
      if (referenced(L.text, kv.first)) dset.insert(kv.first);
    if (dset.empty()) {
      std::string nl = norm(stem(L.name));
      for (auto& kv : dd)
        if (!nl.empty() && norm(kv.first) == nl) dset.insert(kv.first);
    }

    // partes presentes
    PortPart lp;
    lp.name = L.name;
    lp.isLauncher = true;
    {
      struct stat st;
      if (fstatat(pfd, L.name.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0) { lp.size = (uint64_t)st.st_size; lp.files = 1; }
    }
    pi.parts.push_back(lp);
    for (const auto& x : xset) {
      PortPart xp;
      xp.name = x;
      struct stat st;
      if (fstatat(pfd, x.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
      xp.isLauncher = endsWith(lower(x), ".sh");
      xp.size = (uint64_t)st.st_size;
      xp.files = 1;
      if (!xp.isLauncher && isSavePath(x)) { xp.saveSize = xp.size; xp.saveFiles = 1; pi.maxFileSaves = std::max(pi.maxFileSaves, xp.size); }
      else if (!xp.isLauncher) pi.maxFileData = std::max(pi.maxFileData, xp.size);
      pi.parts.push_back(xp);
    }


    std::vector<std::string> rt_;
    squashTokens(L.text, rt_);
    std::set<std::string> fx;
    fixedVolumes(L.text, fx);
    for (const auto& dn : dset) {
      DirData& D = dd[dn];
      D.claimed = true;
      dirUsers[dn].push_back(L.name);
      PortPart dp;
      dp.name = dn;
      dp.isDir = true;
      int fd = openat(pfd, dn.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      uint32_t budget = 400000;
      if (fd >= 0) walkTree(fd, "", 0, dp, pi, budget);
      pi.parts.push_back(dp);
      if (D.hasJson) pi.hasPortJson = true;
      if (pi.title.empty() && !D.title.empty() && D.hasJson && itemsContain(D, L.name)) pi.title = D.title;
      for (auto& r : D.runtimes) if (!r.empty() && std::find(rt_.begin(), rt_.end(), r) == rt_.end()) rt_.push_back(r);
      fixedVolumes(D.cfgText, fx);
      for (const auto* lst : {&D.items})
        for (const auto& it : *lst)
          if (!it.empty() && !topNames.count(it) && itemsContain(D, L.name) &&
              std::find(pi.missingItems.begin(), pi.missingItems.end(), it) == pi.missingItems.end())
            pi.missingItems.push_back(it);
    }
    pi.missingData = dset.empty();
    if (pi.title.empty()) pi.title = stem(L.name);
    pi.runtimes = rt_;
    pi.fixedPaths.assign(fx.begin(), fx.end());
    out.push_back(std::move(pi));
  }

  // pastas com metadados de port sem nenhum launcher (instalacao incompleta ou launcher removido)
  for (auto& kv : dd) {
    DirData& D = kv.second;
    if (D.claimed || !(D.hasJson || D.hasGameinfo)) continue;
    PortInfo pi;
    pi.id = D.name;
    pi.title = D.title.empty() ? D.name : D.title;
    pi.hasPortJson = D.hasJson;
    pi.missingLauncher = true;
    for (const auto& it : D.items)
      if (endsWith(lower(it), ".sh")) { pi.launcher = it; break; }
    PortPart dp;
    dp.name = D.name;
    dp.isDir = true;
    int fd = openat(pfd, D.name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    uint32_t budget = 400000;
    if (fd >= 0) walkTree(fd, "", 0, dp, pi, budget);
    pi.parts.push_back(dp);
    pi.runtimes = D.runtimes;
    std::set<std::string> fx;
    fixedVolumes(D.cfgText, fx);
    pi.fixedPaths.assign(fx.begin(), fx.end());
    dirUsers[D.name].push_back(pi.id);
    out.push_back(std::move(pi));
  }
  close(pfd);

  // finalizacao: launcher ausente (listado em items mas sem arquivo), totais, compartilhamento
  for (auto& pi : out) {
    if (!pi.launcher.empty()) {
      bool has = false;
      for (auto& p : pi.parts) if (p.isLauncher && p.name == pi.launcher) has = true;
      if (!has) pi.missingLauncher = true;
    }
    for (auto& p : pi.parts) {
      pi.sizeAll += p.size;
      pi.sizeSaves += p.saveSize;
      pi.filesAll += p.files;
      pi.saveFiles += p.saveFiles;
      if (!p.isLauncher) pi.sizeData += p.size - p.saveSize;
      if (p.isDir)
        for (auto& u : dirUsers[p.name])
          if (u != pi.id && std::find(pi.sharedWith.begin(), pi.sharedWith.end(), u) == pi.sharedWith.end()) pi.sharedWith.push_back(u);
    }
  }
  std::sort(out.begin(), out.end(), [](const PortInfo& a, const PortInfo& b) {
    std::string x = lower(a.title), y = lower(b.title);
    return x != y ? x < y : a.id < b.id;
  });
  return out;
}

std::vector<SelItem> PortMasterCatalog::selection(const PortInfo& p, PortMode mode) {
  std::vector<SelItem> v;
  for (const auto& part : p.parts) {
    const std::string rel = "ports/" + part.name;
    if (part.isLauncher) {
      if (mode == PortMode::Full) v.push_back(SelItem(rel));
    } else if (!part.isDir) {  // arquivo avulso listado em items
      bool sv = isSavePath(part.name);
      if (mode == PortMode::Full || (mode == PortMode::Data && !sv) || (mode == PortMode::Saves && sv))
        v.push_back(SelItem(rel));
    } else {
      if (mode == PortMode::Saves && part.saveFiles == 0 && part.saveDirs.empty()) continue;
      SelItem it;
      it.relPath = rel;
      it.fullTree = true;
      const size_t cut = rel.size() + 1;
      if (mode == PortMode::Data) {
        it.filter = [cut](const std::string& r, bool) { return !isSavePath(r.substr(cut)); };
        for (const auto& d : part.saveDirs) it.mkdirs.push_back(rel + "/" + d);  // mantem o savedata/ vazio que o launcher monta
      } else if (mode == PortMode::Saves) {
        it.filter = [cut](const std::string& r, bool) { return isSavePath(r.substr(cut)); };
      }
      v.push_back(std::move(it));
    }
  }
  return v;
}

DestState PortMasterCatalog::destState(const PortInfo& p, const Volume& dst) {
  int have = 0, total = 0;
  bool short_ = false;
  for (const auto& part : p.parts) {
    ++total;
    const std::string path = dst.romsRoot + "/ports/" + part.name;
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) continue;
    ++have;
    if (part.isDir && S_ISDIR(st.st_mode)) {  // pasta presente mas com menos arquivos que a origem = copia incompleta
      PortPart dp;
      PortInfo scratch;
      uint32_t budget = 400000;
      int fd = open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      if (fd >= 0) walkTree(fd, "", 0, dp, scratch, budget);
      if (dp.files < part.files) short_ = true;
    }
  }
  if (total == 0 || have == 0) return DestState::Absent;
  return have == total && !short_ ? DestState::Present : DestState::Partial;
}

PortCheck PortMasterCatalog::check(const PortInfo& p, PortMode mode, const Volume& src, const Volume& dst, const DestEnv& env) {
  PortCheck c;
  const bool wantLauncher = mode == PortMode::Full;
  uint64_t maxFile = mode == PortMode::Data ? p.maxFileData : mode == PortMode::Saves ? p.maxFileSaves : std::max(p.maxFileData, p.maxFileSaves);

  // --- bloqueios: o port nao e copiado neste modo
  bool hasDataDir = false;
  for (auto& part : p.parts) if (!part.isLauncher) hasDataDir = true;
  if (mode != PortMode::Full && !hasDataDir) c.blockers.push_back("pasta de dados nao encontrada na origem");
  if (mode == PortMode::Saves && p.saveFiles == 0 && p.sizeSaves == 0) {
    bool anyDir = false;
    for (auto& part : p.parts) if (!part.saveDirs.empty()) anyDir = true;
    if (!anyDir) c.blockers.push_back("nenhum save identificado (saves fora da pasta do jogo nao sao copiados)");
  }
  if (mode == PortMode::Full && !hasDataDir && p.missingData) c.warnings.push_back("pasta de dados nao encontrada: so o launcher sera copiado e o port nao abrira");
  if (dst.fs == FsKind::Vfat && maxFile > kFatMaxFile)
    c.blockers.push_back("tem arquivo de " + humanBytes(maxFile) + ": nao cabe em FAT32 (limite 4 GiB); o port ficaria incompleto");
  if (dst.readOnly) c.blockers.push_back("destino somente leitura");

  // --- instalacao incompleta na origem
  if (p.missingLauncher && wantLauncher) c.warnings.push_back("origem sem launcher" + (p.launcher.empty() ? std::string() : " (" + p.launcher + ")") + ": instalacao incompleta");
  for (const auto& m : p.missingItems) c.warnings.push_back("origem sem \"" + m + "\" (listado em port.json): instalacao incompleta");
  if (p.ignored) c.warnings.push_back(std::to_string(p.ignored) + " symlink(s)/especial(is) na origem nao serao copiados");
  if (!p.sharedWith.empty()) c.warnings.push_back("pasta de dados compartilhada com: " + p.sharedWith[0] + (p.sharedWith.size() > 1 ? " e outros" : ""));

  // --- destino
  if (mode != PortMode::Saves) {
    if (isFatLike(dst.fs)) c.warnings.push_back(std::string(fsName(dst.fs)) + ": sem bit de execucao nem symlinks; binarios do port podem nao executar");

    const std::string dstPorts = dst.romsRoot + "/ports";
    auto exists = [](const std::string& path) { struct stat st; return stat(path.c_str(), &st) == 0; };
    bool pmThere = exists(dstPorts + "/PortMaster/control.txt");
    bool pmMerged = !env.mergedPortsRoot.empty() && exists(env.mergedPortsRoot + "/PortMaster/control.txt");
    if (!pmThere && !pmMerged)
      c.warnings.push_back("PortMaster nao encontrado no destino: o launcher so abre onde o PortMaster estiver acessivel");
    for (const auto& rt : p.runtimes) {
      std::string f = endsWith(rt, ".squashfs") ? rt : rt + ".squashfs";
      bool ok = exists(dstPorts + "/PortMaster/libs/" + f) || (!env.mergedPortsRoot.empty() && exists(env.mergedPortsRoot + "/PortMaster/libs/" + f));
      if (!ok) c.warnings.push_back("runtime " + rt + " ausente no destino (instale pelo PortMaster; nao e copiado)");
    }
    for (const auto& fp : p.fixedPaths) {
      bool same = fp == dst.mountPoint || (dst.mountPoint.size() > fp.size() && dst.mountPoint.compare(0, fp.size() + 1, fp + "/") == 0);
      if (!same) c.warnings.push_back("launcher/config fixa o caminho " + fp + ": pode nao funcionar em " + dst.label);
    }
  }
  if (mode == PortMode::Saves) {
    DestState ds = destState(p, dst);
    if (ds == DestState::Absent) c.warnings.push_back("jogo ainda nao existe no destino: saves so servem depois de copiar o jogo");
  }
  if (src.id == dst.id && !src.id.empty()) c.blockers.push_back("origem e destino iguais");
  return c;
}

}  // namespace rt
