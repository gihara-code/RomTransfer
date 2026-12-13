#include "UserInterface.h"

#include <sys/stat.h>
#include <sys/statvfs.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <sstream>

#include "Util.h"
#include "font8x16.h"

namespace rt {

static const SDL_Color kBg{16, 18, 28, 255};

namespace {
struct Pal {
  Uint8 r, g, b;
};
const Pal cText{225, 225, 230}, cDim{125, 132, 150}, cAccent{255, 200, 60}, cGood{90, 210, 120}, cBad{240, 95, 95},
    cBar{34, 44, 84}, cSel{52, 76, 140}, cPanel{26, 30, 48};
}  // namespace

#define COL(p) Color{p.r, p.g, p.b}

UserInterface::~UserInterface() {
  queue_.cancel();
  queue_.join();
  if (font_) SDL_DestroyTexture(font_);
  if (ren_) SDL_DestroyRenderer(ren_);
  if (win_) SDL_DestroyWindow(win_);
}

// Recalcula a grade de texto; false se a janela ainda nao tem tamanho utilizavel.
bool UserInterface::relayout() {
  int w = 0, h = 0;
  SDL_GetRendererOutputSize(ren_, &w, &h);
  if (w < 320 || h < 240) { W_ = w; H_ = h; cols_ = rows_ = 0; return false; }
  if (w == W_ && h == H_ && cols_ > 0) return true;
  W_ = w;
  H_ = h;
  scale_ = std::max(1, (W_ + 160) / 640);
  cw_ = 8 * scale_;
  ch_ = 16 * scale_;
  cols_ = W_ / cw_;
  rows_ = H_ / ch_;
  return true;
}

bool UserInterface::init(const UiOptions& opt, GamepadInput* in) {
  opt_ = opt;
  in_ = in;
  queue_.setConfig(opt.queue);
  Uint32 flags = opt.winW ? SDL_WINDOW_SHOWN : (SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_SHOWN);
  win_ = SDL_CreateWindow("ROM Transfer", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, opt.winW ? opt.winW : 0,
                          opt.winH ? opt.winH : 0, flags);
  if (!win_) { logf("janela: %s", SDL_GetError()); return false; }
  ren_ = SDL_CreateRenderer(win_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
  if (!ren_) ren_ = SDL_CreateRenderer(win_, -1, SDL_RENDERER_SOFTWARE);
  if (!ren_) { logf("renderer: %s", SDL_GetError()); return false; }
  // Wayland/sway: a janela comeca 1x1 e so recebe o tamanho real apos o "configure" do compositor.
  for (Uint32 t0 = SDL_GetTicks(); SDL_GetTicks() - t0 < 4000;) {
    SDL_PumpEvents();
    SDL_GetRendererOutputSize(ren_, &W_, &H_);
    if (W_ >= 320 && H_ >= 240) break;
    SDL_SetRenderDrawColor(ren_, kBg.r, kBg.g, kBg.b, 255);
    SDL_RenderClear(ren_);
    SDL_RenderPresent(ren_);
    SDL_Delay(20);
  }
  if (W_ < 320 || H_ < 240) {  // sem tamanho do compositor: usa o do display
    SDL_Rect r;
    if (SDL_GetDisplayBounds(0, &r) == 0 && r.w >= 320 && r.h >= 240) SDL_SetWindowSize(win_, r.w, r.h);
    SDL_PumpEvents();
  }
  cols_ = rows_ = 0;  // W_/H_ foram atualizados no loop de espera: forca o recalculo da grade
  relayout();
  logf("video: %s %dx%d escala %d (%dx%d celulas)", SDL_GetCurrentVideoDriver(), W_, H_, scale_, cols_, rows_);
  SDL_ShowCursor(SDL_DISABLE);

  // atlas da fonte: 32 colunas x 7 linhas de glifos 8x16
  SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, 256, 112, 32, SDL_PIXELFORMAT_RGBA32);
  if (!s) return false;
  SDL_FillRect(s, nullptr, 0);
  Uint32* px = (Uint32*)s->pixels;
  for (int g = 0; g < 224; ++g)
    for (int y = 0; y < 16; ++y) {
      Uint8 bits = kFont8x16[g * 16 + y];
      for (int x = 0; x < 8; ++x)
        if (bits & (0x80 >> x)) px[((g / 32) * 16 + y) * (s->pitch / 4) + (g % 32) * 8 + x] = 0xFFFFFFFFu;
    }
  font_ = SDL_CreateTextureFromSurface(ren_, s);
  SDL_FreeSurface(s);
  if (!font_) return false;
  SDL_SetTextureBlendMode(font_, SDL_BLENDMODE_BLEND);

  det_.reset(new StorageDetector(opt.detector));
  if (opt.fixedVolumes.empty()) mounter_.reset(new PartitionMounter(opt.mounter));
  refreshVolumes();
  if (!opt.script.empty()) {
    std::stringstream ss(opt.script);
    std::string t;
    while (std::getline(ss, t, ',')) script_.push_back(t);
  }
  return true;
}

// ---------------------------------------------------------------- dados
void UserInterface::refreshVolumes() {
  std::string oldSrc = src_ >= 0 && src_ < (int)vols_.size() ? vols_[src_].mountPoint : "";
  std::string oldDst = dst_ >= 0 && dst_ < (int)vols_.size() ? vols_[dst_].mountPoint : "";
  if (!opt_.fixedVolumes.empty()) {
    vols_ = opt_.fixedVolumes;
    for (auto& v : vols_) {
      struct statvfs sv;
      if (statvfs(v.mountPoint.c_str(), &sv) == 0) {
        v.total = (uint64_t)sv.f_blocks * sv.f_frsize;
        v.avail = (uint64_t)sv.f_bavail * sv.f_frsize;
      }
      struct stat st;
      v.hasRoms = stat(v.romsRoot.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
      struct stat ms;
      v.dev = stat(v.mountPoint.c_str(), &ms) == 0 ? ms.st_dev : 0;
    }
  } else vols_ = det_->scan();
  src_ = dst_ = -1;
  for (int i = 0; i < (int)vols_.size(); ++i) {
    if (vols_[i].mountPoint == oldSrc) src_ = i;
    if (vols_[i].mountPoint == oldDst) dst_ = i;
  }
  if (src_ < 0) {
    for (int i = 0; i < (int)vols_.size(); ++i)
      if (vols_[i].hasRoms && !RomCatalog::systems(vols_[i].romsRoot).empty()) { src_ = i; break; }
    if (src_ < 0 && !vols_.empty()) src_ = 0;
  }
  if (dst_ < 0 || (src_ >= 0 && dst_ == src_)) {
    dst_ = -1;
    for (int i = 0; i < (int)vols_.size(); ++i)
      if (i != src_ && (src_ < 0 || !StorageDetector::equivalent(vols_[src_], vols_[i], opt_.queue.requireDistinctDev))) {
        dst_ = i;
        break;
      }
  }
  for (const auto& v : vols_)
    logf("volume: %s mp=%s roms=%s fs=%s livre=%s", v.label.c_str(), v.mountPoint.c_str(), v.romsRoot.c_str(),
         fsName(v.fs), humanBytes(v.avail).c_str());
  loadSystems();
}

void UserInterface::loadSystems() {
  systems_.clear();
  if (src_ >= 0) systems_ = RomCatalog::systems(vols_[src_].romsRoot);
  cursor_ = std::min<int>(cursor_, std::max<int>(0, (int)systems_.size() - 1));
  top_ = 0;
  sel_.clear();
  selSize_.clear();
}

void UserInterface::loadGames() {
  games_ = RomCatalog::games(vols_[src_].romsRoot, curSys_);
  gcursor_ = gtop_ = 0;
}

void UserInterface::loadPorts() {
  ports_.clear();
  pstate_.clear();
  if (src_ >= 0) ports_ = PortMasterCatalog::scan(vols_[src_].romsRoot);
  pcursor_ = std::min<int>(pcursor_, std::max<int>(0, (int)ports_.size() - 1));
  ptop_ = 0;
  std::set<std::string> keep;
  for (const auto& p : ports_) if (psel_.count(p.id)) keep.insert(p.id);
  psel_.swap(keep);
  refreshPortStates();
  logf("ports: %zu em %s", ports_.size(), src_ >= 0 ? vols_[src_].romsRoot.c_str() : "-");
}

void UserInterface::refreshPortStates() {
  pstate_.assign(ports_.size(), DestState::Absent);
  if (dst_ < 0) return;
  for (size_t i = 0; i < ports_.size(); ++i) pstate_[i] = PortMasterCatalog::destState(ports_[i], vols_[dst_]);
}

// Origem mudou: recarrega a lista da secao ativa (ports sao relidos no proximo ciclo, com aviso na tela).
void UserInterface::reloadForSource() {
  cursor_ = 0;
  loadSystems();
  if (screen_ == Screen::Ports) { psel_.clear(); pendingScan_ = true; }
}

bool UserInterface::volumesOk() const {
  return src_ >= 0 && dst_ >= 0 && src_ != dst_ &&
         !StorageDetector::equivalent(vols_[src_], vols_[dst_], opt_.queue.requireDistinctDev);
}

void UserInterface::cycleSource() {
  if (vols_.size() < 2 || (screen_ != Screen::Systems && screen_ != Screen::Ports)) return;
  src_ = (src_ + 1) % (int)vols_.size();
  // destino: primeiro volume nao equivalente a nova origem
  if (dst_ == src_ || dst_ < 0 || StorageDetector::equivalent(vols_[src_], vols_[dst_], opt_.queue.requireDistinctDev)) {
    dst_ = -1;
    for (int i = 0; i < (int)vols_.size(); ++i)
      if (i != src_ && !StorageDetector::equivalent(vols_[src_], vols_[i], opt_.queue.requireDistinctDev)) { dst_ = i; break; }
  }
  reloadForSource();
}

void UserInterface::cycleDest() {
  if (vols_.size() < 2 || (screen_ != Screen::Systems && screen_ != Screen::Ports)) return;
  for (int k = 1; k <= (int)vols_.size(); ++k) {
    int i = ((dst_ < 0 ? -1 : dst_) + k) % (int)vols_.size();
    if (i != src_ && !StorageDetector::equivalent(vols_[src_], vols_[i], opt_.queue.requireDistinctDev)) {
      dst_ = i;
      refreshPortStates();
      return;
    }
  }
}

std::vector<SelItem> UserInterface::buildSelection() const {
  std::vector<SelItem> v;
  for (const auto& kv : sel_) v.push_back(kv.second);
  return v;
}

// Plano da copia de ports: cada port marcado e avaliado (bloqueios/avisos) antes de entrar na fila.
void UserInterface::buildPortPlan() {
  DestEnv env = opt_.portEnv;
  if (env.mergedPortsRoot.empty() && det_ && opt_.fixedVolumes.empty() && det_->mergedActive()) env.mergedPortsRoot = "/storage/roms/ports";
  std::vector<SelItem> items;
  std::vector<std::string> blocked, warns;
  for (const auto& p : ports_) {
    if (!psel_.count(p.id)) continue;
    PortCheck c = PortMasterCatalog::check(p, pmode_, vols_[src_], vols_[dst_], env);
    if (!c.blockers.empty()) {
      for (const auto& b : c.blockers) blocked.push_back("NAO COPIADO " + p.title + ": " + b);
      continue;
    }
    auto sel = PortMasterCatalog::selection(p, pmode_);
    if (sel.empty()) { blocked.push_back("NAO COPIADO " + p.title + ": nada a copiar no modo " + portModeName(pmode_)); continue; }
    for (const auto& w : c.warnings) warns.push_back(p.title + ": " + w);
    for (auto& s : sel) items.push_back(std::move(s));
  }
  if (items.empty()) {
    plan_ = Plan();
    plan_.error = "Nenhum port marcado pode ser copiado (motivos abaixo)";
  } else {
    plan_ = queue_.plan(vols_[src_], vols_[dst_], items);
  }
  std::vector<std::string> notes = blocked;
  if (plan_.ok && plan_.existingCount > 0 && plan_.existingCount < plan_.files.size())
    notes.push_back("Instalacao parcial no destino: " + std::to_string(plan_.existingCount) + " arquivo(s) ja presentes; so os que faltam serao copiados");
  if (plan_.ok && plan_.badNames)
    notes.push_back("ATENCAO: nomes invalidos para o destino deixam o port incompleto");
  notes.insert(notes.end(), warns.begin(), warns.end());
  plan_.warnings.insert(plan_.warnings.begin(), notes.begin(), notes.end());
  for (const auto& w : plan_.warnings) logf("plano port: %s", w.c_str());
}

void UserInterface::scrollTo(int idx, int& top, int count) {
  int lr = std::max(1, listRows());
  if (idx < top) top = idx;
  if (idx >= top + lr) top = idx - lr + 1;
  top = std::max(0, std::min(top, std::max(0, count - lr)));
}

// ---------------------------------------------------------------- entrada
void UserInterface::handle(Action a) {
  if (a == Action::Debug) { showDebug_ = !showDebug_; return; }
  if (a == Action::Quit) {
    if (queue_.running()) { confirmCancel_ = true; return; }
    quit_ = true;
    return;
  }
  if (pendingPlan_ || pendingScan_) return;
  switch (screen_) {
    case Screen::Menu: {
      if (a == Action::Up) menuCursor_ = (menuCursor_ + 2) % 3;
      else if (a == Action::Down) menuCursor_ = (menuCursor_ + 1) % 3;
      else if (a == Action::Confirm && menuCursor_ == 2) {
        screen_ = Screen::Mount;
        mountMsg_.clear();
        confirmMount_ = false;
        refreshMountCands();
      } else if (a == Action::Confirm) {
        section_ = menuCursor_ == 0 ? Section::Roms : Section::Ports;
        refreshVolumes();  // detecta cartao inserido/removido
        screen_ = sectionScreen();
        if (section_ == Section::Ports) { psel_.clear(); pendingScan_ = true; }
      }
      break;
    }
    case Screen::Mount: {
      int n = (int)mcands_.size();
      if (confirmMount_) {
        if (a == Action::Confirm) { confirmMount_ = false; doMount(); }
        else if (a == Action::Back) confirmMount_ = false;
        break;
      }
      if (a == Action::Up && n) mcursor_ = (mcursor_ + n - 1) % n;
      else if (a == Action::Down && n) mcursor_ = (mcursor_ + 1) % n;
      else if (a == Action::Confirm && n) confirmMount_ = true;
      else if (a == Action::Back) screen_ = Screen::Menu;
      break;
    }
    case Screen::Ports: {
      int n = (int)ports_.size();
      if (showDetail_) {
        if (a == Action::Back || a == Action::Confirm) showDetail_ = false;
        break;
      }
      if (a == Action::Up && n) pcursor_ = (pcursor_ + n - 1) % n;
      else if (a == Action::Down && n) pcursor_ = (pcursor_ + 1) % n;
      else if (a == Action::Left) pmode_ = pmode_ == PortMode::Full ? PortMode::Saves : pmode_ == PortMode::Data ? PortMode::Full : PortMode::Data;
      else if (a == Action::Right) pmode_ = pmode_ == PortMode::Full ? PortMode::Data : pmode_ == PortMode::Data ? PortMode::Saves : PortMode::Full;
      else if (a == Action::PrevSource) cycleSource();
      else if (a == Action::NextDest) cycleDest();
      else if (a == Action::Confirm && n) showDetail_ = true;
      else if (a == Action::Toggle && n) {
        const std::string& id = ports_[pcursor_].id;
        if (!psel_.erase(id)) psel_.insert(id);
      } else if (a == Action::SelectAll) {
        if (psel_.size() == ports_.size()) psel_.clear();
        else for (auto& p : ports_) psel_.insert(p.id);
      } else if (a == Action::Start) {
        if (!volumesOk()) toast_ = "Origem e destino precisam ser volumes diferentes (L1/R1)";
        else if (psel_.empty()) toast_ = "Marque ports com X (Y marca todos)";
        else pendingPlan_ = true;
        toastUntil_ = SDL_GetTicks() + 3000;
      } else if (a == Action::Back) { screen_ = Screen::Menu; psel_.clear(); }
      scrollTo(pcursor_, ptop_, n);
      break;
    }
    case Screen::Systems: {
      int n = (int)systems_.size();
      if (a == Action::Up && n) cursor_ = (cursor_ + n - 1) % n;
      else if (a == Action::Down && n) cursor_ = (cursor_ + 1) % n;
      else if (a == Action::Left && n) cursor_ = std::max(0, cursor_ - listRows());
      else if (a == Action::Right && n) cursor_ = std::min(n - 1, cursor_ + listRows());
      else if (a == Action::PrevSource) cycleSource();
      else if (a == Action::NextDest) cycleDest();
      else if (a == Action::Confirm && n) {
        curSys_ = systems_[cursor_].name;
        loadGames();
        screen_ = Screen::Games;
      } else if (a == Action::Toggle && n) {
        const std::string& s = systems_[cursor_].name;
        if (sel_.count(s)) sel_.erase(s);
        else {
          for (auto it = sel_.begin(); it != sel_.end();) it = it->first.compare(0, s.size() + 1, s + "/") == 0 ? sel_.erase(it) : std::next(it);
          sel_[s] = SelItem{s, {}};
        }
      } else if (a == Action::SelectAll) {
        bool all = true;
        for (auto& s : systems_) if (!sel_.count(s.name)) all = false;
        sel_.clear();
        if (!all) for (auto& s : systems_) sel_[s.name] = SelItem{s.name, {}};
      } else if (a == Action::Start) {
        if (!volumesOk()) toast_ = "Origem e destino precisam ser volumes diferentes (L1/R1)";
        else if (sel_.empty()) toast_ = "Marque algo com X (sistema) ou entre com A";
        else pendingPlan_ = true;
        toastUntil_ = SDL_GetTicks() + 3000;
      } else if (a == Action::Back) { screen_ = Screen::Menu; sel_.clear(); selSize_.clear(); }
      scrollTo(cursor_, top_, n);
      break;
    }
    case Screen::Games: {
      int n = (int)games_.size();
      bool whole = sel_.count(curSys_) > 0;
      if (a == Action::Up && n) gcursor_ = (gcursor_ + n - 1) % n;
      else if (a == Action::Down && n) gcursor_ = (gcursor_ + 1) % n;
      else if (a == Action::Left && n) gcursor_ = std::max(0, gcursor_ - listRows());
      else if (a == Action::Right && n) gcursor_ = std::min(n - 1, gcursor_ + listRows());
      else if (a == Action::Back) screen_ = Screen::Systems;
      else if ((a == Action::Confirm || a == Action::Toggle) && n) {
        const RomEntry& e = games_[gcursor_];
        std::string key = curSys_ + "/" + e.name;
        if (e.unsafe) { toast_ = "Arquivo com referencia insegura: nao pode ser copiado"; toastUntil_ = SDL_GetTicks() + 3000; }
        else {
          if (whole) {  // desmarca o sistema inteiro e marca os demais
            sel_.erase(curSys_);
            for (auto& g : games_) if (!g.unsafe && g.name != e.name) {
              SelItem si{curSys_ + "/" + g.name, {}};
              for (auto& c : g.companions) si.extra.push_back(curSys_ + "/" + c);
              sel_[si.relPath] = si;
            }
          } else if (sel_.count(key)) sel_.erase(key);
          else {
            SelItem si{key, {}};
            for (auto& c : e.companions) si.extra.push_back(curSys_ + "/" + c);
            sel_[key] = si;
          }
        }
      } else if (a == Action::SelectAll) {
        bool all = whole;
        if (!all) {
          all = true;
          for (auto& g : games_) if (!g.unsafe && !sel_.count(curSys_ + "/" + g.name)) all = false;
        }
        sel_.erase(curSys_);
        for (auto& g : games_) sel_.erase(curSys_ + "/" + g.name);
        if (!all)
          for (auto& g : games_) if (!g.unsafe) {
            SelItem si{curSys_ + "/" + g.name, {}};
            for (auto& c : g.companions) si.extra.push_back(curSys_ + "/" + c);
            sel_[si.relPath] = si;
          }
      } else if (a == Action::Start) {
        if (!volumesOk()) toast_ = "Volumes de origem/destino invalidos";
        else if (sel_.empty()) toast_ = "Nada marcado (X ou A marca o item)";
        else pendingPlan_ = true;
        toastUntil_ = SDL_GetTicks() + 3000;
      }
      scrollTo(gcursor_, gtop_, n);
      break;
    }
    case Screen::Summary:
      if (a == Action::Back) { screen_ = sectionScreen(); mergedAck_ = false; }
      else if (a == Action::Start && plan_.ok) {
        bool merged = det_ && opt_.fixedVolumes.empty() && det_->mergedActive();
        if (merged && !mergedAck_) { mergedAck_ = true; break; }  // 2o START confirma
        if (queue_.start(vols_[src_], vols_[dst_], plan_)) { screen_ = Screen::Progress; confirmCancel_ = false; mergedAck_ = false; }
      }
      break;
    case Screen::Progress:
      if (confirmCancel_) {
        if (a == Action::Confirm) { queue_.cancel(); confirmCancel_ = false; }
        else if (a == Action::Back) confirmCancel_ = false;
      } else if (a == Action::Back) confirmCancel_ = true;
      break;
    case Screen::Report:
      if (a == Action::Confirm || a == Action::Back || a == Action::Start) {
        screen_ = sectionScreen();
        refreshVolumes();
        if (section_ == Section::Ports) { psel_.clear(); pendingScan_ = true; }  // lista e estado do destino mudaram
      }
      break;
  }
}

// ---------------------------------------------------------------- desenho
void UserInterface::rect(int x, int y, int w, int h, Color c) {
  SDL_SetRenderDrawColor(ren_, c.r, c.g, c.b, 255);
  SDL_Rect r{x, y, w, h};
  SDL_RenderFillRect(ren_, &r);
}
void UserInterface::rectCells(int col, int row, int cs, int rs, Color c) { rect(col * cw_, row * ch_, cs * cw_, rs * ch_, c); }

static std::vector<int> decodeUtf8(const std::string& s) {
  std::vector<int> o;
  for (size_t i = 0; i < s.size();) {
    unsigned char c = s[i];
    int cp = '?', n = 1;
    if (c < 0x80) cp = c;
    else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) { cp = ((c & 0x1F) << 6) | (s[i + 1] & 0x3F); n = 2; }
    else if ((c & 0xF0) == 0xE0) n = 3;
    else if ((c & 0xF8) == 0xF0) n = 4;
    o.push_back(cp < 32 || cp > 255 ? '?' : cp);
    i += n;
  }
  return o;
}

// Quebra por palavras em linhas de ate `width` colunas; continuacoes recuadas em `indent`.
static std::vector<std::string> wrapText(const std::string& s, int width, int indent = 2) {
  std::vector<std::string> out;
  std::string cur;
  int curLen = 0;
  std::stringstream ss(s);
  std::string w;
  while (ss >> w) {
    int wl = (int)decodeUtf8(w).size();
    int lim = out.empty() ? width : width;
    if (curLen > 0 && curLen + 1 + wl > lim) {
      out.push_back(cur);
      cur = std::string(indent, ' ');
      curLen = indent;
    }
    if (curLen > 0 && cur.find_first_not_of(' ') != std::string::npos) { cur += ' '; ++curLen; }
    cur += w;
    curLen += wl;
  }
  if (!cur.empty()) out.push_back(cur);
  if (out.empty()) out.push_back("");
  return out;
}

std::string UserInterface::fit(const std::string& s, int cols, bool middle) const {
  auto cps = decodeUtf8(s);
  if ((int)cps.size() <= cols) return s;
  // trabalha em Latin-1 -> UTF-8 simples
  auto enc = [](const std::vector<int>& v, size_t a, size_t b) {
    std::string o;
    for (size_t i = a; i < b; ++i) {
      int c = v[i];
      if (c < 0x80) o += (char)c;
      else { o += (char)(0xC0 | (c >> 6)); o += (char)(0x80 | (c & 0x3F)); }
    }
    return o;
  };
  if (cols < 4) return enc(cps, 0, cols);
  if (middle) {
    size_t keep = cols - 2, a = keep / 2, b = keep - a;
    return enc(cps, 0, a) + ".." + enc(cps, cps.size() - b, cps.size());
  }
  return enc(cps, 0, cols - 2) + "..";
}

void UserInterface::text(int col, int row, const std::string& s, Color c, int maxCols) {
  SDL_SetTextureColorMod(font_, c.r, c.g, c.b);
  auto cps = decodeUtf8(s);
  int x = col * cw_, y = row * ch_;
  int n = 0;
  for (int cp : cps) {
    if (maxCols >= 0 && n >= maxCols) break;
    int g = cp - 32;
    SDL_Rect sr{(g % 32) * 8, (g / 32) * 16, 8, 16};
    SDL_Rect dr{x, y, cw_, ch_};
    SDL_RenderCopy(ren_, font_, &sr, &dr);
    x += cw_;
    ++n;
  }
}

void UserInterface::textRight(int rightCol, int row, const std::string& s, Color c) {
  text(rightCol - (int)decodeUtf8(s).size(), row, s, c);
}

void UserInterface::drawHeader(const char* title) {
  rectCells(0, 0, cols_, 1, COL(cBar));
  text(1, 0, title, COL(cAccent));
  if (showDebug_) text(cols_ / 3, 0, "[ENTRADA] " + in_->lastRaw() + (in_->nintendo() ? " | nintendo" : " | xbox"), COL(cText), cols_ - cols_ / 3 - 1);
  else textRight(cols_ - 1, 0, "ROM Transfer", COL(cDim));
}

void UserInterface::drawFooter(const std::string& l1, const std::string& l2) {
  rectCells(0, rows_ - 2, cols_, 2, COL(cBar));
  text(1, rows_ - 2, fit(l1, cols_ - 2), COL(cText));
  text(1, rows_ - 1, fit(l2, cols_ - 2), COL(cDim));
  if (SDL_GetTicks() < toastUntil_ && !toast_.empty()) {
    int w = std::min<int>(cols_ - 2, (int)decodeUtf8(toast_).size() + 4);
    rectCells((cols_ - w) / 2, rows_ - 4, w, 1, COL(cBad));
    text((cols_ - w) / 2 + 2, rows_ - 4, toast_, COL(cText), w - 2);
  }
}

static std::string volLine(const Volume& v) {
  return v.label + "  " + humanBytes(v.avail) + " livres de " + humanBytes(v.total) + (v.readOnly ? "  SOMENTE LEITURA" : "");
}

static const char* modeDesc(PortMode m) {
  switch (m) {
    case PortMode::Full: return "launcher + dados + saves";
    case PortMode::Data: return "so dados do jogo (sem launcher nem saves)";
    case PortMode::Saves: return "so saves e configuracoes identificados";
  }
  return "";
}

void UserInterface::drawMenu() {
  drawHeader("Menu");
  text(2, 2, "O que voce quer copiar entre os volumes?", COL(cText));
  const char* names[3] = {"ROMs", "PortMaster", "Montar cartao"};
  const char* descs[3] = {"jogos dos sistemas (snes, psx, gba...)", "ports instalados: launcher, dados e saves", "monta uma particao de dados inserida mas nao montada (2o cartao SD)"};
  for (int i = 0; i < 3; ++i) {
    int row = 5 + i * 3;
    if (i == menuCursor_) rectCells(1, row - 1, cols_ - 2, 3, COL(cSel));
    text(4, row, names[i], i == menuCursor_ ? COL(cAccent) : COL(cText));
    text(4, row + 1, descs[i], COL(cDim), cols_ - 6);
  }
  int r = 15;
  for (const auto& v : vols_) {
    if (r >= rows_ - 3) break;
    text(2, r++, fit(volLine(v), cols_ - 4), COL(cDim));
  }
  drawFooter("Cima/Baixo:escolher  A:abrir", "SELECT:diagnostico  SELECT+START:sair");
}

void UserInterface::refreshMountCands() {
  mcands_.clear();
  if (mounter_) mcands_ = mounter_->candidates();
  mcursor_ = std::min<int>(mcursor_, std::max<int>(0, (int)mcands_.size() - 1));
  for (const auto& c : mcands_) logf("candidata: %s %s %s %s -> %s", c.dev.c_str(), c.fstype.c_str(), humanBytes(c.bytes).c_str(), c.label.c_str(), c.target.c_str());
}

static const char* fsPretty(const std::string& f) {
  return f == "exfat" ? "exFAT" : f == "vfat" ? "FAT" : f == "ntfs" ? "NTFS" : f == "ext4" ? "ext4" : f.c_str();
}

void UserInterface::doMount() {
  if (!mounter_ || mcands_.empty()) return;
  MountCandidate c = mcands_[mcursor_];
  std::string err;
  if (mounter_->mount(c, err)) {
    mountMsg_ = "Montado em " + c.target + " - aparece como volume (L1/R1) em ROMs/PortMaster";
    refreshVolumes();
  } else {
    mountMsg_ = "FALHA ao montar " + c.dev + ": " + err;
  }
  refreshMountCands();
}

void UserInterface::drawMount() {
  drawHeader("Montar cartao");
  text(1, 2, "Particoes de dados presentes mas nao montadas pelo ROCKNIX:", COL(cText), cols_ - 2);
  if (!mounter_) text(1, 4, "Indisponivel neste modo de teste.", COL(cBad));
  else if (mcands_.empty()) text(1, 4, "Nenhuma particao desmontada encontrada.", COL(cDim));
  int lr = std::max(1, listRows() - 4);
  for (int i = 0; i < (int)mcands_.size() && i < lr; ++i) {
    const auto& c = mcands_[i];
    int row = 4 + i;
    if (i == mcursor_) rectCells(0, row, cols_, 1, COL(cSel));
    std::string l = c.dev + "  " + fsPretty(c.fstype) + "  " + humanBytes(c.bytes) + (c.label.empty() ? "" : "  " + c.label);
    text(2, row, fit(l, cols_ - 4), i == mcursor_ ? COL(cAccent) : COL(cText));
  }
  int row = 5 + std::max<int>(1, (int)std::min<size_t>(mcands_.size(), (size_t)lr));
  if (mounter_)
    for (const auto& m : mounter_->mounted()) {
      if (row >= rows_ - 4) break;
      text(2, row++, fit("Montado pelo app: " + m + " (desmonta ao sair)", cols_ - 4), COL(cGood));
    }
  if (!mountMsg_.empty() && row < rows_ - 3) {
    bool bad = mountMsg_.compare(0, 5, "FALHA") == 0;
    text(2, row + 1, fit(mountMsg_, cols_ - 4), bad ? COL(cBad) : COL(cGood));
  }
  drawFooter("Cima/Baixo:escolher  A:montar", "B:menu");
  if (confirmMount_ && !mcands_.empty()) {
    const auto& c = mcands_[mcursor_];
    drawModal("Montar esta particao?",
              {c.dev + "  " + fsPretty(c.fstype) + "  " + humanBytes(c.bytes), "Em: " + c.target, "",
               "Nada e formatado nem apagado.", "O app desmonta ao sair.", "", "A: montar     B: cancelar"});
  }
}

void UserInterface::drawPorts() {
  drawHeader(("PortMaster - modo " + std::string(portModeName(pmode_))).c_str());
  text(1, 1, "Origem :", COL(cDim));
  text(10, 1, src_ >= 0 ? fit(volLine(vols_[src_]), cols_ - 11) : "(nenhum volume de dados encontrado)", src_ >= 0 ? COL(cText) : COL(cBad));
  text(1, 2, "Destino:", COL(cDim));
  if (dst_ >= 0) {
    bool bad = !volumesOk() || vols_[dst_].readOnly;
    text(10, 2, fit(volLine(vols_[dst_]) + (vols_[dst_].hasRoms ? "" : "  (sem pasta roms)"), cols_ - 11), bad ? COL(cBad) : COL(cText));
  } else text(10, 2, "(nenhum destino distinto da origem)", COL(cBad));
  text(1, 3, fit(std::string("Modo: < ") + portModeName(pmode_) + " >  " + modeDesc(pmode_), cols_ - 2), COL(cAccent));
  uint64_t selBytes = 0;
  for (const auto& p : ports_)
    if (psel_.count(p.id)) selBytes += pmode_ == PortMode::Full ? p.sizeAll : pmode_ == PortMode::Data ? p.sizeData : p.sizeSaves;
  rectCells(0, 4, cols_, 1, COL(cPanel));
  text(1, 4, "Port  (" + std::to_string(ports_.size()) + ")  " + std::to_string(psel_.size()) + " marcado(s) " + humanBytes(selBytes), COL(cDim), cols_ - 26);
  textRight(cols_ - 1, 4, "no destino", COL(cDim));
  textRight(cols_ - 12, 4, "tamanho", COL(cDim));
  int lr = listRows();
  for (int i = 0; i < lr; ++i) {
    int idx = ptop_ + i;
    if (idx >= (int)ports_.size()) break;
    const PortInfo& p = ports_[idx];
    int row = 5 + i;
    if (idx == pcursor_) rectCells(0, row, cols_, 1, COL(cSel));
    bool m = psel_.count(p.id) > 0;
    text(1, row, m ? "[x]" : "[ ]", m ? COL(cGood) : COL(cDim));
    bool incomplete = p.missingLauncher || p.missingData || !p.missingItems.empty();
    std::string tag = incomplete ? "  (incompleto)" : !p.hasPortJson ? "  (legado)" : "";
    text(5, row, fit(p.title + tag, cols_ - 28), incomplete ? COL(cAccent) : COL(cText));
    uint64_t sz = pmode_ == PortMode::Full ? p.sizeAll : pmode_ == PortMode::Data ? p.sizeData : p.sizeSaves;
    textRight(cols_ - 12, row, humanBytes(sz), COL(cDim));
    DestState ds = idx < (int)pstate_.size() ? pstate_[idx] : DestState::Absent;
    textRight(cols_ - 1, row, ds == DestState::Present ? "sim" : ds == DestState::Partial ? "parcial" : "nao", ds == DestState::Partial ? COL(cAccent) : COL(cDim));
  }
  if (ports_.empty())
    text(2, 6, src_ < 0 ? "Nenhum volume encontrado." : "Nenhum port do PortMaster em " + vols_[src_].romsRoot + "/ports", COL(cBad), cols_ - 3);
  drawFooter("A:detalhes  X:marcar  Y:todos  Esq/Dir:modo  START:copiar", "L1:origem  R1:destino  B:menu  SELECT:diagnostico");
  if (showDetail_) drawPortDetail();
}

void UserInterface::drawPortDetail() {
  if (ports_.empty()) return;
  const PortInfo& p = ports_[pcursor_];
  std::vector<std::string> L;
  L.push_back("Launcher: " + (p.launcher.empty() ? std::string("(nenhum)") : p.launcher) + (p.missingLauncher ? "  AUSENTE" : ""));
  std::string dirs;
  for (auto& pt : p.parts) if (!pt.isLauncher) dirs += (dirs.empty() ? "" : ", ") + pt.name + (pt.isDir ? "/" : "");
  L.push_back("Dados: " + (dirs.empty() ? std::string("(nenhum)") : dirs));
  L.push_back("Total " + humanBytes(p.sizeAll) + " = dados " + humanBytes(p.sizeData) + " + saves " + humanBytes(p.sizeSaves) + " (" + std::to_string(p.saveFiles) + " arq.)");
  std::string rts;
  for (auto& r : p.runtimes) rts += (rts.empty() ? "" : ", ") + r;
  L.push_back("Runtimes: " + (rts.empty() ? std::string("nenhum") : rts));
  L.push_back(std::string("port.json: ") + (p.hasPortJson ? "sim" : "nao (port legado)"));
  if (dst_ >= 0) {
    DestEnv env = opt_.portEnv;
    if (env.mergedPortsRoot.empty() && det_ && opt_.fixedVolumes.empty() && det_->mergedActive()) env.mergedPortsRoot = "/storage/roms/ports";
    PortCheck c = PortMasterCatalog::check(p, pmode_, vols_[src_], vols_[dst_], env);
    L.push_back("");
    L.push_back(std::string("Neste modo (") + portModeName(pmode_) + ") no destino:");
    if (c.blockers.empty() && c.warnings.empty()) L.push_back("  nenhum problema detectado (copiar nao garante que funcione)");
    const int wrapW = std::max(20, cols_ - 12);
    for (auto& b : c.blockers) for (auto& l : wrapText("NAO COPIA: " + b, wrapW, 2)) L.push_back("  " + l);
    int maxL = std::max(4, rows_ - 12 - (int)L.size());
    for (auto& w : c.warnings) {
      auto ls = wrapText("! " + w, wrapW, 2);
      if (maxL < (int)ls.size()) { L.push_back("  ..."); break; }
      maxL -= (int)ls.size();
      for (auto& l : ls) L.push_back("  " + l);
    }
  }
  L.push_back("");
  L.push_back("A/B: fechar");
  drawModal(p.title, L);
}

void UserInterface::drawSystems() {
  drawHeader("Sistemas");
  Color srcC = COL(cText), dstC = COL(cText);
  text(1, 1, "Origem :", COL(cDim));
  text(10, 1, src_ >= 0 ? fit(volLine(vols_[src_]), cols_ - 11) : "(nenhum volume de dados encontrado)", src_ >= 0 ? srcC : COL(cBad));
  text(1, 2, "Destino:", COL(cDim));
  if (dst_ >= 0) {
    bool bad = !volumesOk() || vols_[dst_].readOnly;
    text(10, 2, fit(volLine(vols_[dst_]) + (vols_[dst_].hasRoms ? "" : "  (sem pasta roms)"), cols_ - 11), bad ? COL(cBad) : dstC);
  } else text(10, 2, "(nenhum destino distinto da origem)", COL(cBad));
  if (det_ && opt_.fixedVolumes.empty() && det_->mergedActive()) text(1, 3, "Aviso: Merged Storage ativo - reinicie apos copiar", COL(cAccent));
  else text(1, 3, std::to_string(systems_.size()) + " sistemas na origem  |  " + std::to_string(markedCount()) + " marcado(s)", COL(cDim));
  rectCells(0, 4, cols_, 1, COL(cPanel));
  text(1, 4, "Sistema", COL(cDim));
  textRight(cols_ - 1, 4, "itens", COL(cDim));
  int lr = listRows();
  for (int i = 0; i < lr; ++i) {
    int idx = top_ + i;
    if (idx >= (int)systems_.size()) break;
    int row = 5 + i;
    if (idx == cursor_) rectCells(0, row, cols_, 1, COL(cSel));
    bool m = sel_.count(systems_[idx].name) > 0;
    text(1, row, m ? "[x]" : "[ ]", m ? COL(cGood) : COL(cDim));
    text(5, row, fit(systems_[idx].name, cols_ - 14), COL(cText));
    textRight(cols_ - 1, row, std::to_string(systems_[idx].count), COL(cDim));
  }
  if (systems_.empty()) text(2, 6, src_ < 0 ? "Nenhum volume encontrado." : "Nenhuma pasta de sistema com arquivos em " + vols_[src_].romsRoot, COL(cBad), cols_ - 3);
  drawFooter("A:abrir  X:marcar sistema  Y:marcar todos  L1:origem  R1:destino  START:copiar",
             "B:menu  SELECT:diagnostico  SELECT+START:sair");
}

void UserInterface::drawGames() {
  drawHeader(("Sistema: " + curSys_).c_str());
  bool whole = sel_.count(curSys_) > 0;
  text(1, 1, std::string("Destino: ") + (dst_ >= 0 ? vols_[dst_].label : "-"), COL(cDim), cols_ - 2);
  text(1, 2, std::to_string(games_.size()) + " itens  |  " + std::to_string(markedCount()) + " marcado(s) no total" +
                 (whole ? "  |  sistema inteiro marcado" : ""), COL(cDim), cols_ - 2);
  rectCells(0, 4, cols_, 1, COL(cPanel));
  text(1, 4, "Jogo", COL(cDim));
  textRight(cols_ - 1, 4, "tamanho", COL(cDim));
  int lr = listRows();
  for (int i = 0; i < lr; ++i) {
    int idx = gtop_ + i;
    if (idx >= (int)games_.size()) break;
    const RomEntry& e = games_[idx];
    int row = 5 + i;
    if (idx == gcursor_) rectCells(0, row, cols_, 1, COL(cSel));
    bool m = whole || sel_.count(curSys_ + "/" + e.name) > 0;
    text(1, row, e.unsafe ? "[!]" : m ? "[x]" : "[ ]", e.unsafe ? COL(cBad) : m ? COL(cGood) : COL(cDim));
    if (e.missing) text(1, row, "[?]", COL(cAccent));
    std::string nm = (e.isDir ? "/" : "") + e.name + (e.isMeta ? "  (metadados)" : "") + (e.unsafe ? "  (referencia insegura)" : "") + (e.missing ? "  (arquivo referenciado ausente)" : "");
    text(5, row, fit(nm, cols_ - 16), e.isMeta ? COL(cDim) : COL(cText));
    textRight(cols_ - 1, row, humanBytes(e.size), COL(cDim));
  }
  drawFooter("A/X:marcar  Y:todos/nenhum  B:voltar  START:copiar",
             "Arquivos .cue/.m3u/.gdi levam seus .bin/.chd juntos");
}

void UserInterface::drawSummary() {
  drawHeader("Resumo da copia");
  int r = 2;
  text(2, r++, "De  : " + vols_[src_].label, COL(cText), cols_ - 3);
  text(2, r++, "Para: " + vols_[dst_].label, COL(cText), cols_ - 3);
  if (section_ == Section::Ports)
    text(2, r++, std::string("PortMaster - modo ") + portModeName(pmode_) + " (" + modeDesc(pmode_) + ")", COL(cAccent), cols_ - 3);
  r++;
  if (!plan_.ok) {
    text(2, r++, "Nao e possivel copiar:", COL(cBad));
    text(2, r++, fit(plan_.error, cols_ - 4), COL(cBad));
  } else {
    text(2, r++, "Arquivos a copiar : " + std::to_string(plan_.files.size() - plan_.existingCount - plan_.tooBigForFat - plan_.badNames) + "  (" + humanBytes(plan_.totalBytes) + ")", COL(cGood));
    text(2, r++, "Ja existem (pulados): " + std::to_string(plan_.existingCount) + "  (" + humanBytes(plan_.existingBytes) + ")", COL(cText));
    text(2, r++, "Espaco livre no destino: " + humanBytes(plan_.dstAvail) + "   necessario: " + humanBytes(plan_.needBytes), COL(cText));
    if (plan_.ignored) text(2, r++, "Ignorados (symlinks/especiais): " + std::to_string(plan_.ignored), COL(cAccent));
  }
  r++;
  if (det_ && opt_.fixedVolumes.empty() && det_->mergedActive())
    text(2, r++, "Merged Storage ativo: reinicie o ROCKNIX ou atualize as listas depois.", COL(cAccent), cols_ - 3);
  size_t shown = 0;
  for (; shown < plan_.warnings.size(); ++shown) {
    bool no = plan_.warnings[shown].compare(0, 3, "NAO") == 0;
    auto lines = wrapText((no ? "X " : "! ") + plan_.warnings[shown], cols_ - 4);
    if (r + (int)lines.size() > rows_ - 5) break;  // so mostra avisos inteiros
    for (const auto& l : lines) text(2, r++, l, no ? COL(cBad) : COL(cAccent));
  }
  if (shown < plan_.warnings.size()) text(2, r++, "... +" + std::to_string(plan_.warnings.size() - shown) + " aviso(s) (ver log)", COL(cDim));
  text(2, rows_ - 4, "Nada sera apagado nem sobrescrito. Arquivos existentes sao mantidos.", COL(cDim), cols_ - 3);
  drawFooter(plan_.ok ? "START:iniciar copia  B:voltar" : "B:voltar", "");
  if (mergedAck_)
    drawModal("Merged Storage ativo", {"Voce vai escrever direto numa pasta de origem do overlay.", "O ROCKNIX pode nao mostrar os jogos ate reiniciar.", "Nada e apagado.", "", "START: confirmar     B: voltar"});
}

void UserInterface::drawProgress() {
  Snapshot s = queue_.snapshot();
  drawHeader("Copiando...");
  text(2, 2, "Arquivo " + std::to_string(s.filesDone + (s.state == QState::Running ? 1 : 0)) + " de " + std::to_string(s.filesTotal), COL(cText));
  text(2, 3, fit(s.current, cols_ - 4, true), COL(cAccent));
  int bw = (cols_ - 4) * cw_;
  rect(2 * cw_, 5 * ch_, bw, ch_ * 2, COL(cPanel));
  double f = s.bytesTotal ? (double)s.bytesDone / (double)s.bytesTotal : 1.0;
  rect(2 * cw_, 5 * ch_, (int)(bw * f), ch_ * 2, COL(cGood));
  char pct[16];
  snprintf(pct, sizeof pct, "%3.0f%%", f * 100);
  text(cols_ / 2 - 2, 5, pct, COL(cText));
  text(2, 8, humanBytes(s.bytesDone) + " / " + humanBytes(s.bytesTotal), COL(cText));
  std::string eta = "--";
  if (s.speed > 1 && s.bytesTotal > s.bytesDone) eta = humanTime((uint64_t)((double)(s.bytesTotal - s.bytesDone) / s.speed));
  char sp[64];
  snprintf(sp, sizeof sp, "%.1f MiB/s", s.speed / 1048576.0);
  text(2, 9, std::string("Velocidade: ") + sp + "   Restante: " + eta + "   Decorrido: " + humanTime((uint64_t)s.elapsed), COL(cText));
  text(2, 11, "Copiados: " + std::to_string(s.copied) + "   Pulados: " + std::to_string(s.skipped) + "   Falhas: " + std::to_string(s.failed),
       s.failed ? COL(cBad) : COL(cText));
  int row = 13;
  for (int i = (int)s.errors.size() - 1; i >= 0 && row < rows_ - 3; --i) text(2, row++, fit(s.errors[i], cols_ - 4), COL(cBad));
  drawFooter("B:cancelar (seguro: o arquivo atual e descartado)", "");
  if (confirmCancel_) drawModal("Cancelar copia?", {"O arquivo em andamento sera descartado.", "Arquivos ja copiados permanecem.", "", "A: sim, cancelar     B: continuar"});
  if (s.state != QState::Running) {
    queue_.join();
    final_ = queue_.snapshot();
    screen_ = Screen::Report;
    confirmCancel_ = false;
  }
}

void UserInterface::drawReport() {
  drawHeader("Relatorio");
  const Snapshot& s = final_;
  bool ok = s.state == QState::Done && s.failed == 0;
  const char* st = s.state == QState::Done ? (s.failed ? "Concluido com falhas" : "Concluido") : s.state == QState::Canceled ? "Cancelado" : "Interrompido por erro";
  text(2, 2, st, ok ? COL(cGood) : COL(cBad));
  text(2, 4, "Copiados: " + std::to_string(s.copied) + "   Pulados: " + std::to_string(s.skipped) + "   Falhas: " + std::to_string(s.failed), COL(cText));
  char sp[64];
  snprintf(sp, sizeof sp, "%.1f MiB/s", s.speed / 1048576.0);
  text(2, 5, humanBytes(s.bytesDone) + " em " + humanTime((uint64_t)s.elapsed) + "  (" + sp + ")", COL(cText));
  int row = 7;
  for (size_t i = 0; i < s.errors.size() && row < rows_ - 5; ++i) text(2, row++, fit(s.errors[i], cols_ - 4), COL(cBad));
  if (s.errors.size() > (size_t)(rows_ - 12)) text(2, rows_ - 5, "... (detalhes completos no log)", COL(cDim));
  if (section_ == Section::Ports) {
    text(2, rows_ - 5, "Copiar os arquivos nao garante que o port funcione: teste-o no destino.", COL(cAccent), cols_ - 3);
    text(2, rows_ - 4, "Reinicie o EmulationStation para listar os ports copiados.", COL(cDim), cols_ - 3);
  } else text(2, rows_ - 4, "Atualize as listas de jogos no EmulationStation para ver as novas ROMs.", COL(cDim), cols_ - 3);
  drawFooter("A/B:voltar", "");
}

void UserInterface::drawModal(const std::string& title, const std::vector<std::string>& lines) {
  int w = 0;
  for (auto& l : lines) w = std::max<int>(w, decodeUtf8(l).size());
  w = std::min(cols_ - 2, std::max<int>(w, decodeUtf8(title).size()) + 4);
  int h = (int)lines.size() + 4;
  int c0 = (cols_ - w) / 2, r0 = (rows_ - h) / 2;
  rectCells(c0 - 1, r0 - 1, w + 2, h + 2, COL(cAccent));
  rectCells(c0, r0, w, h, COL(cPanel));
  text(c0 + 2, r0 + 1, title, COL(cAccent));
  for (size_t i = 0; i < lines.size(); ++i) text(c0 + 2, r0 + 3 + (int)i, lines[i], COL(cText), w - 4);
}

void UserInterface::render(const char* shotPath) {
  if (!relayout()) {  // janela sem tamanho (Wayland ainda configurando): so limpa
    SDL_SetRenderDrawColor(ren_, kBg.r, kBg.g, kBg.b, 255);
    SDL_RenderClear(ren_);
    SDL_RenderPresent(ren_);
    return;
  }
  SDL_SetRenderDrawColor(ren_, kBg.r, kBg.g, kBg.b, 255);
  SDL_RenderClear(ren_);
  switch (screen_) {
    case Screen::Menu: drawMenu(); break;
    case Screen::Ports: drawPorts(); break;
    case Screen::Systems: drawSystems(); break;
    case Screen::Games: drawGames(); break;
    case Screen::Summary: drawSummary(); break;
    case Screen::Progress: drawProgress(); break;
    case Screen::Report: drawReport(); break;
    case Screen::Mount: drawMount(); break;
  }
  if (pendingPlan_) drawModal("Aguarde", {"Calculando o plano de copia..."});
  else if (pendingScan_) drawModal("Aguarde", {"Lendo os ports instalados..."});
  if (shotPath) {  // ler antes do Present (o back buffer fica indefinido depois)
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, W_, H_, 32, SDL_PIXELFORMAT_ARGB8888);
    if (s) {
      SDL_RenderReadPixels(ren_, nullptr, SDL_PIXELFORMAT_ARGB8888, s->pixels, s->pitch);
      SDL_SaveBMP(s, shotPath);
      SDL_FreeSurface(s);
    }
  }
  SDL_RenderPresent(ren_);
}

// ---------------------------------------------------------------- script (automacao)
bool UserInterface::runScript() {
  if (scriptPos_ >= script_.size()) return false;
  Uint32 now = SDL_GetTicks();
  if (scriptWaitDone_) {
    if (queue_.running() || screen_ == Screen::Progress) return true;
    scriptWaitDone_ = false;
  }
  if (now < scriptWaitUntil_) return true;
  const std::string& t = script_[scriptPos_++];
  static const std::map<std::string, Action> m = {
      {"u", Action::Up}, {"d", Action::Down}, {"l", Action::Left}, {"r", Action::Right}, {"a", Action::Confirm},
      {"b", Action::Back}, {"x", Action::Toggle}, {"y", Action::SelectAll}, {"1", Action::PrevSource},
      {"2", Action::NextDest}, {"s", Action::Start}, {"q", Action::Quit}, {"dbg", Action::Debug}};
  if (t.compare(0, 2, "w=") == 0) scriptWaitUntil_ = now + (Uint32)atoi(t.c_str() + 2);
  else if (t == "wd") scriptWaitDone_ = true;
  else if (t.compare(0, 5, "shot=") == 0) {
    render(t.c_str() + 5);
  } else if (m.count(t)) in_->inject(m.at(t));
  return true;
}

int UserInterface::run() {
  while (!quit_) {
    if (stopRequested()) quit_ = true;  // SIGTERM/SIGHUP/SIGINT: sai cancelando com limpeza
    Action a;
    while (in_->poll(a)) handle(a);
    runScript();
    if (pendingScan_) {
      render();  // mostra "Lendo ports..." antes de varrer as pastas
      loadPorts();
      pendingScan_ = false;
    }
    if (pendingPlan_) {
      render();  // mostra "Aguarde" antes do calculo
      if (section_ == Section::Ports) buildPortPlan();
      else plan_ = queue_.plan(vols_[src_], vols_[dst_], buildSelection());
      pendingPlan_ = false;
      screen_ = Screen::Summary;
    }
    render();
    if (SDL_GetWindowFlags(win_) & SDL_WINDOW_MINIMIZED) SDL_Delay(50);
    else SDL_Delay(8);
  }
  if (queue_.running()) { queue_.cancel(); queue_.join(); }
  if (mounter_ && mounter_->unmountAll() > 0) logf("aviso: particao montada pelo app nao pode ser desmontada (ocupada)");
  return 0;
}

}  // namespace rt
