#pragma once
#include <SDL.h>

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "GamepadInput.h"
#include "PartitionMounter.h"
#include "PortMasterCatalog.h"
#include "RomCatalog.h"
#include "StorageDetector.h"
#include "TransferQueue.h"

namespace rt {

struct UiOptions {
  std::vector<Volume> fixedVolumes;  // se nao vazio, substitui a deteccao (testes manuais)
  DetectorConfig detector;
  MounterConfig mounter;  // montagem de particoes desmontadas (2o cartao)
  DestEnv portEnv;        // vista Merged para checar runtimes/PortMaster (testes); vazio = detectar
  QueueConfig queue;
  std::string script;     // RT_SCRIPT: "d,d,a,shot=/tmp/x.bmp,q" (automacao/screenshots)
  int winW = 0, winH = 0; // 0 = tela cheia
};

class UserInterface {
 public:
  bool init(const UiOptions& opt, GamepadInput* in);
  int run();
  ~UserInterface();

 private:
  enum class Screen { Menu, Systems, Games, Ports, Summary, Progress, Report, Mount };
  struct Color { Uint8 r, g, b; };

  void refreshVolumes();
  void loadSystems();
  void loadGames();
  void loadPorts();
  void refreshPortStates();
  void reloadForSource();
  void buildPortPlan();
  Screen sectionScreen() const { return section_ == Section::Ports ? Screen::Ports : Screen::Systems; }
  void cycleSource();
  void cycleDest();
  bool volumesOk() const;
  std::vector<SelItem> buildSelection() const;
  size_t markedCount() const { return sel_.size(); }

  void handle(Action a);
  void render(const char* shotPath = nullptr);
  void drawHeader(const char* title);
  void drawFooter(const std::string& l1, const std::string& l2);
  void drawSystems();
  void drawGames();
  void drawMenu();
  void drawPorts();
  void drawPortDetail();
  void drawMount();
  void refreshMountCands();
  void doMount();
  void drawSummary();
  void drawProgress();
  void drawReport();
  void drawModal(const std::string& title, const std::vector<std::string>& lines);

  void text(int col, int row, const std::string& s, Color c, int maxCols = -1);
  void textRight(int rightCol, int row, const std::string& s, Color c);
  void rect(int x, int y, int w, int h, Color c);
  void rectCells(int col, int row, int cols, int rows, Color c);
  std::string fit(const std::string& s, int cols, bool middle = false) const;
  int listRows() const { return rows_ > 8 ? rows_ - 7 : 1; }
  void scrollTo(int idx, int& top, int count);

  bool runScript();
  bool relayout();

  UiOptions opt_;
  GamepadInput* in_ = nullptr;
  SDL_Window* win_ = nullptr;
  SDL_Renderer* ren_ = nullptr;
  SDL_Texture* font_ = nullptr;
  int W_ = 0, H_ = 0, scale_ = 1, cw_ = 8, ch_ = 16, cols_ = 80, rows_ = 30;
  bool quit_ = false;

  std::unique_ptr<StorageDetector> det_;
  std::vector<Volume> vols_;
  int src_ = -1, dst_ = -1;
  std::vector<SystemDir> systems_;
  std::vector<RomEntry> games_;
  std::string curSys_;
  int cursor_ = 0, top_ = 0, gcursor_ = 0, gtop_ = 0;
  std::map<std::string, SelItem> sel_;     // chave = relPath
  std::map<std::string, uint64_t> selSize_;  // tamanho conhecido (jogos individuais)

  enum class Section { Roms, Ports };
  Section section_ = Section::Roms;
  std::vector<PortInfo> ports_;
  std::vector<DestState> pstate_;
  std::set<std::string> psel_;
  PortMode pmode_ = PortMode::Full;
  int pcursor_ = 0, ptop_ = 0, menuCursor_ = 0;
  bool pendingScan_ = false, showDetail_ = false;

  std::unique_ptr<PartitionMounter> mounter_;  // so no modo real (fixedVolumes vazio)
  std::vector<MountCandidate> mcands_;
  int mcursor_ = 0;
  bool confirmMount_ = false;
  std::string mountMsg_;

  Screen screen_ = Screen::Menu;
  TransferQueue queue_;
  Plan plan_;
  bool pendingPlan_ = false;
  bool confirmCancel_ = false;
  bool mergedAck_ = false;
  bool showDebug_ = false;
  std::string toast_;
  Uint32 toastUntil_ = 0;
  Snapshot final_;

  std::vector<std::string> script_;
  size_t scriptPos_ = 0;
  Uint32 scriptWaitUntil_ = 0;
  bool scriptWaitDone_ = false;
};

}  // namespace rt
