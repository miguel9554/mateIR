#include "replay/fst_output.h"

#include "util/source_loc.h"

#include <fstapi.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <format>
#include <type_traits>

// fstapi is compiled by CMake without FST_REMOVE_DUPLICATE_VC, so it stores every write verbatim (nothing is dropped or
// overlaid); the read-back below relies on that and compares the multiset of (time, handle, value) exactly.
#ifdef FST_REMOVE_DUPLICATE_VC
#error "mate-replay's FST read-back needs fstapi without FST_REMOVE_DUPLICATE_VC"
#endif

#if defined(__SANITIZE_ADDRESS__)
#define MATE_FST_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define MATE_FST_ASAN 1
#endif
#endif

namespace mate::replay {

static_assert(std::is_same_v<fstHandle, uint32_t>);

namespace {

// ---- cleanup of the temporary directory when the process dies -------------------------------------------------
// The signal handler only uses async-signal-safe calls (unlink, rmdir, write, signal, raise) on paths prepared before
// the directory could be hit by a signal. fstapi does not check its writes and memory-maps its side files: a full disk
// ends in SIGBUS or SIGSEGV, a file size limit in SIGXFSZ, and its internal failures in exit(255) (atexit hook below).
// Only the two files fstapi leaves in the directory are removed ('trace.fst', 'trace.fst.hier'); the reader's own
// transient '.hier_<pid>_<ptr>' file is unlinked by fstapi right after it is opened, so a signal in that few-microsecond
// window can leave the directory behind.
char g_dir[4096], g_file[4096 + 16], g_hier[4096 + 16];

void removeTempFiles() noexcept {
    if (!g_dir[0]) return;
    unlink(g_file);
    unlink(g_hier);
    rmdir(g_dir);
}

struct Handled {
    int sig;
    const char* msg;  // written to stderr before dying, or nullptr
};
constexpr char kCrash[] =
    "error: mate-replay: the process crashed while writing the FST output (possibly because the disk is full); "
    "temporary files removed\n";
constexpr char kFsize[] =
    "error: mate-replay: the file size limit was exceeded while writing the FST output; temporary files removed\n";
const Handled kHandled[] = {
    {SIGINT, nullptr}, {SIGTERM, nullptr}, {SIGHUP, nullptr}, {SIGXFSZ, kFsize},
#ifndef MATE_FST_ASAN  // under ASan its own SEGV/BUS/ABRT handlers must stay
    {SIGBUS, kCrash}, {SIGSEGV, kCrash}, {SIGABRT, kCrash},
#endif
};
constexpr size_t kNumHandled = sizeof kHandled / sizeof kHandled[0];
struct sigaction g_old[kNumHandled];
bool g_installed[kNumHandled];

void onFatalSignal(int sig) {
    removeTempFiles();
    for (const Handled& h : kHandled) {
        if (h.sig == sig && h.msg) {
            if (write(STDERR_FILENO, h.msg, std::strlen(h.msg)) < 0) {}
            break;
        }
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

void atExitCleanup() {
    removeTempFiles();  // exit(255) inside fstapi, or any exit() while the output is open
}

// A signal whose action is "ignore" at start (nohup, a supervisor) stays ignored.
void installHandlers() {
    static bool registered = false;
    if (!registered) {
        registered = true;
        std::atexit(atExitCleanup);
    }
    struct sigaction sa{};
    sa.sa_handler = onFatalSignal;
    sigemptyset(&sa.sa_mask);
    for (size_t i = 0; i < kNumHandled; ++i) {
        struct sigaction cur{};
        sigaction(kHandled[i].sig, nullptr, &cur);
        g_installed[i] = !((cur.sa_flags & SA_SIGINFO) == 0 && cur.sa_handler == SIG_IGN);
        if (g_installed[i]) sigaction(kHandled[i].sig, &sa, &g_old[i]);
    }
}

void removeHandlers() noexcept {
    for (size_t i = 0; i < kNumHandled; ++i) {
        if (g_installed[i]) sigaction(kHandled[i].sig, &g_old[i], nullptr);
        g_installed[i] = false;
    }
    g_dir[0] = g_file[0] = g_hier[0] = 0;
}

// ---- read-back hashes ---------------------------------------------------------------------------------------------
uint64_t mix64(uint64_t x) {
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return x;
}

uint64_t fnv1a(const char* p, size_t n) {
    uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<unsigned char>(p[i])) * 1099511628211ULL;
    return h;
}

// Order-independent over changes: the sum of these.
uint64_t changeHash(uint64_t time, uint32_t handle, const char* value, size_t n) {
    return mix64(fnv1a(value, n) ^ mix64(time * 0x9E3779B97F4A7C15ULL + handle));
}

// Order-sensitive chain over the declaration sequence.
uint64_t hierStep(uint64_t h, uint64_t a, uint64_t b = 0, uint64_t c = 0, uint64_t d = 0, uint64_t e = 0, uint64_t f = 0,
                   uint64_t g = 0) {
    for (uint64_t x : {a, b, c, d, e, f, g}) h = mix64(h + x + 0x9E3779B97F4A7C15ULL);
    return h;
}
enum : uint64_t { kScope = 1, kUpscope = 2, kVar = 3, kOther = 4 };

// Inverse of vcdId (replay_engine.cpp): bijective base 94 over '!'..'~', least significant digit first.
size_t decodeId(std::string_view id) {
    size_t n = 0;
    for (size_t i = id.size(); i-- > 0;) {
        if (id[i] < '!' || id[i] > '~') throw CompilerError("mate-replay: malformed VCD identifier in the FST stream");
        n = n * 94 + static_cast<size_t>(id[i] - '!' + 1);
    }
    if (!n) throw CompilerError("mate-replay: empty VCD identifier in the FST stream");
    return n - 1;
}

// What the read-back found (the result of verifyInChild).
struct ReadBack {
    bool opened = false, hier_ok = false, blocks_ok = false, bad_handle = false;
    uint64_t scopes = 0, vars = 0, aliases = 0, hier_hash = 0, max_handle = 0, changes = 0, change_hash = 0;
    int timescale = 0;
    std::string why;  // when something could not be read at all
};

// The two stages the child reports over a pipe (plain structs: same process image).
struct Stage1 {
    bool opened, hier_ok;
    uint64_t scopes, vars, aliases, hier_hash, max_handle;
    int timescale;
};
struct Stage2 {
    bool blocks_ok, bad_handle;
    uint64_t changes, change_hash;
};

struct BlockCtx {
    const std::vector<uint32_t>* handle_width;
    uint64_t changes = 0, hash = 0;
    bool bad_handle = false;
};

[[noreturn]] void childRead(const char* file, const std::vector<uint32_t>& handle_width, int fd) {
    // the parent's temporary files are not this process's to remove (atexit / signal handlers see an empty path)
    g_dir[0] = g_file[0] = g_hier[0] = 0;
    // nor is it this process's to report a crash as a failed write: the parent reports how the reader died
    for (size_t i = 0; i < kNumHandled; ++i) {
        if (g_installed[i]) signal(kHandled[i].sig, SIG_DFL);
    }
    auto send = [&](const void* p, size_t n) {
        if (write(fd, p, n) != static_cast<ssize_t>(n)) _exit(3);
    };
    Stage1 s1{};
    fstReaderContext* reader = fstReaderOpen(file);
    if (!reader) {
        send(&s1, sizeof s1);
        _exit(0);
    }
    s1.opened = true;
    s1.hier_ok = fstReaderIterateHierRewind(reader) != 0;
    uint64_t hash = 0;
    if (s1.hier_ok) {
        while (const fstHier* h = fstReaderIterateHier(reader)) {
            switch (h->htyp) {
                case FST_HT_SCOPE:
                    ++s1.scopes;
                    hash = hierStep(hash, kScope, h->u.scope.typ, fnv1a(h->u.scope.name, std::strlen(h->u.scope.name)));
                    break;
                case FST_HT_UPSCOPE:
                    hash = hierStep(hash, kUpscope);
                    break;
                case FST_HT_VAR:
                    ++s1.vars;
                    s1.aliases += h->u.var.is_alias;
                    hash = hierStep(hash, kVar, h->u.var.typ, h->u.var.direction, h->u.var.length, h->u.var.handle, h->u.var.is_alias,
                                    fnv1a(h->u.var.name, std::strlen(h->u.var.name)));
                    break;
                default:
                    hash = hierStep(hash, kOther, h->htyp);
                    break;
            }
        }
    }
    s1.hier_hash = hash;
    s1.max_handle = fstReaderGetMaxHandle(reader);
    s1.timescale = fstReaderGetTimescale(reader);
    send(&s1, sizeof s1);
    BlockCtx bc{&handle_width};
    fstReaderSetFacProcessMaskAll(reader);
    const int ok = fstReaderIterBlocks(
        reader,
        [](void* user, uint64_t time, fstHandle handle, const unsigned char* value) {
            auto& r = *static_cast<BlockCtx*>(user);
            ++r.changes;
            if (!handle || handle > r.handle_width->size()) {
                r.bad_handle = true;
                return;
            }
            r.hash += changeHash(time, handle, reinterpret_cast<const char*>(value), std::strlen(reinterpret_cast<const char*>(value)));
        },
        &bc, nullptr);
    const Stage2 s2{ok != 0, bc.bad_handle, bc.changes, bc.hash};
    send(&s2, sizeof s2);
    fstReaderClose(reader);
    _exit(0);
}

// Reads n bytes from fd before the deadline: 1 ok, 0 end of file (the child died), -1 timeout.
int readBefore(int fd, void* buf, size_t n, std::chrono::steady_clock::time_point deadline) {
    auto* p = static_cast<char*>(buf);
    while (n) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (left <= 0) return -1;
        pollfd pfd{fd, POLLIN, 0};
        const int r = poll(&pfd, 1, static_cast<int>(std::min<long long>(left, 1000)));
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) continue;
        const ssize_t got = read(fd, p, n);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return 0;
        p += got;
        n -= static_cast<size_t>(got);
    }
    return 1;
}

// Runs the read-back of 'file' in a child process: the hierarchy within 30 s + 20 us per declared variable, the value
// changes within 10 s + 1 s per 2 MB of file + 1 s per 5 million changes (the cost follows the number of changes, not the
// size of the file). A child that exits, crashes or does not answer in time is reported in 'why'.
ReadBack verifyInChild(const std::string& file, const std::vector<uint32_t>& handle_width, uint64_t vars, uint64_t file_bytes,
                       uint64_t changes) {
    using Clock = std::chrono::steady_clock;
    ReadBack rb;
    int fds[2];
    if (pipe(fds) != 0) {
        rb.why = std::string("pipe: ") + std::strerror(errno);
        return rb;
    }
    fflush(nullptr);
    const pid_t parent = getpid();
    const pid_t pid = fork();
    if (pid < 0) {
        rb.why = std::string("fork: ") + std::strerror(errno);
        close(fds[0]);
        close(fds[1]);
        return rb;
    }
    if (pid == 0) {
        close(fds[0]);
#ifdef __linux__
        prctl(PR_SET_PDEATHSIG, SIGKILL);  // never outlive the parent (a signal that kills it)
        if (getppid() != parent) _exit(3);  // the parent died before the call above took effect
#endif
        childRead(file.c_str(), handle_width, fds[1]);
    }
    close(fds[1]);
    auto describe = [&](int r) {
        if (r < 0) return std::string("the reader did not finish in time (a damaged file can make fstapi's reader loop)");
        int status = 0;
        waitpid(pid, &status, 0);
        if (WIFSIGNALED(status)) return std::format("the reader was killed by signal {}", WTERMSIG(status));
        return std::format("the reader exited with status {}", WIFEXITED(status) ? WEXITSTATUS(status) : -1);
    };
    bool reaped = false;
    Stage1 s1{};
    auto t = Clock::now();
    int r = readBefore(fds[0], &s1, sizeof s1, t + std::chrono::milliseconds(30000 + static_cast<long long>(vars) / 50));
    if (r != 1) {
        if (r < 0) kill(pid, SIGKILL);
        rb.why = describe(r);
        reaped = true;
    } else {
        rb.opened = s1.opened;
        rb.hier_ok = s1.hier_ok;
        rb.scopes = s1.scopes;
        rb.vars = s1.vars;
        rb.aliases = s1.aliases;
        rb.hier_hash = s1.hier_hash;
        rb.max_handle = s1.max_handle;
        rb.timescale = s1.timescale;
        if (!s1.opened) rb.why = "fstReaderOpen failed";
        else if (!s1.hier_ok) rb.why = "the hierarchy cannot be decoded";
        Stage2 s2{};
        r = readBefore(fds[0], &s2, sizeof s2, Clock::now() + std::chrono::milliseconds(10000 + static_cast<long long>(file_bytes) / 2000 + static_cast<long long>(changes) / 5000));
        if (r != 1) {
            if (r < 0) kill(pid, SIGKILL);
            if (rb.why.empty()) rb.why = describe(r);
            reaped = true;
        } else {
            rb.blocks_ok = s2.blocks_ok;
            rb.bad_handle = s2.bad_handle;
            rb.changes = s2.changes;
            rb.change_hash = s2.change_hash;
            if (!s2.blocks_ok && rb.why.empty()) rb.why = "the value changes cannot be decoded";
        }
    }
    close(fds[0]);
    if (!reaped) {
        int status = 0;
        waitpid(pid, &status, 0);
    }
    return rb;
}

} // namespace

void FstOutput::checkDestination(const std::string& path) {
    std::error_code ec;
    const auto type = std::filesystem::symlink_status(path, ec).type();
    if (type != std::filesystem::file_type::not_found && type != std::filesystem::file_type::regular) {
        throw CompilerError(std::format("mate-replay: FST output '{}' must be a regular file (fstapi needs a seekable file, "
                                        "and it is written in a temporary directory next to it)", path));
    }
}

FstOutput::FstOutput(const std::string& path, int timescale_exp) : path_(path), timescale_exp_(timescale_exp) {
    checkDestination(path);
    std::string pattern = (path_.parent_path() / ".mate-fst-XXXXXX").string();
    // No asynchronous termination or crash signal may arrive between the creation of the directory and the handlers that remove it.
    sigset_t block, old;
    sigemptyset(&block);
    for (const Handled& h : kHandled) sigaddset(&block, h.sig);  // (a crash signal sent by kill() too: the window is tiny, not zero)
    pthread_sigmask(SIG_BLOCK, &block, &old);
    if (!mkdtemp(pattern.data())) {
        const int err = errno;
        pthread_sigmask(SIG_SETMASK, &old, nullptr);
        throw CompilerError(std::format("mate-replay: cannot create a temporary directory next to '{}': {}", path,
                                        std::strerror(err)));
    }
    temp_dir_ = pattern;
    temp_file_ = temp_dir_ / "trace.fst";
    try {
        const std::string file = temp_file_.string(), hier = file + ".hier";
        if (hier.size() >= sizeof g_hier) throw CompilerError("mate-replay: FST output path too long");
        std::memcpy(g_dir, pattern.c_str(), pattern.size() + 1);
        std::memcpy(g_file, file.c_str(), file.size() + 1);
        std::memcpy(g_hier, hier.c_str(), hier.size() + 1);
        installHandlers();
        handlers_ = true;
    } catch (...) {
        pthread_sigmask(SIG_SETMASK, &old, nullptr);
        cleanUp();
        throw;
    }
    pthread_sigmask(SIG_SETMASK, &old, nullptr);
    try {
        ctx_ = fstWriterCreate(temp_file_.c_str(), 1);
        if (!ctx_) throw CompilerError(std::format("mate-replay: cannot open FST output '{}'", temp_file_.string()));
        fstWriterSetTimescale(ctx_, timescale_exp);
        fstWriterSetDate(ctx_, "replay");
        fstWriterSetVersion(ctx_, "mate-replay");
        fstWriterSetPackType(ctx_, FST_WR_PT_LZ4);  // as Verilator's own FST writer
        fstWriterSetParallelMode(ctx_, 1);
    } catch (...) {
        cleanUp();
        throw;
    }
}

FstOutput::~FstOutput() {
    cleanUp();
}

void FstOutput::cleanUp() noexcept {
    if (ctx_) fstWriterClose(ctx_);
    ctx_ = nullptr;
    std::error_code ec;
    if (!temp_dir_.empty()) std::filesystem::remove_all(temp_dir_, ec);
    temp_dir_.clear();
    if (handlers_) removeHandlers();
    handlers_ = false;
}

void FstOutput::scope(const std::string& name) {
    fstWriterSetScope(ctx_, FST_ST_VCD_MODULE, name.c_str(), nullptr);
    ++scopes_;
    hier_hash_ = hierStep(hier_hash_, kScope, FST_ST_VCD_MODULE, fnv1a(name.data(), name.size()));
}

void FstOutput::upscope() {
    fstWriterSetUpscope(ctx_);
    hier_hash_ = hierStep(hier_hash_, kUpscope);
}

void FstOutput::declare(std::string_view id, const std::string& name, const std::string& range, uint32_t width) {
    const size_t index = decodeId(id);
    if (index >= signals_.size()) signals_.resize(index + 1);
    Signal& sig = signals_[index];
    if (sig.handle && sig.width != width) throw CompilerError(std::format("mate-replay: aliases of '{}' differ in width", name));
    const std::string reference = range.empty() ? name : name + " " + range;
    const fstHandle handle = fstWriterCreateVar(ctx_, FST_VT_VCD_WIRE, FST_VD_IMPLICIT, width, reference.c_str(), sig.handle);
    if (!handle) throw CompilerError(std::format("mate-replay: cannot declare '{}' in the FST", reference));
    const bool alias = sig.handle != 0;
    if (alias && handle != sig.handle) throw CompilerError(std::format("mate-replay: fstapi did not alias '{}'", reference));
    if (!alias) {
        sig = {handle, width};
        if (handle_width_.size() < handle) handle_width_.resize(handle);
        handle_width_[handle - 1] = width;
    }
    ++vars_;
    aliases_ += alias;
    hier_hash_ = hierStep(hier_hash_, kVar, FST_VT_VCD_WIRE, FST_VD_IMPLICIT, width, handle, alias,
                         fnv1a(reference.data(), reference.size()));
}

void FstOutput::stamp(int64_t time) {
    if (time < 0) throw CompilerError("mate-replay: a negative timestamp cannot be written to an FST");
    if (stamped_ && static_cast<uint64_t>(time) <= time_) throw CompilerError("mate-replay: FST timestamps must increase");
    fstWriterEmitTimeChange(ctx_, static_cast<uint64_t>(time));
    time_ = static_cast<uint64_t>(time);
    stamped_ = true;
}

void FstOutput::values(const char* data, size_t size) {
    if (!stamped_ && size) throw CompilerError("mate-replay: a value change before the first FST timestamp");
    const char* const end = data + size;
    while (data < end) {
        const auto* newline = static_cast<const char*>(std::memchr(data, '\n', static_cast<size_t>(end - data)));
        if (!newline || newline - data < 2) throw CompilerError("mate-replay: malformed value line for the FST");
        const bool vector = *data == 'b';
        const char* bits = data + vector;
        const char* id = bits + 1;
        size_t nbits = 1;
        if (vector) {
            const auto* space = static_cast<const char*>(std::memchr(bits, ' ', static_cast<size_t>(newline - bits)));
            if (!space) throw CompilerError("mate-replay: value line without an identifier for the FST");
            nbits = static_cast<size_t>(space - bits);
            id = space + 1;
        }
        const size_t index = decodeId(std::string_view(id, static_cast<size_t>(newline - id)));
        if (index >= signals_.size() || !signals_[index].handle || signals_[index].width != nbits) {
            throw CompilerError("mate-replay: a value line does not match its FST declaration");
        }
        const uint32_t handle = signals_[index].handle;
        fstWriterEmitValueChange(ctx_, handle, bits);
        ++changes_;
        change_hash_ += changeHash(time_, handle, bits, nbits);
        data = newline + 1;
    }
}

uint64_t FstOutput::finish() {
    const std::string target = path_.string();
    std::error_code ec0;
    if (fstWriterGetFseekFailed(ctx_) || fstWriterGetDumpSizeLimitReached(ctx_)) {
        throw CompilerError(std::format("mate-replay: write to '{}' failed (seek error)", target));
    }
    // A window without any change. fstapi cannot write a file without a value section: a timestamp without changes crashes it
    // in this version, and a close with no timestamp at all makes it emit, at time 0, the initial value ('x' in every bit)
    // of every variable. That is the one thing it forces, and it is what must come back (the VCD of such a window has no
    // changes either: a variable's value before its first write is x).
    if (!stamped_) {
        for (uint32_t handle = 1; handle <= handle_width_.size(); ++handle) {
            const std::string x(handle_width_[handle - 1], 'x');
            ++changes_;
            change_hash_ += changeHash(0, handle, x.data(), x.size());
        }
    }
    fstWriterClose(ctx_);
    ctx_ = nullptr;
    // fstapi does not report a failed write (full disk, size limit) by itself, and it writes the hierarchy last, which the
    // value-change iteration never reads. Decode the completed file: header, hierarchy and every value change. The reader
    // is not safe on a damaged file (fstReaderIterateHier loops forever on a hierarchy that ends inside a name, and fstapi
    // calls exit(255) on some errors), so this runs in a child process under a time limit.
    const std::string hint = std::format(" (write error? check the free space of '{}' and of the directory of fstapi's side "
                                         "files, $TMPDIR or /tmp)", path_.parent_path().string());
    const uint64_t file_bytes = std::filesystem::file_size(temp_file_, ec0);
    ReadBack rb = verifyInChild(temp_file_.string(), handle_width_, vars_, ec0 ? 0 : file_bytes, changes_);
    if (!rb.opened) throw CompilerError(std::format("mate-replay: the FST written for '{}' cannot be read back{}: {}", target, hint, rb.why));
    if (!rb.hier_ok || rb.scopes != scopes_ || rb.vars != vars_ || rb.aliases != aliases_ || rb.hier_hash != hier_hash_ ||
        rb.max_handle != handle_width_.size() || rb.timescale != timescale_exp_) {
        throw CompilerError(std::format(
            "mate-replay: the hierarchy of the FST written for '{}' is incomplete or inconsistent ({}): {} scopes, {} variables "
            "({} aliases) read back, {} / {} ({}) written; timescale 10^{} s read back, 10^{} written{}", target,
            rb.hier_ok ? "mismatch" : rb.why, rb.scopes, rb.vars, rb.aliases, scopes_, vars_, aliases_, rb.timescale, timescale_exp_, hint));
    }
    if (!rb.blocks_ok || rb.bad_handle || rb.changes != changes_ || rb.change_hash != change_hash_) {
        throw CompilerError(std::format("mate-replay: the FST written for '{}' is incomplete or inconsistent ({}): {} value changes "
                                        "read back, {} written{}{}", target, rb.blocks_ok ? "mismatch" : rb.why, rb.changes, changes_,
                                        rb.blocks_ok && rb.changes == changes_ ? " (same count, different times, handles or values)" : "", hint));
    }
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(temp_file_, ec);
    if (ec) throw CompilerError(std::format("mate-replay: cannot stat the FST written for '{}': {}", target, ec.message()));
    checkDestination(target);
    std::filesystem::rename(temp_file_, path_, ec);
    if (ec) throw CompilerError(std::format("mate-replay: cannot publish '{}': {}", target, ec.message()));
    return bytes;
}

} // namespace mate::replay
