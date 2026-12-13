#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "CopyEngine.h"
#include "Types.h"

namespace rt {

struct SelItem {
  SelItem() = default;
  SelItem(std::string r, std::vector<std::string> e = {}) : relPath(std::move(r)), extra(std::move(e)) {}
  std::string relPath;  // relativo a romsRoot, ex. "psx/Jogo.cue" ou "snes" (diretorio inteiro)
  std::vector<std::string> extra;  // companions, tambem relativos a romsRoot
  // Ports (PortMaster): arvore completa com arquivos/pastas ocultos e pastas vazias.
  bool fullTree = false;
  // Filtro dos descendentes percorridos (rel relativo a romsRoot). false = ignora (e a subarvore).
  std::function<bool(const std::string& rel, bool isDir)> filter;
  // Pastas a criar vazias no destino se ainda nao existirem (relativas a romsRoot).
  std::vector<std::string> mkdirs;
};

struct PlanFile {
  std::string rel;
  uint64_t size = 0;
  bool exists = false;  // ja presente no destino -> sera pulado
  bool tooBig = false;  // > 4 GiB em FAT32
  bool bad = false;     // nome invalido para o FS de destino
  bool conflict = false;  // existe no destino com tamanho diferente (mantido, nunca sobrescrito)
};

struct Plan {
  bool ok = false;
  std::string error;
  std::vector<PlanFile> files;
  std::vector<std::string> dirs;  // pastas a garantir no destino (ports); pais antes dos filhos
  uint32_t conflicts = 0;         // existentes com tamanho diferente (mantidos)
  uint64_t totalBytes = 0;     // bytes a copiar (sem existentes)
  uint64_t existingBytes = 0;
  uint32_t existingCount = 0;
  uint32_t tooBigForFat = 0;
  uint32_t badNames = 0;
  uint32_t ignored = 0;        // symlinks/especiais ignorados
  uint64_t needBytes = 0, dstAvail = 0;
  bool createDstRoot = false;
  std::vector<std::string> warnings;
};

enum class QState { Idle, Running, Done, Canceled, Aborted };

struct Snapshot {
  QState state = QState::Idle;
  std::string current;
  uint64_t bytesDone = 0, bytesTotal = 0;
  uint32_t filesDone = 0, filesTotal = 0;
  uint32_t copied = 0, skipped = 0, failed = 0;
  double speed = 0;     // bytes/s (media movel)
  double elapsed = 0;   // s
  std::vector<std::string> errors;  // ultimas falhas
};

struct QueueConfig {
  bool requireDistinctDev = true;   // false so em testes
  uint64_t reserveMin = 64ull << 20;
  CopyOptions copy;                 // chunk/availFn injetaveis
  std::function<void(const std::string& rel)> onFileStart;  // hook de testes
};

class TransferQueue {
 public:
  explicit TransferQueue(QueueConfig cfg = {}) : cfg_(std::move(cfg)) {}
  ~TransferQueue();
  void setConfig(QueueConfig c) { cfg_ = std::move(c); }

  Plan plan(const Volume& src, const Volume& dst, const std::vector<SelItem>& sel) const;
  bool start(const Volume& src, const Volume& dst, const Plan& plan);
  void cancel() { cancel_ = true; }
  bool running() const { return running_.load(); }
  Snapshot snapshot();
  void join();

 private:
  void worker(Volume src, Volume dst, Plan plan);

  QueueConfig cfg_;
  std::thread th_;
  std::atomic<bool> cancel_{false};
  std::atomic<bool> running_{false};
  std::atomic<uint64_t> doneBytes_{0};  // arquivos concluidos
  std::atomic<uint64_t> curBytes_{0};   // arquivo atual
  mutable std::mutex mu_;
  Snapshot snap_;
  double t0_ = 0, lastT_ = 0, lastB_ = 0, ema_ = 0;
};

}  // namespace rt
