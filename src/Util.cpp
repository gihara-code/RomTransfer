#include "Util.h"

#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>

namespace rt {

static volatile sig_atomic_t g_stop = 0;
static void onSignal(int) { g_stop = 1; }
void installSignalHandlers() {
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_handler = onSignal;
  sigaction(SIGTERM, &sa, nullptr);
  sigaction(SIGHUP, &sa, nullptr);
  sigaction(SIGINT, &sa, nullptr);
}
bool stopRequested() { return g_stop != 0; }

uint32_t crc32Update(uint32_t crc, const void* data, size_t n) {
  static uint32_t table[256];
  static bool init = false;
  if (!init) {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      table[i] = c;
    }
    init = true;
  }
  crc = ~crc;
  const unsigned char* p = (const unsigned char*)data;
  while (n--) crc = table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

static std::mutex g_logMu;
static FILE* g_log = nullptr;

void logInit(const std::string& path) {
  std::lock_guard<std::mutex> l(g_logMu);
  if (g_log && g_log != stderr) fclose(g_log);
  g_log = path.empty() ? nullptr : fopen(path.c_str(), "a");
}

void logf(const char* fmt, ...) {
  std::lock_guard<std::mutex> l(g_logMu);
  FILE* f = g_log ? g_log : stderr;
  time_t t = time(nullptr);
  struct tm tmv;
  localtime_r(&t, &tmv);
  char ts[32];
  strftime(ts, sizeof ts, "%H:%M:%S", &tmv);
  fprintf(f, "[%s] ", ts);
  va_list ap;
  va_start(ap, fmt);
  vfprintf(f, fmt, ap);
  va_end(ap);
  fputc('\n', f);
  fflush(f);
}

std::string humanBytes(uint64_t b) {
  static const char* u[] = {"B", "KiB", "MiB", "GiB", "TiB"};
  double v = (double)b;
  int i = 0;
  while (v >= 1024.0 && i < 4) { v /= 1024.0; ++i; }
  char buf[32];
  if (i == 0) snprintf(buf, sizeof buf, "%llu B", (unsigned long long)b);
  else snprintf(buf, sizeof buf, v >= 100 ? "%.0f %s" : "%.1f %s", v, u[i]);
  return buf;
}

std::string humanTime(uint64_t s) {
  char buf[32];
  if (s >= 3600) snprintf(buf, sizeof buf, "%lluh%02llum", (unsigned long long)(s / 3600), (unsigned long long)((s / 60) % 60));
  else snprintf(buf, sizeof buf, "%llum%02llus", (unsigned long long)(s / 60), (unsigned long long)(s % 60));
  return buf;
}

std::vector<std::string> splitPath(const std::string& p) {
  std::vector<std::string> out;
  size_t i = 0;
  while (i <= p.size()) {
    size_t j = p.find('/', i);
    if (j == std::string::npos) j = p.size();
    out.push_back(p.substr(i, j - i));
    i = j + 1;
  }
  return out;
}

bool validComponent(const std::string& n, FsKind fs) {
  if (n.empty() || n == "." || n == "..") return false;
  if (n.size() > 255) return false;
  const std::string suf = kTempSuffix;
  if (n.size() >= suf.size() && n.compare(n.size() - suf.size(), suf.size(), suf) == 0) return false;
  for (unsigned char c : n) {
    if (c == '/' || c == 0) return false;
    if (isFatLike(fs)) {
      if (c < 0x20) return false;
      if (c == '"' || c == '*' || c == ':' || c == '<' || c == '>' || c == '?' || c == '\\' || c == '|') return false;
    }
  }
  if (isFatLike(fs) && (n.back() == '.' || n.back() == ' ')) return false;
  return true;
}

bool validRelPath(const std::string& rel, FsKind fs) {
  if (rel.empty() || rel[0] == '/') return false;
  for (const auto& c : splitPath(rel))
    if (!validComponent(c, fs)) return false;
  return true;
}

}  // namespace rt
