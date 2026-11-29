#include "internal.h"
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/types.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

namespace annobuild {
namespace {
// Only the calling build thread reads this scope. The watcher captures its own
// marker copy before creating a thread, rather than reading thread-local state.
thread_local fs::path cancellationPath;
bool requested(const fs::path& path) {
    if (path.empty()) return false;
    std::error_code ignored;
    return fs::exists(path, ignored);
}
class CancellationWatch {
    std::atomic<bool> stopped{false};
    std::thread watcher;
public:
    explicit CancellationWatch(std::function<void()> terminate) {
        const auto marker = cancellationPath;
        if (!marker.empty()) watcher = std::thread([this, marker, terminate] {
            while (!stopped.load()) {
                if (requested(marker)) { terminate(); return; }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        });
    }
    void stop() {
        stopped.store(true);
        if (watcher.joinable()) watcher.join();
    }
    ~CancellationWatch() { stop(); }
};
}
CancellationScope::CancellationScope(const fs::path& marker) : previous(cancellationPath) {
    cancellationPath = marker.empty() ? fs::path() : fs::absolute(marker);
}
CancellationScope::~CancellationScope() { cancellationPath = std::move(previous); }
void checkCancelled() {
    if (requested(cancellationPath)) throw std::runtime_error("Build cancelled.");
}
fs::path executablePath() {
#ifdef _WIN32
    std::vector<wchar_t> buffer(32768);
    auto size = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (!size || size == buffer.size()) throw std::runtime_error("Cannot locate annomod executable");
    return fs::path(std::wstring(buffer.data(), size));
#elif defined(__APPLE__)
    uint32_t size = 0; _NSGetExecutablePath(nullptr, &size); std::vector<char> buffer(size);
    if (_NSGetExecutablePath(buffer.data(), &size)) throw std::runtime_error("Cannot locate annomod executable");
    return fs::canonical(fs::u8path(buffer.data()));
#else
    return fs::read_symlink("/proc/self/exe");
#endif
}
fs::path executableDirectory() { return executablePath().parent_path(); }
fs::path resolveTool(const std::string& name, const fs::path& overridePath) {
    fs::path path = overridePath;
    if (path.empty()) {
        path = executableDirectory() / (name == "rdm4" ? "rdm4-bin" : name);
#ifdef _WIN32
        path += ".exe";
#endif
    }
    path = fs::absolute(path);
    if (!fs::is_regular_file(path)) throw std::runtime_error("Missing " + name + " executable: " + path.u8string() + "; install beside annomod or use --" + name);
#ifndef _WIN32
    if (access(path.c_str(), X_OK)) throw std::runtime_error("Tool is not executable: " + path.u8string());
#endif
    return path;
}
#ifdef _WIN32
static std::wstring quote(const std::wstring& value) {
    std::wstring result = L"\""; size_t slashes = 0;
    for (wchar_t c : value) {
        if (c == L'\\') { ++slashes; continue; }
        result.append(slashes * (c == L'"' ? 2 : 1), L'\\'); slashes = 0;
        if (c == L'"') result += L'\\'; result += c;
    }
    result.append(slashes * 2, L'\\'); return result + L'"';
}
#endif
std::string runProcess(const fs::path& executable, const std::vector<std::string>& args, const fs::path& cwd) {
    checkCancelled();
    std::string output; unsigned long status = 0;
#ifdef _WIN32
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE}; HANDLE reader, writer;
    if (!CreatePipe(&reader, &writer, &security, 0)) throw std::runtime_error("Cannot create tool pipe");
    SetHandleInformation(reader, HANDLE_FLAG_INHERIT, 0);
    std::wstring command = quote(executable.wstring());
    for (const auto& arg : args) command += L" " + quote(fs::u8path(arg).wstring());
    STARTUPINFOW startup{}; startup.cb = sizeof(startup); startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = startup.hStdError = writer; startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION process{};
    auto directory = cwd.wstring();
    // Assign the converter to a job while suspended, before it can create any
    // descendants. Cancelling this job never terminates the native build parent.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) { CloseHandle(job); job = nullptr; }
    }
    bool started = CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
        cwd.empty() ? nullptr : directory.c_str(), &startup, &process);
    CloseHandle(writer);
    if (!started) { CloseHandle(reader); if (job) CloseHandle(job); throw std::runtime_error("Cannot launch " + executable.u8string()); }
    if (job && !AssignProcessToJobObject(job, process.hProcess)) { CloseHandle(job); job = nullptr; }
    auto terminate = [&] { if (job) TerminateJobObject(job, 1); else TerminateProcess(process.hProcess, 1); };
    CancellationWatch watch(terminate);
    if (ResumeThread(process.hThread) == static_cast<DWORD>(-1)) {
        terminate(); watch.stop(); CloseHandle(reader); CloseHandle(process.hThread); CloseHandle(process.hProcess);
        if (job) CloseHandle(job);
        throw std::runtime_error("Cannot resume " + executable.u8string());
    }
    std::array<char, 8192> buffer; DWORD count;
    while (ReadFile(reader, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr) && count) output.append(buffer.data(), count);
    CloseHandle(reader); WaitForSingleObject(process.hProcess, INFINITE);
    watch.stop();
    DWORD code; GetExitCodeProcess(process.hProcess, &code); status = code;
    CloseHandle(process.hThread); CloseHandle(process.hProcess);
    if (job) CloseHandle(job);
#else
    const bool isolated = !cancellationPath.empty();
    int descriptors[2]; if (pipe(descriptors)) throw std::runtime_error("Cannot create tool pipe");
    pid_t child = fork();
    if (child < 0) { close(descriptors[0]); close(descriptors[1]); throw std::runtime_error("Cannot launch tool"); }
    if (child == 0) {
        if (isolated && setpgid(0, 0)) _exit(126);
        close(descriptors[0]); dup2(descriptors[1], STDOUT_FILENO); dup2(descriptors[1], STDERR_FILENO); close(descriptors[1]);
        if (!cwd.empty() && chdir(cwd.c_str())) _exit(126);
        std::vector<std::string> strings{executable.u8string()}; strings.insert(strings.end(), args.begin(), args.end());
        std::vector<char*> arguments; for (auto& arg : strings) arguments.push_back(arg.data()); arguments.push_back(nullptr);
        execvp(arguments[0], arguments.data()); _exit(127);
    }
    // The child sets its group before exec; this parent call also closes the
    // fork/exec race when cancellation is already requested at process startup.
    if (isolated) setpgid(child, child);
    CancellationWatch watch([child] { if (kill(-child, SIGKILL)) kill(child, SIGKILL); });
    close(descriptors[1]); std::array<char, 8192> buffer; ssize_t count;
    while ((count = read(descriptors[0], buffer.data(), buffer.size())) != 0) {
        if (count < 0) { if (errno == EINTR) continue; break; }
        output.append(buffer.data(), static_cast<size_t>(count));
    }
    close(descriptors[0]); int exitCode = 0; while (waitpid(child, &exitCode, 0) < 0) if (errno != EINTR) throw std::runtime_error("Cannot wait for tool");
    watch.stop();
    status = WIFEXITED(exitCode) ? WEXITSTATUS(exitCode) : 128 + WTERMSIG(exitCode);
#endif
    checkCancelled();
    if (status) throw std::runtime_error(executable.u8string() + " failed (exit " + std::to_string(status) + ")\n" + output);
    return output;
}
}
