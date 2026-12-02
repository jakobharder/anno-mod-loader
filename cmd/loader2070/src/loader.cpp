#include "path.h"
#include "xmlops_version.h"
#include "libs/xmlops8/src/xml_logging.h"
#include <MinHook.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>
#include <windows.h>
#include "loader2070/loader.h"

namespace fs = std::filesystem;
namespace {
using Bytes = loader2070::Bytes;
using Open = bool (*)(void *, void *, unsigned);
using Close = void (*)(void *);
Open original_open;
Close original_close;
unsigned char *image;
std::ofstream log_file;
std::mutex log_lock;
bool verbose_log = false;
void write_log(xmlops8::LogLevel level, const xmlops8::LogContext& context, std::string_view message) {
  if (level == xmlops8::LogLevel::Debug && !verbose_log) return;
  std::lock_guard<std::mutex> guard(log_lock);
  log_file << xmlops8::logging::FormatLine(static_cast<xmlops8::logging::Level>(level), context, message);
  log_file.flush();
}
std::mutex lock;
std::unique_ptr<loader2070::Session> session;
struct Backing {
  std::array<unsigned char, 16> original;
  Bytes bytes;
};
std::unordered_map<void *, Backing> backing;
std::wstring env(const wchar_t *name) {
  DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
  if (!n)
    return {};
  std::wstring value(n, L'\0');
  GetEnvironmentVariableW(name, value.data(), n);
  value.resize(n - 1);
  return value;
}
[[noreturn]] void fail(const std::string &message) {
  write_log(xmlops8::LogLevel::Error, {}, message);
  MessageBoxA(nullptr, message.c_str(), "Anno 2070 modloader",
              MB_OK | MB_ICONERROR);
  ExitProcess(1);
}
void restore(void *file) {
  auto it = backing.find(file);
  if (it != backing.end()) {
    std::memcpy(static_cast<char *>(file) + 0x20, it->second.original.data(),
                16);
    backing.erase(it);
  }
}
void close_file(void *file) {
  {
    std::lock_guard<std::mutex> guard(lock);
    restore(file);
  }
  original_close(file);
}
bool open_file(void *file, void *string, unsigned flags) {
  {
    std::lock_guard<std::mutex> guard(lock);
    restore(file);
  }
  bool success = original_open(file, string, flags);
  try {
    auto raw = static_cast<unsigned char *>(string);
    size_t length, capacity;
    std::memcpy(&length, raw + 0x10, 8);
    std::memcpy(&capacity, raw + 0x18, 8);
    if (length > 32768 || capacity < length || (flags & 0x8000) == 0 ||
        (flags & 0x4000) != 0)
      return success;
    auto data = capacity >= 8 ? *reinterpret_cast<wchar_t **>(raw)
                              : reinterpret_cast<wchar_t *>(raw);
    const auto path =
        anno2070::normalize_game_path(fs::path(std::wstring(data, length)));
    if (!session || !session->contains(path))
      return success;
    std::lock_guard<std::mutex> guard(lock);
    auto bytes = session->compose(path, [&] {
      Bytes source;
      std::array<unsigned char, 16> source_fields;
      std::memcpy(source_fields.data(), static_cast<char *>(file) + 0x20, 16);
      if (success) {
        auto size = reinterpret_cast<unsigned (*)(void *)>(image + 0x77bca0)(file);
        if (size > 64 * 1024 * 1024)
          throw std::runtime_error("baseline exceeds 64MiB");
        source.resize(size);
        auto count = reinterpret_cast<unsigned (*)(void *, void *, unsigned)>(
            image + 0x77ba70)(file, source.data(), size);
        std::memcpy(static_cast<char *>(file) + 0x20, source_fields.data(), 16);
        if (count != size) throw std::runtime_error("short baseline read");
      }
      return source;
    });
    Backing replacement;
    std::memcpy(replacement.original.data(), static_cast<char *>(file) + 0x20,
                16);
    replacement.bytes = std::move(bytes);
    if (replacement.bytes.empty())
      replacement.bytes.reserve(1);
    auto &owned = backing.emplace(file, std::move(replacement)).first->second;
    *reinterpret_cast<void **>(static_cast<char *>(file) + 0x20) =
        owned.bytes.data();
    *reinterpret_cast<unsigned *>(static_cast<char *>(file) + 0x28) =
        static_cast<unsigned>(owned.bytes.size());
    *reinterpret_cast<unsigned *>(static_cast<char *>(file) + 0x2c) = 0;
    if (verbose_log) write_log(xmlops8::LogLevel::Debug, {}, "Opened " + path);
    return true;
  } catch (const std::exception &e) {
    fail(e.what());
  }
}
} // namespace
void initialize_loader() {
  if (env(L"ANNO5_MODS_DISABLED") == L"1")
    return;
  wchar_t executable[32768];
  GetModuleFileNameW(nullptr, executable, 32768);
  const auto game = fs::path(executable).parent_path();
  auto selected = env(L"ANNO5_MODS_DIR");
  const auto mods = selected.empty() ? game / L"mods" : fs::path(selected);
  try {
    if (!fs::exists(mods)) {
      if (!selected.empty())
        throw std::runtime_error("mods directory does not exist");
      fs::create_directories(mods);
    }
    const auto log_path = mods / L"mod-loader.log";
    log_file.open(log_path, std::ios::trunc | std::ios::binary);
    verbose_log = env(L"ANNO5_MODS_DEBUG") == L"1";
    if (!log_file)
      throw std::runtime_error("cannot open log file: " + log_path.u8string());
    write_log(xmlops8::LogLevel::Info, {}, std::format("anno2070-modloader {} build=3.00.8051 mods={}",
        xmlops8::kLoaderVersion, mods.u8string()));
    session = std::make_unique<loader2070::Session>(mods, write_log);
    if (session->pathCount() == 0)
      return;
    image = reinterpret_cast<unsigned char *>(GetModuleHandleW(nullptr));
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER *>(image);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
      throw std::runtime_error("invalid main PE image");
    auto pe = reinterpret_cast<IMAGE_NT_HEADERS64 *>(image + dos->e_lfanew);
    const unsigned char marker[] = {0x40, 0x53, 0x48, 0x83, 0xec, 0x20,
                                    0x48, 0x8b, 0xd9, 0x48, 0x8b, 0x89,
                                    0x90, 0x01, 0,    0};
    if (pe->Signature != IMAGE_NT_SIGNATURE ||
        pe->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        pe->OptionalHeader.SizeOfImage != 0x276f000 ||
        std::memcmp(image + 0xc1e310, marker, sizeof(marker)))
      throw std::runtime_error(
          "unsupported main image: requires Anno 2070 build 8051 x64");
    const unsigned char prologue[] = {0x48, 0x89, 0x5c, 0x24, 0x08,
                                      0x48, 0x89, 0x74, 0x24, 0x10};
    const unsigned char close[] = {0x48, 0x89, 0x5c, 0x24, 0x08,
                                   0x48, 0x89, 0x6c, 0x24, 0x10};
    if (std::memcmp(image + 0x77c860, prologue, 10) ||
        std::memcmp(image + 0x77cf90, close, 10) ||
        *reinterpret_cast<void **>(image + 0x16c9958) != image + 0x77b910)
      throw std::runtime_error("CEngineFile invariants differ");
    HMODULE pinned;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(&initialize_loader), &pinned);
    if (MH_Initialize() != MH_OK ||
        MH_CreateHook(image + 0x77c860, reinterpret_cast<void *>(&open_file),
                      reinterpret_cast<void **>(&original_open)) != MH_OK ||
        MH_CreateHook(image + 0x77cf90, reinterpret_cast<void *>(&close_file),
                      reinterpret_cast<void **>(&original_close)) != MH_OK ||
        MH_EnableHook(MH_ALL_HOOKS) != MH_OK)
      throw std::runtime_error("cannot install CEngineFile detours");
    write_log(xmlops8::LogLevel::Info, {}, std::format("Ready: {} modded resource paths", session->pathCount()));
  } catch (const std::exception &e) {
    fail(e.what());
  }
}
