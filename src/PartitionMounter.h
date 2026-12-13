#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace rt {

// Particao de dados presente mas NAO montada (ex.: 2o cartao SD no X55: o automount do ROCKNIX monta so um).
struct MountCandidate {
  std::string name;    // mmcblk1p1
  std::string dev;     // /dev/mmcblk1p1
  std::string disk;    // mmcblk1
  std::string fstype;  // ext4 | vfat | exfat | ntfs
  std::string label;   // rotulo (by-label) ou ""
  std::string target;  // ponto de montagem proposto: /var/media/<rotulo>
  uint64_t bytes = 0;
};

struct MounterConfig {
  std::string partitions = "/proc/partitions";
  std::string mountinfo = "/proc/self/mountinfo";
  std::string sysRoot = "/sys";
  std::string devRoot = "/dev";
  std::string labelDir = "/dev/disk/by-label";
  std::string mountBase = "/var/media";  // /media -> /var/media no ROCKNIX; o StorageDetector enxerga aqui
  uint64_t minBytes = 1ull << 30;        // ignora particoes < 1 GiB
};

// Monta/desmonta SO particoes de dados escolhidas pelo usuario. Nunca formata, nunca grava no dispositivo
// alem do que o kernel faz ao montar. Exclui o disco do sistema (/flash, /storage, /), discos com boot0/boot1
// (eMMC de sistema/Android), particoes ja montadas e filesystems desconhecidos.
class PartitionMounter {
 public:
  explicit PartitionMounter(MounterConfig cfg = {}) : cfg_(std::move(cfg)) {}
  ~PartitionMounter() { unmountAll(); }
  PartitionMounter(const PartitionMounter&) = delete;
  PartitionMounter& operator=(const PartitionMounter&) = delete;

  std::vector<MountCandidate> candidates() const;
  // Revalida o candidato (ainda desmontado, ainda elegivel) e monta em c.target. false + err em falha.
  bool mount(const MountCandidate& c, std::string& err);
  // Desmonta (sync + umount sem forcar) o que ESTE objeto montou, remove o diretorio que criou.
  // Retorna quantos nao puderam ser desmontados (ocupados).
  int unmountAll();
  const std::vector<std::string>& mounted() const { return mounted_; }

  // Deteccao do tipo pelo superbloco (exposto para teste). "" = desconhecido/nao suportado.
  static std::string detectFs(const std::string& devPath);
  static std::string sanitizeName(const std::string& s);

 private:
  MounterConfig cfg_;
  std::vector<std::string> mounted_;
  std::vector<bool> created_;
};

}  // namespace rt
