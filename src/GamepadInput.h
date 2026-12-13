// Entrada: SDL_GameController com fallback para joystick cru e teclado (testes no host).
#pragma once
#include <SDL.h>

#include <deque>
#include <set>
#include <string>

namespace rt {

enum class Action { None, Up, Down, Left, Right, Confirm, Back, Toggle, SelectAll, PrevSource, NextDest, Start, Quit, Debug };

struct InputConfig {
  bool nintendo = true;  // A (confirma) fica a direita: SDL "B"; X/Y idem
  bool debug = false;    // mostra a ultima entrada crua na tela
  bool verify = false;   // CRC32 apos copiar (mais lento)
  // Joystick cru (sem mapeamento SDL): indices de botao
  int jsConfirm = 1, jsBack = 0, jsToggle = 3, jsAll = 2, jsL1 = 4, jsR1 = 5, jsSelect = 6, jsStart = 7;
  std::string logPath;
};

bool loadConfig(const std::string& path, InputConfig& c);
bool saveConfig(const std::string& path, const InputConfig& c);

class GamepadInput {
 public:
  bool init(const InputConfig& cfg, const std::string& cfgPath);
  void shutdown();
  // Processa eventos SDL e devolve proxima acao (false se nenhuma).
  bool poll(Action& out);
  const std::string& lastRaw() const { return lastRaw_; }
  bool nintendo() const { return cfg_.nintendo; }
  bool hasPad() const { return !pads_.empty() || !joys_.empty(); }
  void inject(Action a) { queue_.push_back(a); }

 private:
  void open(int idx);
  void handle(const SDL_Event& e);
  void dir(int d, bool down);
  void button(Action a);

  InputConfig cfg_;
  std::string cfgPath_;
  std::set<SDL_GameController*> pads_;
  std::set<SDL_Joystick*> joys_;
  std::set<SDL_JoystickID> padIds_, joyIds_;
  std::deque<Action> queue_;
  bool held_[4] = {false, false, false, false};
  Uint32 heldSince_[4] = {0, 0, 0, 0}, lastRep_[4] = {0, 0, 0, 0};
  bool selectHeld_ = false;
  std::string lastRaw_ = "(nenhuma entrada)";
};

}  // namespace rt
