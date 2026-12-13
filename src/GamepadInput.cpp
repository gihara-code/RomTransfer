#include "GamepadInput.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include "Util.h"

namespace rt {

bool loadConfig(const std::string& path, InputConfig& c) {
  std::ifstream f(path);
  if (!f) return false;
  std::string line;
  while (std::getline(f, line)) {
    if (line.empty() || line[0] == '#') continue;
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string k = line.substr(0, eq), v = line.substr(eq + 1);
    while (!v.empty() && (v.back() == '\r' || v.back() == ' ')) v.pop_back();
    int n = atoi(v.c_str());
    if (k == "layout") c.nintendo = v != "xbox";
    else if (k == "debug") c.debug = n != 0;
    else if (k == "verify") c.verify = n != 0;
    else if (k == "js_confirm") c.jsConfirm = n;
    else if (k == "js_back") c.jsBack = n;
    else if (k == "js_toggle") c.jsToggle = n;
    else if (k == "js_all") c.jsAll = n;
    else if (k == "js_l1") c.jsL1 = n;
    else if (k == "js_r1") c.jsR1 = n;
    else if (k == "js_select") c.jsSelect = n;
    else if (k == "js_start") c.jsStart = n;
    else if (k == "log") c.logPath = v;
  }
  return true;
}

bool saveConfig(const std::string& path, const InputConfig& c) {
  std::ofstream f(path);
  if (!f) return false;
  f << "# ROM Transfer - configuracao\n"
    << "# layout: nintendo (A confirma, botao a direita) ou xbox (A confirma, botao embaixo)\n"
    << "layout=" << (c.nintendo ? "nintendo" : "xbox") << "\n"
    << "debug=" << (c.debug ? 1 : 0) << "\n"
    << "# verify=1: confere CRC32 do arquivo copiado (relendo do destino); mais seguro, mais lento\n"
    << "verify=" << (c.verify ? 1 : 0) << "\n"
    << "# joystick cru (sem mapeamento SDL): indices dos botoes\n"
    << "js_confirm=" << c.jsConfirm << "\njs_back=" << c.jsBack << "\njs_toggle=" << c.jsToggle
    << "\njs_all=" << c.jsAll << "\njs_l1=" << c.jsL1 << "\njs_r1=" << c.jsR1 << "\njs_select=" << c.jsSelect
    << "\njs_start=" << c.jsStart << "\n";
  if (!c.logPath.empty()) f << "log=" << c.logPath << "\n";
  return true;
}

bool GamepadInput::init(const InputConfig& cfg, const std::string& cfgPath) {
  cfg_ = cfg;
  cfgPath_ = cfgPath;
  if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK) != 0) {
    logf("SDL joystick init falhou: %s", SDL_GetError());
    return false;
  }
  SDL_JoystickEventState(SDL_ENABLE);
  for (int i = 0; i < SDL_NumJoysticks(); ++i) open(i);
  logf("entrada: %d joystick(s), %zu controller(s), layout=%s", SDL_NumJoysticks(), pads_.size(),
       cfg_.nintendo ? "nintendo" : "xbox");
  return true;
}

void GamepadInput::shutdown() {
  for (auto* p : pads_) SDL_GameControllerClose(p);
  for (auto* j : joys_) SDL_JoystickClose(j);
  pads_.clear();
  joys_.clear();
}

void GamepadInput::open(int idx) {
  if (SDL_IsGameController(idx)) {
    if (SDL_GameController* c = SDL_GameControllerOpen(idx)) {
      SDL_JoystickID id = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(c));
      if (padIds_.count(id)) { SDL_GameControllerClose(c); return; }
      pads_.insert(c);
      padIds_.insert(id);
      logf("controller: %s", SDL_GameControllerName(c));
      return;
    }
  }
  if (SDL_Joystick* j = SDL_JoystickOpen(idx)) {
    SDL_JoystickID id = SDL_JoystickInstanceID(j);
    if (joyIds_.count(id) || padIds_.count(id)) { SDL_JoystickClose(j); return; }
    joys_.insert(j);
    joyIds_.insert(id);
    logf("joystick cru: %s (%d botoes)", SDL_JoystickName(j), SDL_JoystickNumButtons(j));
  }
}

void GamepadInput::dir(int d, bool down) {
  if (held_[d] == down) return;
  held_[d] = down;
  if (down) {
    heldSince_[d] = lastRep_[d] = SDL_GetTicks();
    static const Action m[4] = {Action::Up, Action::Down, Action::Left, Action::Right};
    queue_.push_back(m[d]);
  }
}

void GamepadInput::button(Action a) {
  if (a == Action::Start) {
    queue_.push_back(selectHeld_ ? Action::Quit : Action::Start);
  } else if (a == Action::PrevSource && selectHeld_) {
    cfg_.nintendo = !cfg_.nintendo;
    saveConfig(cfgPath_, cfg_);
    lastRaw_ = std::string("layout -> ") + (cfg_.nintendo ? "nintendo" : "xbox");
  } else queue_.push_back(a);
}

void GamepadInput::handle(const SDL_Event& e) {
  char buf[96];
  switch (e.type) {
    case SDL_QUIT: queue_.push_back(Action::Quit); break;
    case SDL_CONTROLLERDEVICEADDED:
    case SDL_JOYDEVICEADDED: open(e.type == SDL_CONTROLLERDEVICEADDED ? e.cdevice.which : e.jdevice.which); break;
    case SDL_KEYDOWN: {
      if (e.key.repeat) break;
      snprintf(buf, sizeof buf, "tecla %s", SDL_GetKeyName(e.key.keysym.sym));
      lastRaw_ = buf;
      switch (e.key.keysym.sym) {
        case SDLK_UP: dir(0, true); break;
        case SDLK_DOWN: dir(1, true); break;
        case SDLK_LEFT: dir(2, true); break;
        case SDLK_RIGHT: dir(3, true); break;
        case SDLK_RETURN: case SDLK_z: queue_.push_back(Action::Confirm); break;
        case SDLK_ESCAPE: case SDLK_BACKSPACE: queue_.push_back(Action::Back); break;
        case SDLK_x: case SDLK_SPACE: queue_.push_back(Action::Toggle); break;
        case SDLK_a: queue_.push_back(Action::SelectAll); break;
        case SDLK_PAGEUP: case SDLK_q: queue_.push_back(Action::PrevSource); break;
        case SDLK_PAGEDOWN: case SDLK_w: queue_.push_back(Action::NextDest); break;
        case SDLK_s: queue_.push_back(Action::Start); break;
        case SDLK_TAB: queue_.push_back(Action::Debug); break;
        case SDLK_F10: queue_.push_back(Action::Quit); break;
        default: break;
      }
      break;
    }
    case SDL_KEYUP:
      if (e.key.keysym.sym == SDLK_UP) dir(0, false);
      else if (e.key.keysym.sym == SDLK_DOWN) dir(1, false);
      else if (e.key.keysym.sym == SDLK_LEFT) dir(2, false);
      else if (e.key.keysym.sym == SDLK_RIGHT) dir(3, false);
      break;
    case SDL_CONTROLLERBUTTONDOWN:
    case SDL_CONTROLLERBUTTONUP: {
      bool down = e.type == SDL_CONTROLLERBUTTONDOWN;
      auto b = (SDL_GameControllerButton)e.cbutton.button;
      if (down) {
        snprintf(buf, sizeof buf, "controller botao %s", SDL_GameControllerGetStringForButton(b));
        lastRaw_ = buf;
      }
      switch (b) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: dir(0, down); break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: dir(1, down); break;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: dir(2, down); break;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: dir(3, down); break;
        case SDL_CONTROLLER_BUTTON_BACK: selectHeld_ = down; if (down) queue_.push_back(Action::Debug); break;
        default:
          if (!down) break;
          switch (b) {
            case SDL_CONTROLLER_BUTTON_A: button(cfg_.nintendo ? Action::Back : Action::Confirm); break;
            case SDL_CONTROLLER_BUTTON_B: button(cfg_.nintendo ? Action::Confirm : Action::Back); break;
            case SDL_CONTROLLER_BUTTON_X: button(cfg_.nintendo ? Action::SelectAll : Action::Toggle); break;
            case SDL_CONTROLLER_BUTTON_Y: button(cfg_.nintendo ? Action::Toggle : Action::SelectAll); break;
            case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: button(Action::PrevSource); break;
            case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: button(Action::NextDest); break;
            case SDL_CONTROLLER_BUTTON_START: button(Action::Start); break;
            default: break;
          }
      }
      break;
    }
    case SDL_CONTROLLERAXISMOTION: {
      if (e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) {
        dir(2, e.caxis.value < -16000);
        dir(3, e.caxis.value > 16000);
      } else if (e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
        dir(0, e.caxis.value < -16000);
        dir(1, e.caxis.value > 16000);
      }
      break;
    }
    // --- joystick cru: so para dispositivos sem mapeamento de controller ---
    case SDL_JOYBUTTONDOWN:
    case SDL_JOYBUTTONUP: {
      if (padIds_.count(e.jbutton.which)) break;
      bool down = e.type == SDL_JOYBUTTONDOWN;
      int b = e.jbutton.button;
      if (down) {
        snprintf(buf, sizeof buf, "joystick cru botao %d", b);
        lastRaw_ = buf;
      }
      if (b == cfg_.jsSelect) { selectHeld_ = down; if (down) queue_.push_back(Action::Debug); }
      else if (down) {
        if (b == cfg_.jsConfirm) button(Action::Confirm);
        else if (b == cfg_.jsBack) button(Action::Back);
        else if (b == cfg_.jsToggle) button(Action::Toggle);
        else if (b == cfg_.jsAll) button(Action::SelectAll);
        else if (b == cfg_.jsL1) button(Action::PrevSource);
        else if (b == cfg_.jsR1) button(Action::NextDest);
        else if (b == cfg_.jsStart) button(Action::Start);
      }
      break;
    }
    case SDL_JOYHATMOTION: {
      if (padIds_.count(e.jhat.which)) break;
      snprintf(buf, sizeof buf, "joystick cru hat %d", e.jhat.value);
      lastRaw_ = buf;
      dir(0, e.jhat.value & SDL_HAT_UP);
      dir(1, e.jhat.value & SDL_HAT_DOWN);
      dir(2, e.jhat.value & SDL_HAT_LEFT);
      dir(3, e.jhat.value & SDL_HAT_RIGHT);
      break;
    }
    case SDL_JOYAXISMOTION: {
      if (padIds_.count(e.jaxis.which)) break;
      if (abs(e.jaxis.value) > 16000) {
        snprintf(buf, sizeof buf, "joystick cru eixo %d = %d", e.jaxis.axis, e.jaxis.value);
        lastRaw_ = buf;
      }
      if (e.jaxis.axis == 0) { dir(2, e.jaxis.value < -16000); dir(3, e.jaxis.value > 16000); }
      else if (e.jaxis.axis == 1) { dir(0, e.jaxis.value < -16000); dir(1, e.jaxis.value > 16000); }
      break;
    }
    default: break;
  }
}

bool GamepadInput::poll(Action& out) {
  SDL_Event e;
  while (SDL_PollEvent(&e)) handle(e);
  Uint32 now = SDL_GetTicks();
  static const Action m[4] = {Action::Up, Action::Down, Action::Left, Action::Right};
  for (int d = 0; d < 4; ++d) {
    if (held_[d] && now - heldSince_[d] > 400 && now - lastRep_[d] >= 80) {
      lastRep_[d] = now;
      queue_.push_back(m[d]);
    }
  }
  if (queue_.empty()) return false;
  out = queue_.front();
  queue_.pop_front();
  return true;
}

}  // namespace rt
