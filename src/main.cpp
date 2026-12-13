// ROM Transfer - copia ROMs entre microSD e armazenamento interno no ROCKNIX.
// Uso:  romtransfer [--vol ROTULO=PASTA_DO_VOLUME ...] [--win LxA]
//   --dump-ports PASTA_ROMS : lista os ports do PortMaster (diagnostico, sem interface).
//   --vol  : (testes) usa pastas como volumes (romsRoot = PASTA/roms) em vez da deteccao.
// Ambiente: RT_SCRIPT (automacao de testes), RT_MOUNTINFO, RT_STORAGE.
#include <SDL.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>

#include "GamepadInput.h"
#include "PortMasterCatalog.h"
#include "UserInterface.h"
#include "Util.h"

using namespace rt;

// Diagnostico sem interface: lista os ports encontrados em <romsRoot>/ports (somente leitura).
static int dumpPorts(const std::string& romsRoot) {
  auto ports = PortMasterCatalog::scan(romsRoot);
  printf("%zu port(s) em %s/ports\n", ports.size(), romsRoot.c_str());
  for (const auto& p : ports) {
    printf("- %s  [%s]%s%s%s\n", p.title.c_str(), p.id.c_str(), p.hasPortJson ? "" : " legado",
           p.missingLauncher ? " SEM-LAUNCHER" : "", p.missingData ? " SEM-DADOS" : "");
    std::string parts;
    for (const auto& pt : p.parts) parts += (parts.empty() ? "" : ", ") + pt.name + (pt.isDir ? "/" : "");
    printf("    partes: %s\n", parts.c_str());
    printf("    total %s (dados %s, saves %s em %u arq.), %u arquivos\n", humanBytes(p.sizeAll).c_str(), humanBytes(p.sizeData).c_str(),
           humanBytes(p.sizeSaves).c_str(), p.saveFiles, p.filesAll);
    for (const auto& r : p.runtimes) printf("    runtime: %s\n", r.c_str());
    for (const auto& f : p.fixedPaths) printf("    caminho fixo: %s\n", f.c_str());
    for (const auto& s : p.sharedWith) printf("    pasta compartilhada com: %s\n", s.c_str());
    for (const auto& m : p.missingItems) printf("    item ausente: %s\n", m.c_str());
    if (p.ignored) printf("    ignorados (symlink/especial): %u\n", p.ignored);
  }
  return 0;
}

int main(int argc, char** argv) {
  for (int i = 1; i + 1 < argc; ++i)
    if (!strcmp(argv[i], "--dump-ports")) return dumpPorts(argv[i + 1]);
  InputConfig ic;
  const std::string cfgPath = "romtransfer.cfg";
  bool haveCfg = loadConfig(cfgPath, ic);
  if (!haveCfg) saveConfig(cfgPath, ic);
  if (!ic.logPath.empty()) logInit(ic.logPath);

  UiOptions uo;
  for (int i = 1; i < argc; ++i) {
    if (!strcmp(argv[i], "--vol") && i + 1 < argc) {
      std::string a = argv[++i];
      if (!getenv("RT_ALLOW_VOL")) {  // so para testes: desliga a deteccao e a checagem de st_dev
        fprintf(stderr, "--vol ignorado (defina RT_ALLOW_VOL=1 para testes)\n");
        continue;
      }
      size_t eq = a.find('=');
      Volume v;
      v.label = eq == std::string::npos ? a : a.substr(0, eq);
      v.mountPoint = eq == std::string::npos ? a : a.substr(eq + 1);
      v.romsRoot = v.mountPoint + "/roms";
      v.fs = fsKindOfPath(v.mountPoint);
      uo.fixedVolumes.push_back(v);
      uo.queue.requireDistinctDev = false;  // pastas de teste no mesmo filesystem
    } else if (!strcmp(argv[i], "--win") && i + 1 < argc) {
      sscanf(argv[++i], "%dx%d", &uo.winW, &uo.winH);
    } else if (!strcmp(argv[i], "--fs") && i + 1 < argc) {
      // forca o tipo de FS dos volumes de teste (vfat|ext4|exfat)
      std::string t = argv[++i];
      for (auto& v : uo.fixedVolumes) v.fs = fsKindFromName(t);
    }
  }
  if (const char* s = getenv("RT_SCRIPT")) uo.script = s;
  if (const char* s = getenv("RT_MOUNTINFO")) uo.detector.mountinfo = s;
  if (const char* s = getenv("RT_STORAGE")) uo.detector.storage = s;

  uo.queue.copy.verify = ic.verify;
  installSignalHandlers();
  logf("ROM Transfer iniciado (uid=%d, verify=%d)", (int)getuid(), (int)ic.verify);
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) {
    logf("SDL_Init: %s", SDL_GetError());
    fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
    return 1;
  }
  GamepadInput in;
  in.init(ic, cfgPath);
  int rc = 1;
  {
    UserInterface ui;
    if (ui.init(uo, &in)) rc = ui.run();
    else fprintf(stderr, "falha ao iniciar a interface (ver log)\n");
  }
  in.shutdown();
  SDL_Quit();
  return rc;
}
