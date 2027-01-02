// Linker driver implementation: invokes the platform linker for the
// recorded v0.4 link model and translates its outcome into diagnostics.
// Contract basis: compiler/codegen/linker_driver/linker_driver.hpp (the
// documented driver interface; §38.6 step 1, §38.5 non-PIE link model,
// §38.8 platform startup, §27.3.3 recorded-not-assumed toolchain identity);
// docs/decisions.md v0.4 (linker rows: platform linker through the
// documented driver interface; driver records linker identity in its
// command report — IC23-PX §9.9 manifest-lite for development builds);
// IC23-PX §12.2 (explicit error contract), §12.5 (bounded capture and
// bounded diagnostic text), §15.1 (comments explain non-obvious invariants:
// the POSIX status decoding and the shell-quoting rule).
#include "compiler/codegen/linker_driver/linker_driver.hpp"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <sys/wait.h>

#include "compiler/source/source_manager.hpp"

namespace infinity::codegen {
namespace {

// Documented bounds (linker_driver.hpp contract): bytes of linker output
// kept in memory, bytes of that capture shown inside one diagnostic, and
// bytes kept from the tool identity line. The pipe is always drained to
// EOF even past the capture cap so a verbose linker cannot deadlock the
// pclose handshake on a full pipe.
constexpr std::size_t kReadChunk = 512;
constexpr std::size_t kCaptureCap = 64ULL * 1024ULL;
constexpr std::size_t kDiagnosticCaptureLimit = 4000;
constexpr std::size_t kIdentityCap = 256;
constexpr char kIdentityUnavailable[] = "<tool identity unavailable>";

// RAII owner for a popen(3) stream. The destructor closes the pipe exactly
// once, so a child process is never leaked past scope exit (IC23-PX §4.3
// ownership discipline). close() returns the pclose() wait status; POSIX
// decoding of that status happens in decodeStatus below.
class Pipe {
public:
    explicit Pipe(std::FILE* file) noexcept : file_{file} {}

    Pipe(const Pipe&) = delete;
    Pipe& operator=(const Pipe&) = delete;

    ~Pipe() { close(); }

    [[nodiscard]] bool isOpen() const noexcept { return file_ != nullptr; }

    [[nodiscard]] std::FILE* handle() const noexcept { return file_; }

    // Idempotent: pclose is called once for a non-null stream; the raw
    // wait status is returned and remembered (-1 before any close, which
    // is also pclose's own failure value). pclose is POSIX (not a C99
    // library name), so it is called unqualified through the global
    // declaration in <stdio.h>.
    int close() noexcept {
        if (file_ == nullptr) {
            return status_;
        }
        const int raw = ::pclose(file_);
        file_ = nullptr;
        status_ = raw;
        return raw;
    }

private:
    std::FILE* file_;
    int status_{-1};
};

// RAII owner for a probe stream (fopen/fclose), used only for the input
// existence probes; never interacts with a child process.
class FileGuard {
public:
    explicit FileGuard(const char* path) noexcept
        : file_{std::fopen(path, "rb")} {}

    FileGuard(const FileGuard&) = delete;
    FileGuard& operator=(const FileGuard&) = delete;

    ~FileGuard() {
        if (file_ != nullptr) {
            std::fclose(file_);
        }
    }

    [[nodiscard]] bool isOpen() const noexcept { return file_ != nullptr; }

private:
    std::FILE* file_;
};

// Combined capture of one child run: the stored text, whether the child
// produced more than the capture cap, and whether the stream reported a
// read error before EOF (the capture is then incomplete).
struct Capture {
    std::string text;
    bool overflow{false};
    bool readError{false};
};

// Decoded POSIX wait status of pclose(3): a normal exit carries the child's
// exit code (0..255 after WEXITSTATUS), a signal death carries the signal
// number (WTERMSIG), -1 is a pclose failure itself, and anything else (not
// possible for a waited-for child on POSIX) is reported as unknown rather
// than guessed.
struct ExitStatus {
    enum class Kind : std::uint8_t { Exited, Signaled, PcloseFailure, Unknown };
    Kind kind{Kind::Unknown};
    int code{0};  // exit code when Exited; signal number when Signaled
};

[[nodiscard]] ExitStatus decodeStatus(int raw) noexcept {
    if (raw == -1) {
        return ExitStatus{ExitStatus::Kind::PcloseFailure, 0};
    }
    if (WIFEXITED(raw) != 0) {
        return ExitStatus{ExitStatus::Kind::Exited, WEXITSTATUS(raw)};
    }
    if (WIFSIGNALED(raw) != 0) {
        return ExitStatus{ExitStatus::Kind::Signaled, WTERMSIG(raw)};
    }
    return ExitStatus{ExitStatus::Kind::Unknown, 0};
}

[[nodiscard]] std::string describeStatus(const ExitStatus& status) {
    switch (status.kind) {
    case ExitStatus::Kind::Exited:
        return "exited with status " + std::to_string(status.code);
    case ExitStatus::Kind::Signaled:
        return "terminated by signal " + std::to_string(status.code);
    case ExitStatus::Kind::PcloseFailure:
        return "could not be waited for (pclose failed)";
    default:
        return "returned an unrecognizable wait status";
    }
}

// A path is linkable in a single-quoted shell argument only if it holds no
// single quote and no control byte: every other byte is literal inside
// POSIX single quotes, so the recorded command and the executed command
// are the same string and no shell metacharacter can be re-interpreted.
// Control bytes are rejected to keep the recorded build command line-safe.
[[nodiscard]] bool pathIsShellSafe(const std::string& path) noexcept {
    for (const char c : path) {
        const unsigned char byte = static_cast<unsigned char>(c);
        if (byte == 0x27U || byte <= 0x1FU || byte == 0x7FU) {
            return false;
        }
    }
    return true;
}

// Reads one open pipe to EOF, storing at most kCaptureCap bytes. Draining
// continues past the cap so the child always reaches exit and pclose
// cannot block on a full pipe.
[[nodiscard]] Capture drainPipe(Pipe& pipe) {
    Capture capture;
    char chunk[kReadChunk];
    for (;;) {
        const std::size_t got =
            std::fread(chunk, 1, sizeof chunk, pipe.handle());
        if (got == 0) {
            break;  // EOF or read error; ferror is checked below.
        }
        if (capture.text.size() + got > kCaptureCap) {
            capture.overflow = true;
            const std::size_t room = kCaptureCap - capture.text.size();
            capture.text.append(chunk, room);
        } else {
            capture.text.append(chunk, got);
        }
    }
    capture.readError = std::ferror(pipe.handle()) != 0;
    return capture;
}

// First line of "<tool> --version" (combined capture), or the documented
// placeholder when the probe cannot produce a line. This is a build-record
// lookup only: the link already succeeded and its result is not affected.
// After the first line (or the cap), the pipe is DRAINED to EOF and the
// bytes discarded before close — a tool whose --version output exceeds the
// pipe buffer would otherwise block the child in write() and pclose would
// deadlock the compiler on the link SUCCESS path (the drainPipe twin).
[[nodiscard]] std::string toolIdentityLine(const std::string& tool) {
    Pipe pipe{::popen((tool + " --version 2>&1").c_str(), "r")};
    if (!pipe.isOpen()) {
        return kIdentityUnavailable;
    }
    std::string line;
    int ch = 0;
    while (line.size() < kIdentityCap &&
           (ch = std::fgetc(pipe.handle())) != EOF) {
        if (ch == '\n') {
            break;
        }
        line.push_back(static_cast<char>(ch));
    }
    while ((ch = std::fgetc(pipe.handle())) != EOF) {
        // drain-and-discard past the first line so the child can exit
    }
    pipe.close();  // the RAII destructor would also close it; status unused
    if (line.empty()) {
        return kIdentityUnavailable;
    }
    return line;
}

// One failure report: the message carries the tool and the decoded status;
// notes carry the exact command and the captured (bounded) linker output.
// Wave 4: the dedicated environment class E4004 (ToolchainEnvironmentFailure)
// replaces the recorded E4002 borrow (docs/decisions.md "Wave 4").
void reportLinkFailure(diag::DiagnosticEngine& diags, const std::string& tool,
                       const std::string& message, const std::string& command,
                       const Capture& capture) {
    std::vector<diag::DiagnosticNote> notes;
    notes.push_back({source::SourceSpan{}, "link command: " + command});
    std::string outputNote = "linker output: ";
    if (capture.text.empty()) {
        outputNote += "<none captured>";
    } else {
        outputNote += capture.text.substr(0, kDiagnosticCaptureLimit);
        if (capture.overflow || capture.text.size() > kDiagnosticCaptureLimit) {
            outputNote += "\n[linker output truncated to 4000 characters]";
        }
    }
    if (capture.readError) {
        outputNote += "\n[pipe read error before EOF; capture incomplete]";
    }
    notes.push_back({source::SourceSpan{}, outputNote});
    diags.report(diag::Severity::Error, diag::DiagCode::ToolchainEnvironmentFailure,
                 source::SourceSpan{},
                 "linker driver: '" + tool + "' " + message,
                 std::move(notes));
}

// Opens `path` for binary read to prove the input exists and is readable.
// Returns the failure detail (errno text) for the diagnostic on failure.
[[nodiscard]] std::string probeReadable(const std::string& path) {
    errno = 0;  // cleared so a failure's errno is unambiguous
    const FileGuard file{path.c_str()};
    if (!file.isOpen()) {
        return errno != 0 ? std::string(std::strerror(errno))
                           : std::string("open failed");
    }
    return {};
}

}  // namespace

bool linkExecutable(const LinkRequest& request, diag::DiagnosticEngine& diags,
                    std::string* commandOut) {
    // Tool resolution (§38.6 step 1; recorded, never host-assumed): the
    // environment override INFINITY_CC names the platform driver tool (cc
    // driver semantics); otherwise "cc". This is the only environment
    // access and it is a read.
    const char* envTool = std::getenv("INFINITY_CC");
    const std::string tool = envTool != nullptr ? std::string(envTool)
                                                : std::string("cc");

    // Input existence probes: both objects must exist and be readable
    // before the linker is invoked (fail closed; the linker is still the
    // authority on their content).
    for (const std::string* path : {&request.objectPath,
                                    &request.runtimeObjectPath}) {
        const std::string probe = probeReadable(*path);
        if (!probe.empty()) {
            diags.report(diag::Severity::Error, diag::DiagCode::ToolchainEnvironmentFailure,
                         source::SourceSpan{},
                         "linker driver: input object '" + *path +
                             "' cannot be opened for reading (" + probe + ")");
            return false;
        }
    }

    // Shell-safety of the three recorded paths (see pathIsShellSafe) — and
    // leading-dash rejection: single quotes defeat shell re-interpretation,
    // but a path beginning with '-' occupies a POSITIONAL argument slot of
    // the link command, where the cc driver parses it as an OPTION (-lfoo
    // links a host library, -static hijacks the model). Rejecting the class
    // keeps the driver owning command construction (Design §38.6).
    for (const std::string* path : {&request.objectPath,
                                    &request.runtimeObjectPath,
                                    &request.outputPath}) {
        if (pathIsShellSafe(*path)) {
            if (!path->empty() && path->front() == '-') {
                diags.report(
                    diag::Severity::Error, diag::DiagCode::ToolchainEnvironmentFailure,
                    source::SourceSpan{},
                    "linker driver: path '" + *path +
                        "' begins with '-' and would be parsed as a linker "
                        "option in its positional argument slot");
                return false;
            }
            continue;
        }
        diags.report(
            diag::Severity::Error, diag::DiagCode::ToolchainEnvironmentFailure,
            source::SourceSpan{},
            "linker driver: path '" + *path +
                "' cannot be represented in a single-quoted shell "
                "argument (single quote or control character)");
        return false;
    }

    // The recorded v0.4 link model (docs/decisions.md): platform driver
    // tool, compiler object, runtime shim object, output, -no-pie. The
    // recorded command and the executed command are this same string; only
    // the " 2>&1" capture redirection is appended for execution.
    const std::string command = tool + " '" + request.objectPath + "' '" +
                                request.runtimeObjectPath + "' -o '" +
                                request.outputPath + "' -no-pie";

    Pipe pipe{::popen((command + " 2>&1").c_str(), "r")};
    if (!pipe.isOpen()) {
        const std::string reason =
            errno != 0 ? std::string(std::strerror(errno))
                       : std::string("popen failed");
        reportLinkFailure(diags, tool, "could not be started (" + reason + ")",
                          command, Capture{});
        return false;
    }
    const Capture capture = drainPipe(pipe);
    const int rawStatus = pipe.close();
    const ExitStatus status = decodeStatus(rawStatus);
    if (status.kind != ExitStatus::Kind::Exited || status.code != 0) {
        reportLinkFailure(diags, tool, describeStatus(status), command,
                          capture);
        return false;
    }

    // Success: record the exact link command plus the resolved tool
    // identity (IC23-PX §9.9 manifest-lite for development builds; not a
    // release manifest). The identity lookup never affects the link result.
    if (commandOut != nullptr) {
        *commandOut = command + "\n" + toolIdentityLine(tool);
    }
    return true;
}

}  // namespace infinity::codegen
