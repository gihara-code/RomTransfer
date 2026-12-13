#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "Types.h"

namespace rt {

constexpr uint64_t kFatMaxFile = 0xFFFFFFFFull;  // 4 GiB - 1
constexpr const char* kTempSuffix = ".rt-part";

void logInit(const std::string& path);
void installSignalHandlers();  // SIGTERM/SIGHUP/SIGINT -> stopRequested()
bool stopRequested();
uint32_t crc32Update(uint32_t crc, const void* data, size_t n);  // crc inicial 0
void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

std::string humanBytes(uint64_t b);
std::string humanTime(uint64_t seconds);

std::vector<std::string> splitPath(const std::string& p);
// Nome de um unico componente: sem '/', NUL, vazio, "." ou "..", sem sufixo temporario,
// e (FAT/exFAT/NTFS) sem caracteres invalidos nem terminando em '.'/espaco.
bool validComponent(const std::string& name, FsKind fs);
// Caminho relativo: nao absoluto, todos os componentes validos.
bool validRelPath(const std::string& rel, FsKind fs);

}  // namespace rt
