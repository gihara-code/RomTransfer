// Testes automatizados do nucleo (sem SDL). Usam apenas diretorios temporarios.
#include <fcntl.h>
#include <ftw.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <random>
#include <set>
#include <sstream>

#include "CopyEngine.h"
#include "PartitionMounter.h"
#include "PortMasterCatalog.h"
#include "RomCatalog.h"
#include "StorageDetector.h"
#include "TransferQueue.h"
#include "Util.h"

using namespace rt;

static int g_fail = 0, g_checks = 0;
#define CHECK(c)                                                         \
  do {                                                                   \
    ++g_checks;                                                          \
    if (!(c)) { ++g_fail; printf("  FALHOU %s:%d: %s\n", __FILE__, __LINE__, #c); } \
  } while (0)

static std::string g_tmp;
static int rmcb(const char* p, const struct stat*, int, struct FTW*) { remove(p); return 0; }

static std::string mk(const std::string& rel) {
  std::string p = g_tmp + "/" + rel;
  std::string cur;
  for (const auto& c : splitPath(p)) {
    cur += (cur.empty() && p[0] == '/' ? "" : "") + c + "/";
    mkdir(cur.c_str(), 0755);
  }
  return p;
}
static void wr(const std::string& path, const std::string& data) {
  std::string d = path.substr(0, path.rfind('/'));
  mk(d.substr(g_tmp.size() + 1));
  std::ofstream(path, std::ios::binary) << data;
}
static std::string rd(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
static bool exists(const std::string& p) { struct stat st; return lstat(p.c_str(), &st) == 0; }
static std::string randomData(size_t n, unsigned seed) {
  std::mt19937 g(seed);
  std::string s(n, 0);
  for (auto& c : s) c = (char)g();
  return s;
}
// Procura temporarios residuais
static int countTemps(const std::string& dir) {
  int n = 0;
  std::function<void(const std::string&)> walk = [&](const std::string& d) {
    std::string cmd;
    FILE* f = popen(("find '" + d + "' -name '*.rt-part' 2>/dev/null").c_str(), "r");
    char b[512];
    while (f && fgets(b, sizeof b, f)) ++n;
    if (f) pclose(f);
  };
  walk(dir);
  return n;
}
static std::string treeHash(const std::string& dir) {
  std::string out;
  FILE* f = popen(("cd '" + dir + "' && find . -type f -o -type l | sort | xargs -r -d '\\n' sha1sum 2>/dev/null | sha1sum").c_str(), "r");
  char b[128];
  if (f && fgets(b, sizeof b, f)) out = b;
  if (f) pclose(f);
  return out;
}

struct Fix {
  std::string src, dst;
  int sfd, dfd;
  Fix(const std::string& name) {
    src = mk(name + "/src");
    dst = mk(name + "/dst");
    sfd = CopyEngine::openRoot(src);
    dfd = CopyEngine::openRoot(dst);
  }
  ~Fix() { close(sfd); close(dfd); }
};

static std::atomic<bool> noCancel{false};

static void testUtil() {
  printf("util\n");
  CHECK(validComponent("Super Mario.sfc", FsKind::Vfat));
  CHECK(!validComponent("", FsKind::Ext4));
  CHECK(!validComponent("..", FsKind::Ext4));
  CHECK(!validComponent("a/b", FsKind::Ext4));
  CHECK(!validComponent("x.rt-part", FsKind::Ext4));
  CHECK(validComponent("a:b", FsKind::Ext4));
  CHECK(!validComponent("a:b", FsKind::Vfat));
  CHECK(!validComponent("a?", FsKind::Exfat));
  CHECK(!validComponent("name.", FsKind::Vfat));
  CHECK(validRelPath("snes/a/b.sfc", FsKind::Vfat));
  CHECK(!validRelPath("/etc/passwd", FsKind::Ext4));
  CHECK(!validRelPath("snes/../../etc", FsKind::Ext4));
  CHECK(!validRelPath("snes//a", FsKind::Ext4));
}

static void testDetector() {
  printf("detector\n");
  std::string base = mk("det");
  mk("det/storage/games-internal/roms");
  mk("det/storage/games-external/roms");
  mk("det/storage/roms");
  mk("det/media/My Card/roms");
  mk("det/flash");
  // sysfs falso: mmcblk1 = SD
  mk("det/sys/devices/platform/mmc_host/mmc1/mmc1:0001/block/mmcblk1/mmcblk1p1");
  mk("det/sys/devices/platform/mmc_host/mmc1/mmc1:0001/block/mmcblk1/device");
  wr(base + "/sys/devices/platform/mmc_host/mmc1/mmc1:0001/block/mmcblk1/device/type", "SD\n");
  mk("det/sys/dev/block");
  symlink("../../devices/platform/mmc_host/mmc1/mmc1:0001/block/mmcblk1/mmcblk1p1", (base + "/sys/dev/block/179:1").c_str());
  std::string mi;
  mi += "20 1 179:2 / / rw - ext4 /dev/root rw\n";
  mi += "21 20 179:1 / " + base + "/flash rw - vfat /dev/mmcblk0p1 rw\n";
  mi += "22 20 179:2 / " + base + "/storage rw - ext4 /dev/mmcblk0p2 rw\n";
  mi += "23 22 179:1 / " + base + "/storage/games-external rw - vfat /dev/mmcblk1p1 rw\n";
  mi += "24 22 179:1 /roms " + base + "/storage/roms rw - vfat /dev/mmcblk1p1 rw\n";   // bind alias
  mi += "25 22 0:50 / " + base + "/storage/roms rw - overlay overlay rw\n";            // merged
  mi += "26 20 8:1 / " + base + "/media/My\\040Card rw - exfat /dev/sda1 rw\n";
  mi += "28 20 179:129 / " + base + "/var/media/GAMES rw - exfat /dev/mmcblk1p1 rw\n";   // 2o cartao (ROCKNIX: /media -> /var/media)
  mi += "27 20 0:30 / /tmp rw - tmpfs tmpfs rw\n";
  wr(base + "/mountinfo", mi);
  DetectorConfig c;
  c.mountinfo = base + "/mountinfo";
  c.sysRoot = base + "/sys";
  c.labelDir = base + "/nolabels";
  c.storage = base + "/storage";
  c.mediaRoots = {base + "/media", base + "/var/media"};
  StorageDetector d(c);
  auto v = d.scan();
  CHECK(v.size() == 4);
  CHECK(d.mergedActive());
  bool sawFlash = false, sawAlias = false, sawInt = false, sawExt = false, sawUsb = false;
  for (auto& x : v) {
    if (x.mountPoint == base + "/flash") sawFlash = true;
    if (x.mountPoint == base + "/storage/roms") sawAlias = true;
    if (x.isStorage && x.fs == FsKind::Ext4 && x.romsRoot == base + "/storage/games-internal/roms") sawInt = true;
    if (x.mountPoint == base + "/storage/games-external" && x.fs == FsKind::Vfat && x.media == Media::MicroSD &&
        x.romsRoot == base + "/storage/games-external/roms" && x.hasRoms) sawExt = true;
    if (x.mountPoint == base + "/media/My Card" && x.fs == FsKind::Exfat) sawUsb = true;
  }
  CHECK(!sawFlash);
  CHECK(!sawAlias);
  CHECK(sawInt);
  CHECK(sawExt);
  CHECK(sawUsb);
  bool sawVar = false;
  for (auto& x : v) if (x.mountPoint == base + "/var/media/GAMES" && x.fs == FsKind::Exfat && x.romsRoot == base + "/var/media/GAMES/roms") sawVar = true;
  CHECK(sawVar);
  // equivalencia por id
  CHECK(StorageDetector::equivalent(v[0], v[0]));
  auto e = StorageDetector::parseMountinfo("1 0 8:1 / /a\\040b rw - ext4 /dev/x rw\nlixo\n");
  CHECK(e.size() == 1 && e[0].mountPoint == "/a b");
}

static void testCopyBasic() {
  printf("copy basico\n");
  Fix f("cb");
  std::string big = randomData(5u << 20, 1);
  wr(f.src + "/snes/Game One.sfc", big);
  wr(f.src + "/snes/sub/dir/x.bin", "abc");
  CopyOptions o;
  std::string det;
  CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "snes/Game One.sfc", FsKind::Ext4, noCancel, o, &det) == CopyResult::Copied);
  CHECK(rd(f.dst + "/snes/Game One.sfc") == big);
  struct stat a, b;
  stat((f.src + "/snes/Game One.sfc").c_str(), &a);
  stat((f.dst + "/snes/Game One.sfc").c_str(), &b);
  CHECK(a.st_mtime == b.st_mtime);
  CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "snes/sub/dir/x.bin", FsKind::Ext4, noCancel, o) == CopyResult::Copied);
  CHECK(rd(f.dst + "/snes/sub/dir/x.bin") == "abc");
  CHECK(countTemps(f.dst) == 0);
  // origem intacta
  CHECK(rd(f.src + "/snes/Game One.sfc") == big);
}

static void testExisting() {
  printf("existentes\n");
  Fix f("ex");
  wr(f.src + "/gba/a.gba", "AAAA");
  wr(f.src + "/gba/b.gba", "BBBB");
  wr(f.dst + "/gba/a.gba", "AAAA");       // igual
  wr(f.dst + "/gba/b.gba", "outro-dado"); // diferente
  CopyOptions o;
  CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "gba/a.gba", FsKind::Ext4, noCancel, o) == CopyResult::SkippedExists);
  CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "gba/b.gba", FsKind::Ext4, noCancel, o) == CopyResult::SkippedDiffers);
  CHECK(rd(f.dst + "/gba/b.gba") == "outro-dado");  // nunca sobrescreve
  CHECK(countTemps(f.dst) == 0);
}

static void testSecurity() {
  printf("symlinks/travessia\n");
  Fix f("sec");
  std::string outside = mk("sec/outside");
  wr(outside + "/secret.txt", "segredo");
  wr(f.src + "/snes/real.sfc", "R");
  symlink((outside + "/secret.txt").c_str(), (f.src + "/snes/link.sfc").c_str());
  symlink(outside.c_str(), (f.src + "/evil").c_str());
  CopyOptions o;
  CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "snes/link.sfc", FsKind::Ext4, noCancel, o) == CopyResult::Unsafe);
  CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "evil/secret.txt", FsKind::Ext4, noCancel, o) == CopyResult::Unsafe);
  CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "../outside/secret.txt", FsKind::Ext4, noCancel, o) == CopyResult::Unsafe);
  CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "/etc/passwd", FsKind::Ext4, noCancel, o) == CopyResult::Unsafe);
  CHECK(!exists(f.dst + "/snes/link.sfc"));
  CHECK(!exists(f.dst + "/evil"));
  // diretorio de destino que e symlink para fora: nao deve seguir
  std::string trap = mk("sec/trap");
  symlink(trap.c_str(), (f.dst + "/snes").c_str());
  CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "snes/real.sfc", FsKind::Ext4, noCancel, o) != CopyResult::Copied);
  CHECK(!exists(trap + "/real.sfc"));
  CHECK(countTemps(g_tmp + "/sec") == 0);
}

static void testFat() {
  printf("FAT32\n");
  Fix f("fat");
  wr(f.src + "/psx/ok.bin", "x");
  wr(f.src + "/psx/a:b.bin", "x");
  int fd = open((f.src + "/psx/huge.bin").c_str(), O_CREAT | O_WRONLY, 0644);
  ftruncate(fd, 4294967296ull);  // 4 GiB (esparso) > limite FAT
  close(fd);
  fd = open((f.src + "/psx/edge.bin").c_str(), O_CREAT | O_WRONLY, 0644);
  ftruncate(fd, 4294967295ull);
  close(fd);
  CopyOptions o;
  o.availFn = [](int) { return (uint64_t)1 << 40; };
  CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "psx/huge.bin", FsKind::Vfat, noCancel, o) == CopyResult::TooBigForFat);
  CHECK(!exists(f.dst + "/psx/huge.bin"));
  CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "psx/a:b.bin", FsKind::Vfat, noCancel, o) == CopyResult::BadName);
  CHECK(!exists(f.dst + "/psx/a:b.bin"));
  CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "psx/a:b.bin", FsKind::Ext4, noCancel, o) == CopyResult::Copied);
  CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "psx/ok.bin", FsKind::Vfat, noCancel, o) == CopyResult::Copied);
  unlink((f.src + "/psx/huge.bin").c_str());
  unlink((f.src + "/psx/edge.bin").c_str());
}

static void testSpaceAndErrors() {
  printf("espaco/erros\n");
  Fix f("sp");
  wr(f.src + "/a/big.bin", randomData(1u << 20, 7));
  CopyOptions o;
  o.availFn = [](int) { return (uint64_t)1000; };
  CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "a/big.bin", FsKind::Ext4, noCancel, o) == CopyResult::NoSpace);
  CHECK(!exists(f.dst + "/a/big.bin"));
  CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "a/nao-existe.bin", FsKind::Ext4, noCancel, CopyOptions{}) == CopyResult::IoError);
  CHECK(countTemps(f.dst) == 0);
  if (geteuid() != 0) {
    chmod((f.dst + "/a").c_str(), 0555);
    CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "a/big.bin", FsKind::Ext4, noCancel, CopyOptions{}) == CopyResult::PermissionDenied);
    chmod((f.dst + "/a").c_str(), 0755);
  } else printf("  (permissao pulada: root)\n");
}

static void testCancel() {
  printf("cancelamento\n");
  Fix f("cn");
  wr(f.src + "/x/big.bin", randomData(8u << 20, 3));
  std::atomic<bool> cancel{false};
  CopyOptions o;
  o.chunk = 64 << 10;
  o.onBytes = [&](uint64_t b) { if (b >= (2u << 20)) cancel = true; };
  CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "x/big.bin", FsKind::Ext4, cancel, o) == CopyResult::Canceled);
  CHECK(!exists(f.dst + "/x/big.bin"));
  CHECK(countTemps(f.dst) == 0);
  // apos cancelar, copiar de novo funciona
  cancel = false;
  CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "x/big.bin", FsKind::Ext4, cancel, CopyOptions{}) == CopyResult::Copied);
}

static Volume vol(const std::string& root, FsKind fs = FsKind::Ext4, const std::string& id = "") {
  Volume v;
  v.id = id;
  v.label = "t";
  v.mountPoint = root;
  v.romsRoot = root + "/roms";
  v.fs = fs;
  v.total = 100ull << 30;
  v.avail = 50ull << 30;
  return v;
}

static void waitDone(TransferQueue& q) {
  while (q.running()) usleep(2000);
  q.join();
}

static void testQueue() {
  printf("fila\n");
  std::string S = mk("q/S/roms"), D = mk("q/D/roms");
  S = g_tmp + "/q/S"; D = g_tmp + "/q/D";
  wr(S + "/roms/snes/a.sfc", randomData(300000, 11));
  wr(S + "/roms/snes/b.sfc", randomData(200000, 12));
  wr(S + "/roms/snes/images/a.png", "png");
  wr(S + "/roms/psx/g.cue", "FILE \"g.bin\" BINARY\n  TRACK 01 MODE2/2352\n");
  wr(S + "/roms/psx/g.bin", randomData(100000, 13));
  wr(D + "/roms/snes/a.sfc", std::string(300000, 'x'));  // diferente -> mantido
  symlink("/etc/passwd", (S + "/roms/snes/evil.sfc").c_str());
  std::string before = treeHash(S);

  QueueConfig qc;
  qc.requireDistinctDev = false;  // tmp compartilha filesystem
  qc.reserveMin = 0;
  TransferQueue q(qc);
  Volume vs = vol(S), vd = vol(D);
  std::vector<SelItem> sel = {{"snes", {}}, {"psx/g.cue", {"psx/g.bin"}}};
  Plan p = q.plan(vs, vd, sel);
  CHECK(p.ok);
  CHECK(p.files.size() == 5);  // a,b,images/a.png,g.cue,g.bin (evil ignorado)
  CHECK(p.existingCount == 1);
  CHECK(p.ignored == 1);
  CHECK(q.start(vs, vd, p));
  waitDone(q);
  Snapshot s = q.snapshot();
  CHECK(s.state == QState::Done);
  CHECK(s.copied == 4);
  CHECK(s.skipped == 1);
  CHECK(s.failed == 0);
  CHECK(rd(D + "/roms/snes/b.sfc") == rd(S + "/roms/snes/b.sfc"));
  CHECK(rd(D + "/roms/psx/g.bin") == rd(S + "/roms/psx/g.bin"));
  CHECK(rd(D + "/roms/snes/a.sfc") == std::string(300000, 'x'));
  CHECK(!exists(D + "/roms/snes/evil.sfc"));
  CHECK(treeHash(S) == before);  // origem intacta
  CHECK(countTemps(D) == 0);
  // segunda execucao: tudo pulado, nada novo
  Plan p2 = q.plan(vs, vd, sel);
  CHECK(p2.ok && p2.existingCount == 5 && p2.totalBytes == 0);
}

static void testQueueRefusals() {
  printf("volumes equivalentes/espaco\n");
  std::string A = mk("qr/A"); mk("qr/A/roms/snes");
  wr(A + "/roms/snes/a.sfc", "A");
  mk("qr/B");
  symlink((A + "/roms").c_str(), (g_tmp + "/qr/B/roms").c_str());  // alias para a mesma pasta
  std::string C = mk("qr/C"); mk("qr/C/roms");
  std::vector<SelItem> sel = {{"snes", {}}};
  { // mesmo id
    QueueConfig qc; qc.requireDistinctDev = false;
    TransferQueue q(qc);
    CHECK(!q.plan(vol(A, FsKind::Ext4, "8:1"), vol(C, FsKind::Ext4, "8:1"), sel).ok);
    // alias por symlink/bind: mesmo (dev, ino)
    CHECK(!q.plan(vol(A), vol(g_tmp + "/qr/B"), sel).ok);
    // origem == destino
    CHECK(!q.plan(vol(A), vol(A), sel).ok);
  }
  { // padrao: mesmo st_dev recusa
    TransferQueue q;
    Plan p = q.plan(vol(A), vol(C), sel);
    CHECK(!p.ok);
    CHECK(p.error.find("mesmo volume") != std::string::npos);
  }
  { // espaco insuficiente
    QueueConfig qc; qc.requireDistinctDev = false; qc.reserveMin = 0;
    qc.copy.availFn = [](int) { return (uint64_t)1; };
    TransferQueue q(qc);
    Plan p = q.plan(vol(A), vol(C), sel);
    CHECK(!p.ok);
    CHECK(p.error.find("Espaco insuficiente") != std::string::npos);
    CHECK(!q.start(vol(A), vol(C), p));
  }
  { // destino somente leitura
    QueueConfig qc; qc.requireDistinctDev = false;
    TransferQueue q(qc);
    Volume d = vol(C); d.readOnly = true;
    CHECK(!q.plan(vol(A), d, sel).ok);
  }
}

static void testQueueCancel() {
  printf("fila: cancelamento\n");
  std::string S = mk("qc/S/roms/snes"), D = mk("qc/D");
  S = g_tmp + "/qc/S"; D = g_tmp + "/qc/D";
  for (int i = 0; i < 6; ++i) wr(S + "/roms/snes/g" + std::to_string(i) + ".sfc", randomData(2u << 20, 20 + i));
  QueueConfig qc;
  qc.requireDistinctDev = false;
  qc.reserveMin = 0;
  qc.copy.chunk = 32 << 10;
  TransferQueue* qp = nullptr;
  std::atomic<int> started{0};
  qc.copy.onBytes = [&](uint64_t b) {  // cancela no meio do 3o arquivo
    if (started.load() == 3 && b > (512u << 10) && qp) qp->cancel();
  };
  qc.onFileStart = [&](const std::string&) { ++started; };
  TransferQueue q(qc);
  qp = &q;
  Volume vs = vol(S), vd = vol(D);
  Plan p = q.plan(vs, vd, {{"snes", {}}});
  CHECK(p.ok && p.files.size() == 6);
  CHECK(q.start(vs, vd, p));
  waitDone(q);
  Snapshot s = q.snapshot();
  CHECK(s.state == QState::Canceled);
  CHECK(s.copied == 2);
  CHECK(!exists(D + "/roms/snes/g2.sfc"));
  CHECK(!exists(D + "/roms/snes/g3.sfc"));
  CHECK(countTemps(D) == 0);
  CHECK(rd(D + "/roms/snes/g0.sfc") == rd(S + "/roms/snes/g0.sfc"));
  CHECK(exists(S + "/roms/snes/g2.sfc"));  // origem intacta
}

static void testCatalogChain() {
  printf("catalogo: m3u->cue->bin, ausentes, case\n");
  std::string R = mk("cat2/roms");
  R = g_tmp + "/cat2/roms";
  wr(R + "/psx/Multi.m3u", "Disc1.cue\nDisc2.cue\n");
  wr(R + "/psx/Disc1.cue", "FILE \"Disc1.bin\" BINARY\n");
  wr(R + "/psx/Disc2.cue", "FILE \"disc2.BIN\" BINARY\n");  // caixa diferente do arquivo real
  wr(R + "/psx/Disc1.bin", "11111");
  wr(R + "/psx/Disc2.bin", "222");
  wr(R + "/psx/Falta.cue", "FILE \"nao-existe.bin\" BINARY\n");
  auto g = RomCatalog::games(R, "psx");
  std::set<std::string> gn;
  for (auto& e : g) gn.insert(e.name);
  CHECK(gn == std::set<std::string>({"Multi.m3u", "Falta.cue"}));  // cues e bins ficam ocultos
  for (auto& e : g) {
    if (e.name == "Multi.m3u") {
      std::set<std::string> c(e.companions.begin(), e.companions.end());
      CHECK(c == std::set<std::string>({"Disc1.cue", "Disc2.cue", "Disc1.bin", "Disc2.bin"}));
      CHECK(!e.missing && !e.unsafe);
    }
    if (e.name == "Falta.cue") CHECK(e.missing);
  }
}

static void testWorkerSafety() {
  printf("fila: troca de volume, orfaos, nomes FAT, verify\n");
  QueueConfig qc;
  qc.requireDistinctDev = false;
  qc.reserveMin = 0;
  std::string S = mk("ws/S/roms/snes"), D = mk("ws/D");
  S = g_tmp + "/ws/S"; D = g_tmp + "/ws/D";
  wr(S + "/roms/snes/a.sfc", randomData(100000, 41));
  wr(S + "/roms/snes/b:c.sfc", "x");
  { // dev esperado diferente (cartao removido/trocado): aborta e NAO cria a pasta de roms
    TransferQueue q(qc);
    Volume vs = vol(S), vd = vol(D);
    vd.dev = 12345;
    Plan p = q.plan(vs, vd, {{"snes/a.sfc", {}}});
    CHECK(p.ok && p.createDstRoot);
    CHECK(q.start(vs, vd, p));
    waitDone(q);
    CHECK(q.snapshot().state == QState::Aborted);
    CHECK(!exists(D + "/roms"));
  }
  { // orfao de execucao morta e removido; temp de PID vivo (o nosso) fica; nomes FAT invalidos sao contados
    mk("ws/D/roms/snes");
    wr(D + "/roms/snes/.rtp-999999-1.rt-part", "lixo");
    char mine[96];
    snprintf(mine, sizeof mine, "/.rtp-%d-77.rt-part", (int)getpid());
    wr(D + "/roms/snes" + mine, "meu");
    TransferQueue q(qc);
    Volume vs = vol(S), vd = vol(D, FsKind::Vfat);
    Plan p = q.plan(vs, vd, {{"snes", {}}});
    CHECK(p.ok && p.badNames == 1);
    CHECK(q.start(vs, vd, p));
    waitDone(q);
    Snapshot s = q.snapshot();
    CHECK(s.state == QState::Done && s.copied == 1 && s.failed == 1);
    CHECK(!exists(D + "/roms/snes/.rtp-999999-1.rt-part"));
    CHECK(exists(D + "/roms/snes" + mine));
    CHECK(!exists(D + "/roms/snes/b:c.sfc"));
    CHECK(rd(D + "/roms/snes/a.sfc") == rd(S + "/roms/snes/a.sfc"));
  }
  { // verificacao CRC ligada
    Fix f("vf");
    wr(f.src + "/x/v.bin", randomData(3u << 20, 5));
    CopyOptions o;
    o.verify = true;
    CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "x/v.bin", FsKind::Ext4, noCancel, o) == CopyResult::Copied);
    CHECK(rd(f.dst + "/x/v.bin") == rd(f.src + "/x/v.bin"));
    CHECK(crc32Update(0, "123456789", 9) == 0xCBF43926u);
  }
  { // destino com diretorio no lugar do arquivo: nunca sobrescreve
    Fix f("dd");
    wr(f.src + "/x/y.bin", "abc");
    mk("dd/dst/x/y.bin");
    std::string det;
    CHECK(CopyEngine::copyFile(f.sfd, f.dfd, "x/y.bin", FsKind::Ext4, noCancel, CopyOptions{}, &det) == CopyResult::SkippedDiffers);
    CHECK(det.find("nao e arquivo regular") != std::string::npos);
  }
}

static void testCatalog() {
  printf("catalogo\n");
  std::string R = mk("cat/roms");
  R = g_tmp + "/cat/roms";
  const std::string cueTxt = "FILE \"Game (Track 1).bin\" BINARY\nFILE \"Game (Track 2).bin\" BINARY\n";
  const uint64_t cueLen = cueTxt.size();
  wr(R + "/psx/Game.cue", cueTxt);
  wr(R + "/psx/Game (Track 1).bin", "1111");
  wr(R + "/psx/Game (Track 2).bin", "22");
  wr(R + "/psx/Evil.cue", "FILE \"../../etc/passwd\" BINARY\n");
  wr(R + "/psx/Multi.m3u", "d1.chd\nd2.chd\n");
  wr(R + "/psx/d1.chd", "aaaa");
  wr(R + "/psx/d2.chd", "bbbb");
  wr(R + "/psx/gamelist.xml", "<x/>");
  wr(R + "/psx/.hidden", "h");
  wr(R + "/ports/App.sh", "x");
  wr(R + "/.tmp/z", "z");
  wr(R + "/gba/x.gba", "x");
  mk("cat/roms/empty");
  auto sys = RomCatalog::systems(R);
  std::set<std::string> names;
  for (auto& s : sys) names.insert(s.name);
  CHECK(names == std::set<std::string>({"psx", "gba"}));
  auto g = RomCatalog::games(R, "psx");
  std::set<std::string> gn;
  for (auto& e : g) gn.insert(e.name);
  CHECK(gn == std::set<std::string>({"Game.cue", "Evil.cue", "Multi.m3u", "gamelist.xml"}));
  for (auto& e : g) {
    if (e.name == "Game.cue") CHECK(e.companions.size() == 2 && e.size == cueLen + 4 + 2 && !e.unsafe && !e.missing);
    if (e.name == "Evil.cue") CHECK(e.unsafe);
    if (e.name == "Multi.m3u") CHECK(e.companions.size() == 2 && e.size == 14 + 4 + 4);
    if (e.name == "gamelist.xml") CHECK(e.isMeta);
  }
  CHECK(g.back().isMeta);
}

// ---------------------------------------------------------------- PortMaster
static void wrm(const std::string& path, const std::string& data, mode_t m) {
  wr(path, data);
  chmod(path.c_str(), m);
}

// Origem simulada com a estrutura real do PortMaster (ver docs/ARCHITECTURE.md secao 8).
static void makePortSource(const std::string& root) {
  const std::string P = root + "/roms/ports/";
  const std::string pre = "#!/bin/bash\n";
  const std::string ctl = "controlfolder=\"/roms/ports/PortMaster\"\nsource $controlfolder/control.txt\n";
  // infraestrutura (nunca e um jogo)
  wr(P + "PortMaster/control.txt", "# pm\n");
  wr(P + "PortMaster/libs/mono-6.12.0.122-aarch64.squashfs", randomData(5000, 1));
  mk(P.substr(g_tmp.size() + 1) + "autoinstall");
  wr(P + "gamelist.xml", "<gameList/>");
  wr(P + "RomTransfer.sh", pre + "# ROM Transfer\n" + ctl);
  wr(P + "RomTransfer/romtransfer", "bin");
  wr(P + "backup.sh", "#!/bin/sh\necho oi\n");  // script comum, nao e port
  symlink("/etc", (P + "evil").c_str());          // symlink de pasta: nunca seguido

  // Port moderno: launcher + pasta, port.json com items, saves na raiz, oculto, pasta vazia, symlink
  wrm(P + "Sonic Mania.sh", pre + "# PORTMASTER: sonic.mania.zip, Sonic Mania.sh\n" + ctl + "GAMEDIR=\"/$directory/ports/sonicmania\"\ncd $GAMEDIR\n", 0755);
  wr(P + "sonicmania/port.json",
     "{\"version\":4,\"name\":\"sonic.mania.zip\",\"items\":[\"Sonic Mania.sh\",\"sonicmania/\"],\"items_opt\":null,"
     "\"attr\":{\"title\":\"Sonic Mania\",\"runtime\":[],\"arch\":[\"aarch64\"]}}");
  wr(P + "sonicmania/Data.rsdk", randomData(200000, 2));
  wrm(P + "sonicmania/Game.so", randomData(5000, 3), 0755);
  wr(P + "sonicmania/SaveData.bin", randomData(65536, 4));
  wr(P + "sonicmania/Settings.ini", "[Video]\n");
  wr(P + "sonicmania/libs/lib.so", randomData(1000, 5));
  wr(P + "sonicmania/.installed", "");
  mk("pm/S/roms/ports/sonicmania/mods");
  symlink("/etc/passwd", (P + "sonicmania/link.txt").c_str());
  // segundo launcher que usa a mesma pasta (pasta compartilhada), descoberto so pelo script
  wrm(P + "Sonic Mania Alt.sh", pre + ctl + "GAMEDIR=\"/$directory/ports/sonicmania\"\n", 0755);

  // Port com varios arquivos associados + runtime compartilhado + saves em varias pastas; titulo com \u00e9
  wrm(P + "Two Worlds.sh", pre + "# PORTMASTER: twoworlds.zip, Two Worlds.sh\n" + ctl +
                               "GAMEDIR=\"/$directory/ports/twoworlds\"\nmonofile=\"$controlfolder/libs/mono-6.12.0.122-aarch64.squashfs\"\n", 0755);
  wr(P + "twoworlds/port.json",
     "{\"version\":4,\"name\":\"twoworlds.zip\",\"items\":[\"Two Worlds.sh\",\"twoworlds\",\"twoworlds-assets\",\"extra.cfg\"],"
     "\"items_opt\":[\"optional.txt\"],\"attr\":{\"title\":\"Two Worlds \\u00e9\",\"runtime\":[\"mono-6.12.0.122-aarch64.squashfs\"]}}");
  wr(P + "twoworlds/data/game.pak", randomData(100000, 6));
  wr(P + "twoworlds/savedata/slot1.sav", randomData(300, 7));
  wr(P + "twoworlds/conf/pad.cfg", "pad=1\n");
  wr(P + "twoworlds-assets/tex.pak", randomData(80000, 8));
  wr(P + "extra.cfg", "extra=1\n");

  // Port com caminho de volume fixado no launcher; legado (sem port.json)
  wrm(P + "Fixed Game.sh", pre + "source /opt/system/Tools/PortMaster/control.txt\nGAMEDIR=/storage/games-external/roms/ports/fixedgame\ncd $GAMEDIR\n", 0755);
  wr(P + "fixedgame/run.bin", randomData(1000, 9));
  wr(P + "fixedgame/conf/a.cfg", "a\n");
  // legado puro: sem cabecalho, sem port.json
  wrm(P + "Old Port.sh", pre + "# velho\nsource /roms/ports/PortMaster/control.txt\ncd /roms/ports/oldport\n./game\n", 0755);
  wr(P + "oldport/game", randomData(500, 10));
  // instalacoes incompletas: launcher sem pasta; pasta sem launcher; port.json corrompido
  wrm(P + "Ghost.sh", pre + "# PORTMASTER: ghost.zip, Ghost.sh\n" + ctl, 0755);
  wr(P + "lostdata/port.json", "{\"items\":[\"Lost.sh\",\"lostdata\"],\"attr\":{\"title\":\"Lost Game\"}}");
  wr(P + "lostdata/x.dat", randomData(700, 11));
  wrm(P + "Broken.sh", pre + "# PORTMASTER: broken.zip, Broken.sh\n" + ctl + "GAMEDIR=\"/$directory/ports/broken\"\n", 0755);
  wr(P + "broken/port.json", "{not json");
  wr(P + "broken/b.bin", randomData(300, 12));
  // arquivo > 4 GiB (esparso): so cabe fora de FAT32
  wrm(P + "Big Game.sh", pre + "# PORTMASTER: biggame.zip, Big Game.sh\n" + ctl + "GAMEDIR=\"/$directory/ports/biggame\"\n", 0755);
  wr(P + "biggame/port.json", "{\"items\":[\"Big Game.sh\",\"biggame\"],\"attr\":{\"title\":\"Big Game\"}}");
  wr(P + "biggame/big.pak", "x");
  truncate((P + "biggame/big.pak").c_str(), (off_t)5 << 30);
}

static const PortInfo* findPort(const std::vector<PortInfo>& v, const std::string& id) {
  for (const auto& p : v) if (p.id == id) return &p;
  return nullptr;
}
static bool hasText(const std::vector<std::string>& v, const std::string& sub) {
  for (const auto& s : v) if (s.find(sub) != std::string::npos) return true;
  return false;
}
static int modeOf(const std::string& p) { struct stat st; return lstat(p.c_str(), &st) == 0 ? (int)(st.st_mode & 0777) : -1; }

static Plan planPorts(TransferQueue& q, const Volume& vs, const Volume& vd, const std::vector<PortInfo>& ports,
                      const std::vector<std::string>& ids, PortMode m) {
  std::vector<SelItem> sel;
  for (const auto& id : ids) {
    const PortInfo* p = findPort(ports, id);
    if (!p) continue;
    for (auto& s : PortMasterCatalog::selection(*p, m)) sel.push_back(std::move(s));
  }
  return q.plan(vs, vd, sel);
}

static void testPortMaster() {
  printf("portmaster: catalogo\n");
  std::string S = g_tmp + "/pm/S", D = g_tmp + "/pm/D";
  mk("pm/S/roms/ports");
  mk("pm/D/roms");
  makePortSource(S);
  const std::string SP = S + "/roms/ports", DP = D + "/roms/ports";
  const std::string before = treeHash(S);

  CHECK(PortMasterCatalog::isSavePath("savedata") && PortMasterCatalog::isSavePath("SaveData/a.sav"));
  CHECK(PortMasterCatalog::isSavePath("x.sav") && PortMasterCatalog::isSavePath("Settings.ini"));
  CHECK(PortMasterCatalog::isSavePath("save1.dat") && PortMasterCatalog::isSavePath("conf/a.cfg"));
  CHECK(!PortMasterCatalog::isSavePath("data/game.pak") && !PortMasterCatalog::isSavePath("libs/save.so"));
  CHECK(!PortMasterCatalog::isSavePath("mci.gptk") && !PortMasterCatalog::isSavePath("Data.rsdk") && !PortMasterCatalog::isSavePath("saveeditor.exe"));
  CHECK(PortMasterCatalog::isInfraName("PortMaster") && PortMasterCatalog::isInfraName("gamelist.xml.bak") && !PortMasterCatalog::isInfraName("sonicmania"));

  auto ports = PortMasterCatalog::scan(S + "/roms");
  CHECK(ports.size() == 9);  // Big Game, Broken, Fixed Game, Ghost, Lost Game, Old Port, Sonic Mania (+Alt), Two Worlds
  CHECK(!findPort(ports, "backup.sh") && !findPort(ports, "RomTransfer.sh") && !findPort(ports, "PortMaster") && !findPort(ports, "evil"));
  for (const auto& p : ports) CHECK(p.id != "autoinstall" && p.id != "PortMaster");
  CHECK(PortMasterCatalog::scan(S + "/roms/nao-existe").empty());

  const PortInfo* sm = findPort(ports, "Sonic Mania.sh");
  CHECK(sm && sm->title == "Sonic Mania" && sm->hasPortJson && !sm->missingLauncher && !sm->missingData);
  if (sm) {
    CHECK(sm->parts.size() == 2 && sm->parts[0].isLauncher && sm->parts[1].name == "sonicmania" && sm->parts[1].isDir);
    CHECK(sm->saveFiles == 2 && sm->sizeSaves == 65536 + 8);
    CHECK(sm->ignored == 1);  // link.txt
    CHECK(sm->filesAll == 8);  // launcher + 7 arquivos (inclui .installed)
    CHECK(sm->sizeAll == sm->sizeData + sm->sizeSaves + sm->parts[0].size);
    CHECK(sm->sharedWith.size() == 1 && sm->sharedWith[0] == "Sonic Mania Alt.sh");
    CHECK(sm->parts[1].saveDirs.empty());
  }
  const PortInfo* alt = findPort(ports, "Sonic Mania Alt.sh");
  CHECK(alt && alt->sharedWith.size() == 1);

  const PortInfo* tw = findPort(ports, "Two Worlds.sh");
  CHECK(tw && tw->title == "Two Worlds \xC3\xA9" && tw->parts.size() == 4);  // launcher, twoworlds, twoworlds-assets, extra.cfg
  if (tw) {
    CHECK(tw->runtimes.size() == 1 && tw->runtimes[0] == "mono-6.12.0.122-aarch64.squashfs");  // sem duplicar script+json
    CHECK(tw->saveFiles == 2 && !tw->missingLauncher && !tw->missingData && tw->missingItems.empty());
  }
  const PortInfo* fx = findPort(ports, "Fixed Game.sh");
  CHECK(fx && !fx->hasPortJson && fx->fixedPaths.size() == 1 && fx->fixedPaths[0] == "/storage/games-external" && !fx->missingData);
  const PortInfo* old = findPort(ports, "Old Port.sh");
  CHECK(old && !old->hasPortJson && !old->missingData && old->fixedPaths.empty() && old->sizeAll > 500);
  const PortInfo* gh = findPort(ports, "Ghost.sh");
  CHECK(gh && gh->missingData && gh->parts.size() == 1);
  const PortInfo* lost = findPort(ports, "lostdata");
  CHECK(lost && lost->title == "Lost Game" && lost->missingLauncher && lost->launcher == "Lost.sh" && lost->hasPortJson);
  const PortInfo* br = findPort(ports, "Broken.sh");
  CHECK(br && !br->hasPortJson && !br->missingData && br->sizeAll > 300);  // JSON invalido nao derruba o catalogo
  const PortInfo* big = findPort(ports, "Big Game.sh");
  CHECK(big && big->maxFileData == ((uint64_t)5 << 30));

  // ---- copia completa (microSD ext4 -> interno ext4)
  printf("portmaster: copia completa, permissoes, ocultos, pastas vazias\n");
  QueueConfig qc;
  qc.requireDistinctDev = false;
  qc.reserveMin = 0;
  TransferQueue q(qc);
  Volume vs = vol(S), vd = vol(D);
  Plan p = planPorts(q, vs, vd, ports, {"Sonic Mania.sh"}, PortMode::Full);
  CHECK(p.ok && p.files.size() == 8 && p.dirs.size() == 3);  // sonicmania, sonicmania/libs, sonicmania/mods
  CHECK(p.ignored == 1 && p.existingCount == 0);
  CHECK(q.start(vs, vd, p));
  waitDone(q);
  Snapshot s = q.snapshot();
  CHECK(s.state == QState::Done && s.copied == 8 && s.failed == 0);
  CHECK(rd(DP + "/sonicmania/Data.rsdk") == rd(SP + "/sonicmania/Data.rsdk"));
  CHECK(exists(DP + "/Sonic Mania.sh") && exists(DP + "/sonicmania/.installed"));
  struct stat ms;
  CHECK(stat((DP + "/sonicmania/mods").c_str(), &ms) == 0 && S_ISDIR(ms.st_mode));  // pasta vazia preservada
  CHECK((modeOf(DP + "/sonicmania/Game.so") & 0111) == 0111 && (modeOf(DP + "/Sonic Mania.sh") & 0111) == 0111);
  CHECK(modeOf(DP + "/sonicmania/Data.rsdk") == 0644);
  CHECK(!exists(DP + "/sonicmania/link.txt") && !exists(DP + "/PortMaster") && !exists(DP + "/autoinstall") && !exists(DP + "/evil"));
  CHECK(!exists(DP + "/Sonic Mania Alt.sh") && !exists(DP + "/gamelist.xml") && !exists(DP + "/RomTransfer.sh"));
  CHECK(treeHash(S) == before && countTemps(D) == 0);
  CHECK(PortMasterCatalog::destState(*sm, vd) == DestState::Present);
  CHECK(PortMasterCatalog::destState(*tw, vd) == DestState::Absent);

  // ---- ja existente + conflito de save: nunca sobrescreve
  printf("portmaster: ja existente e conflito de save\n");
  wr(DP + "/sonicmania/SaveData.bin", "meu save");
  Plan p2 = planPorts(q, vs, vd, ports, {"Sonic Mania.sh"}, PortMode::Full);
  CHECK(p2.ok && p2.existingCount == 8 && p2.totalBytes == 0 && p2.conflicts == 1);
  CHECK(hasText(p2.warnings, "tamanho diferente"));
  CHECK(q.start(vs, vd, p2));
  waitDone(q);
  CHECK(q.snapshot().copied == 0 && q.snapshot().skipped == 8);
  CHECK(rd(DP + "/sonicmania/SaveData.bin") == "meu save");
  Plan p2s = planPorts(q, vs, vd, ports, {"Sonic Mania.sh"}, PortMode::Saves);  // saves ja la: nada novo
  CHECK(p2s.ok && p2s.totalBytes == 0 && p2s.existingCount == 2 && p2s.conflicts == 1);

  // ---- modos Dados e Saves em destinos limpos
  printf("portmaster: modos dados e saves\n");
  std::string D2 = g_tmp + "/pm/D2", D3 = g_tmp + "/pm/D3";
  mk("pm/D2/roms");
  mk("pm/D3/roms");
  Volume v2 = vol(D2), v3 = vol(D3);
  Plan pd = planPorts(q, vs, v2, ports, {"Two Worlds.sh", "Sonic Mania.sh"}, PortMode::Data);
  CHECK(pd.ok);
  CHECK(q.start(vs, v2, pd));
  waitDone(q);
  CHECK(q.snapshot().state == QState::Done && q.snapshot().failed == 0);
  const std::string P2 = D2 + "/roms/ports";
  CHECK(!exists(P2 + "/Two Worlds.sh") && !exists(P2 + "/Sonic Mania.sh"));  // sem launcher
  CHECK(exists(P2 + "/twoworlds/data/game.pak") && exists(P2 + "/twoworlds-assets/tex.pak") && exists(P2 + "/extra.cfg"));
  CHECK(exists(P2 + "/sonicmania/Data.rsdk") && exists(P2 + "/sonicmania/Game.so"));
  CHECK(!exists(P2 + "/sonicmania/SaveData.bin") && !exists(P2 + "/sonicmania/Settings.ini"));  // saves fora
  CHECK(!exists(P2 + "/twoworlds/savedata/slot1.sav") && !exists(P2 + "/twoworlds/conf/pad.cfg"));
  CHECK(stat((P2 + "/twoworlds/savedata").c_str(), &ms) == 0 && S_ISDIR(ms.st_mode));  // savedata/ vazio, para o bind do launcher
  CHECK(stat((P2 + "/twoworlds/conf").c_str(), &ms) == 0 && S_ISDIR(ms.st_mode));

  Plan ps = planPorts(q, vs, v3, ports, {"Two Worlds.sh", "Sonic Mania.sh"}, PortMode::Saves);
  CHECK(ps.ok && ps.files.size() == 4);  // slot1.sav, pad.cfg, SaveData.bin, Settings.ini
  CHECK(q.start(vs, v3, ps));
  waitDone(q);
  const std::string P3 = D3 + "/roms/ports";
  CHECK(rd(P3 + "/twoworlds/savedata/slot1.sav") == rd(SP + "/twoworlds/savedata/slot1.sav"));
  CHECK(exists(P3 + "/twoworlds/conf/pad.cfg") && exists(P3 + "/sonicmania/SaveData.bin") && exists(P3 + "/sonicmania/Settings.ini"));
  CHECK(!exists(P3 + "/twoworlds/data") && !exists(P3 + "/twoworlds-assets") && !exists(P3 + "/extra.cfg") && !exists(P3 + "/Two Worlds.sh"));
  CHECK(!exists(P3 + "/sonicmania/Data.rsdk"));

  // ---- cancelamento no meio: nada de temporarios; retomar completa sem duplicar
  printf("portmaster: cancelamento e copia incompleta\n");
  std::string D4 = g_tmp + "/pm/D4";
  mk("pm/D4/roms");
  Volume v4 = vol(D4);
  QueueConfig qc2 = qc;
  qc2.copy.chunk = 16 << 10;
  TransferQueue* qp = nullptr;
  std::atomic<int> started{0};
  qc2.onFileStart = [&](const std::string&) { if (++started == 3 && qp) qp->cancel(); };
  TransferQueue q2(qc2);
  qp = &q2;
  Plan pc = planPorts(q2, vs, v4, ports, {"Two Worlds.sh"}, PortMode::Full);
  CHECK(pc.ok && pc.files.size() == 7);  // launcher, extra.cfg, port.json, data/game.pak, savedata/slot1.sav, conf/pad.cfg, tex.pak
  CHECK(q2.start(vs, v4, pc));
  waitDone(q2);
  Snapshot sc = q2.snapshot();
  CHECK(sc.state == QState::Canceled && sc.copied == 2);
  CHECK(countTemps(D4) == 0);
  CHECK(PortMasterCatalog::destState(*tw, v4) == DestState::Partial);
  qc2.onFileStart = nullptr;
  q2.setConfig(qc2);
  Plan pr = planPorts(q2, vs, v4, ports, {"Two Worlds.sh"}, PortMode::Full);
  CHECK(pr.ok && pr.existingCount == 2 && pr.files.size() == 7);
  CHECK(q2.start(vs, v4, pr));
  waitDone(q2);
  CHECK(q2.snapshot().state == QState::Done && q2.snapshot().copied == 5 && q2.snapshot().failed == 0);
  CHECK(treeHash(SP + "/twoworlds") == treeHash(D4 + "/roms/ports/twoworlds"));
  CHECK(treeHash(SP + "/twoworlds-assets") == treeHash(D4 + "/roms/ports/twoworlds-assets"));
  CHECK(PortMasterCatalog::destState(*tw, v4) == DestState::Present);
  CHECK(countTemps(D4) == 0 && treeHash(S) == before);

  // ---- destino FAT (microSD) e arquivo > 4 GiB; sentido inverso (interno -> SD)
  printf("portmaster: FAT32, eMMC <-> microSD\n");
  std::string D5 = g_tmp + "/pm/D5";
  mk("pm/D5/roms");
  Volume sd = vol(D5, FsKind::Vfat);
  sd.label = "SD (FAT32)";
  PortCheck cb = PortMasterCatalog::check(*big, PortMode::Full, vs, sd);
  CHECK(!cb.blockers.empty() && hasText(cb.blockers, "FAT32"));
  PortCheck cb2 = PortMasterCatalog::check(*big, PortMode::Full, vs, vd);
  CHECK(cb2.blockers.empty());
  PortCheck ct = PortMasterCatalog::check(*tw, PortMode::Full, vs, sd);
  CHECK(ct.blockers.empty() && hasText(ct.warnings, "execucao"));
  Plan pf = planPorts(q, vs, sd, ports, {"Two Worlds.sh"}, PortMode::Full);
  CHECK(pf.ok);
  CHECK(q.start(vs, sd, pf));
  waitDone(q);
  CHECK(q.snapshot().state == QState::Done && q.snapshot().failed == 0);
  CHECK(exists(D5 + "/roms/ports/twoworlds/data/game.pak") && exists(D5 + "/roms/ports/Two Worlds.sh"));
  // inverso: o que foi para D (interno) volta para uma terceira pasta
  std::string D6 = g_tmp + "/pm/D6";
  mk("pm/D6/roms");
  Volume v6 = vol(D6);
  auto back = PortMasterCatalog::scan(D + "/roms");
  CHECK(back.size() == 1 && back[0].id == "Sonic Mania.sh");  // so existe o que foi copiado; sem infraestrutura
  Plan pb = planPorts(q, vd, v6, back, {"Sonic Mania.sh"}, PortMode::Full);
  CHECK(pb.ok && q.start(vd, v6, pb));
  waitDone(q);
  CHECK(q.snapshot().state == QState::Done && q.snapshot().failed == 0);
  CHECK(treeHash(D + "/roms/ports/sonicmania") == treeHash(D6 + "/roms/ports/sonicmania"));
  CHECK(treeHash(D) != before);

  // ---- avaliacao: caminho fixo, runtimes, PortMaster ausente, incompletos
  printf("portmaster: avaliacao de compatibilidade\n");
  PortCheck cf = PortMasterCatalog::check(*fx, PortMode::Full, vs, vd);
  CHECK(hasText(cf.warnings, "/storage/games-external"));
  Volume vext = vd;
  vext.mountPoint = "/storage/games-external";  // destino = volume que o launcher fixa
  PortCheck cf2 = PortMasterCatalog::check(*fx, PortMode::Full, vs, vext);
  CHECK(!hasText(cf2.warnings, "fixa o caminho"));
  PortCheck cr = PortMasterCatalog::check(*tw, PortMode::Full, vs, vd);
  CHECK(hasText(cr.warnings, "runtime mono-6.12.0.122-aarch64.squashfs ausente"));
  CHECK(hasText(cr.warnings, "PortMaster nao encontrado"));
  DestEnv env;
  env.mergedPortsRoot = SP;  // vista Merged: a origem tem PortMaster/libs
  PortCheck cr2 = PortMasterCatalog::check(*tw, PortMode::Full, vs, vd, env);
  CHECK(!hasText(cr2.warnings, "runtime") && !hasText(cr2.warnings, "PortMaster nao encontrado"));
  wr(DP + "/PortMaster/control.txt", "x");
  wr(DP + "/PortMaster/libs/mono-6.12.0.122-aarch64.squashfs", "x");
  PortCheck cr3 = PortMasterCatalog::check(*tw, PortMode::Full, vs, vd);
  CHECK(!hasText(cr3.warnings, "runtime") && !hasText(cr3.warnings, "PortMaster nao encontrado"));
  PortCheck cg = PortMasterCatalog::check(*gh, PortMode::Data, vs, vd);
  CHECK(!cg.blockers.empty());
  CHECK(hasText(PortMasterCatalog::check(*gh, PortMode::Full, vs, vd).warnings, "pasta de dados nao encontrada"));
  CHECK(hasText(PortMasterCatalog::check(*lost, PortMode::Full, vs, vd).warnings, "sem launcher"));
  CHECK(PortMasterCatalog::check(*lost, PortMode::Data, vs, vd).blockers.empty());
  CHECK(hasText(PortMasterCatalog::check(*old, PortMode::Saves, vs, vd).blockers, "nenhum save"));
  CHECK(hasText(PortMasterCatalog::check(*tw, PortMode::Saves, vs, v3).warnings, "") == false);  // ja ha saves no destino
  CHECK(hasText(PortMasterCatalog::check(*fx, PortMode::Saves, vs, v3).warnings, "ainda nao existe"));
  CHECK(hasText(PortMasterCatalog::check(*sm, PortMode::Full, vs, vd).warnings, "compartilhada"));
  CHECK(hasText(PortMasterCatalog::check(*sm, PortMode::Full, vs, vd).warnings, "symlink"));
  Volume ro = vd;
  ro.readOnly = true;
  CHECK(hasText(PortMasterCatalog::check(*sm, PortMode::Full, vs, ro).blockers, "somente leitura"));
  // origem == destino (mesmo volume) continua recusado pela fila
  Plan same = planPorts(q, vs, vs, ports, {"Sonic Mania.sh"}, PortMode::Full);
  CHECK(!same.ok);
  CHECK(treeHash(S) == before);
}


// ---------------------------------------------------------------- PartitionMounter
static void mkDev(const std::string& base, const std::string& name, const char* fs, unsigned long long blocks,
                  const std::string& disk, bool sysPart = true) {
  std::string sb(2048, '\0');
  std::string f = fs;
  if (f == "exfat") sb.replace(3, 8, "EXFAT   ");
  else if (f == "ntfs") sb.replace(3, 8, "NTFS    ");
  else if (f == "vfat") { sb[510] = (char)0x55; sb[511] = (char)0xAA; sb.replace(82, 8, "FAT32   "); }
  else if (f == "ext4") { sb[1080] = (char)0x53; sb[1081] = (char)0xEF; }
  wr(base + "/dev/" + name, sb);
  (void)disk; (void)blocks;
  if (sysPart) wr(base + "/sys/class/block/" + name + "/partition", "1\n");
}

static void testMounter() {
  const std::string base = mk("mnt");
  CHECK(PartitionMounter::sanitizeName("My Card!") == "My_Card_");
  CHECK(PartitionMounter::sanitizeName("..") == "");
  CHECK(PartitionMounter::sanitizeName("../x") == "_x");
  CHECK(PartitionMounter::sanitizeName(std::string(80, 'a')).size() == 32);

  mkDev(base, "mmcblk0p1", "vfat", 2097152, "mmcblk0");     // /flash
  mkDev(base, "mmcblk0p2", "ext4", 5521391, "mmcblk0");     // /storage
  mkDev(base, "mmcblk0p3", "ext4", 9999999, "mmcblk0");     // outra particao do disco do sistema
  wr(base + "/sys/class/block/mmcblk0boot0/x", "");          // disco com boot0 (eMMC de sistema)
  mkDev(base, "mmcblk1p1", "exfat", 122908672, "mmcblk1");  // 2o cartao: candidato
  mkDev(base, "mmcblk2p1", "ext4", 61797359, "mmcblk2");    // montado
  mkDev(base, "sda1", "vfat", 4096, "sda");                 // pequeno demais
  mkDev(base, "sdb1", "none", 9999999, "sdb");              // fs desconhecido
  mkDev(base, "sdc1", "ntfs", 9999999, "sdc");              // NTFS: candidato
  mkDev(base, "sdd1", "ext4", 9999999, "sdd");              // montado por origem /dev/sdd1
  wr(base + "/sys/class/block/loop0/nada", "");             // sem 'partition': ignorado
  wr(base + "/proc/partitions",
     "major minor  #blocks  name\n\n"
     " 179        0    7634944 mmcblk0\n 179       33    2097152 mmcblk0p1\n 179       34    5521391 mmcblk0p2\n"
     " 179       35    9999999 mmcblk0p3\n 179       64       4096 mmcblk0boot0\n"
     " 179       96  122909696 mmcblk1\n 179       97  122908672 mmcblk1p1\n"
     " 179      128   61798400 mmcblk2\n 179      129   61797359 mmcblk2p1\n"
     "   8        1       4096 sda1\n   8       17    9999999 sdb1\n   8       33    9999999 sdc1\n   8       49    9999999 sdd1\n"
     "   7        0    1409664 loop0\n");
  wr(base + "/proc/mountinfo",
     "29 2 7:0 / / ro - squashfs /dev/loop0 ro\n"
     "28 29 179:33 / /flash ro - vfat /dev/mmcblk0p1 ro\n"
     "30 29 179:34 / /storage rw - ext4 /dev/mmcblk0p2 rw\n"
     "31 30 179:129 / /storage/games-external rw - ext4 /dev/mmcblk2p1 rw\n"
     "32 29 8:49 / /mnt/x rw - ext4 /dev/sdd1 rw\n");
  mk("mnt/dev/disk/by-label");
  CHECK(symlink((base + "/dev/mmcblk1p1").c_str(), (base + "/dev/disk/by-label/GAMES").c_str()) == 0);
  mk("mnt/var/media");

  CHECK(PartitionMounter::detectFs(base + "/dev/mmcblk1p1") == "exfat");
  CHECK(PartitionMounter::detectFs(base + "/dev/mmcblk0p1") == "vfat");
  CHECK(PartitionMounter::detectFs(base + "/dev/mmcblk0p2") == "ext4");
  CHECK(PartitionMounter::detectFs(base + "/dev/sdc1") == "ntfs");
  CHECK(PartitionMounter::detectFs(base + "/dev/sdb1") == "");
  CHECK(PartitionMounter::detectFs(base + "/dev/nao-existe") == "");

  MounterConfig mc;
  mc.partitions = base + "/proc/partitions";
  mc.mountinfo = base + "/proc/mountinfo";
  mc.sysRoot = base + "/sys";
  mc.devRoot = base + "/dev";
  mc.labelDir = base + "/dev/disk/by-label";
  mc.mountBase = base + "/var/media";
  PartitionMounter pm(mc);
  auto cs = pm.candidates();
  CHECK(cs.size() == 2);   // mmcblk1p1 (exFAT) e sdc1 (NTFS); nada do disco do sistema, montados, pequenos ou desconhecidos
  bool sawCard = false, sawNtfs = false, sawBad = false;
  for (auto& c : cs) {
    if (c.name == "mmcblk1p1" && c.fstype == "exfat" && c.label == "GAMES" && c.target == base + "/var/media/GAMES" &&
        c.disk == "mmcblk1" && c.bytes == 122908672ull * 1024) sawCard = true;
    if (c.name == "sdc1" && c.fstype == "ntfs" && c.target == base + "/var/media/sdc1") sawNtfs = true;
    if (c.name.compare(0, 7, "mmcblk0") == 0 || c.name == "mmcblk2p1" || c.name == "sda1" || c.name == "sdb1" || c.name == "sdd1") sawBad = true;
  }
  CHECK(sawCard);
  CHECK(sawNtfs);
  CHECK(!sawBad);

  // alvo ocupado (diretorio nao vazio) -> nome alternativo, nunca monta por cima
  wr(base + "/var/media/GAMES/arquivo.txt", "x");
  auto cs2 = pm.candidates();
  bool alt = false;
  for (auto& c : cs2) if (c.name == "mmcblk1p1" && c.target == base + "/var/media/GAMES-mmcblk1p1") alt = true;
  CHECK(alt);
  unlink((base + "/var/media/GAMES/arquivo.txt").c_str());
  rmdir((base + "/var/media/GAMES").c_str());

  // falha de montagem (arquivo comum no lugar do dispositivo): erro claro, diretorio criado e removido
  MountCandidate c0;
  for (auto& c : pm.candidates()) if (c.name == "mmcblk1p1") c0 = c;
  std::string err;
  CHECK(!pm.mount(c0, err));
  CHECK(!err.empty());
  CHECK(!exists(c0.target));
  CHECK(pm.mounted().empty());
  // candidato velho/adulterado e recusado antes de qualquer acao
  MountCandidate bad = c0;
  bad.target = "/etc";
  CHECK(!pm.mount(bad, err));
  CHECK(!exists(base + "/var/media/etc"));
  bad = c0;
  bad.dev = "/dev/mmcblk0p3";
  CHECK(!pm.mount(bad, err));
  CHECK(pm.unmountAll() == 0);
}
int main() {
  char tmpl[] = "/tmp/rt-test-XXXXXX";
  if (!mkdtemp(tmpl)) { perror("mkdtemp"); return 2; }
  g_tmp = tmpl;
  logInit("/dev/null");
  testUtil();
  testDetector();
  testCopyBasic();
  testExisting();
  testSecurity();
  testFat();
  testSpaceAndErrors();
  testCancel();
  testQueue();
  testQueueRefusals();
  testQueueCancel();
  testCatalog();
  testCatalogChain();
  testWorkerSafety();
  testPortMaster();
  testMounter();
  nftw(g_tmp.c_str(), rmcb, 16, FTW_DEPTH | FTW_PHYS);
  printf("\n%d verificacoes, %d falhas\n", g_checks, g_fail);
  return g_fail ? 1 : 0;
}
