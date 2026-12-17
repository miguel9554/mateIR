#pragma once

// FST sink of mate-replay: receives the same declarations (from the scope tree that also builds the VCD header) and
// the same time-ordered value lines and timestamps the VCD writer prints, and feeds them to Verilator's fstapi.
//
// fstapi needs a seekable output and creates side files (and unlinks its output, and a '<name>.hier' file, when it
// starts), so the stream is written to '<dir of OUT>/.mate-fst-XXXXXX/trace.fst' and renamed over OUT only after it was
// closed and read back completely (see finish()); the temporary directory is removed in every other case, including
// SIGINT/SIGTERM/SIGHUP/SIGXFSZ (unless they were ignored at start), a crash signal, and exit() inside fstapi.
// fstapi's other side files are made with tmpfile(): they live in $TMPDIR or /tmp, not next to OUT.
//
// Two builds exist (src/replay/CMakeLists logic in the top-level CMakeLists.txt): fst_output.cpp with Verilator's fstapi,
// and fst_output_unsupported.cpp, whose every entry throws "built without FST support". This header does not depend
// on fstapi.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

struct fstWriterContext;  // fstapi.h

namespace mate::replay {

class FstOutput {
public:
    // OUT must be absent or a regular file (not a symlink, device, FIFO or directory): throws otherwise.
    static void checkDestination(const std::string& path);

    FstOutput(const std::string& path, int timescale_exp);
    ~FstOutput();
    FstOutput(const FstOutput&) = delete;
    FstOutput& operator=(const FstOutput&) = delete;

    void scope(const std::string& name);
    void upscope();
    // 'id' is the VCD identifier of the variable (bijective base 94, see vcdId in replay_engine.cpp); variables with
    // the same id are aliases of one FST handle. 'range' is "" or "[hi:lo]", shown after the name as in the VCD.
    void declare(std::string_view id, const std::string& name, const std::string& range, uint32_t width);
    // Strictly increasing timestamps.
    void stamp(int64_t time);
    // Whole VCD value lines ("<bit><id>\n" or "b<bits> <id>\n"); no timestamps; after the first stamp().
    void values(const char* data, size_t size);
    // Closes the writer, reads the file back in a child process under a time limit (hierarchy: scope/variable/alias
    // counts, names, layout and timescale; every value change: count and a hash of (time, handle, value)), publishes it; returns its size in
    // bytes. Throws if anything differs. A window without any change gets fstapi's forced all-x time-0 values (see .cpp).
    uint64_t finish();

private:
    struct Signal {
        uint32_t handle = 0;
        uint32_t width = 0;
    };
    void cleanUp() noexcept;

    std::filesystem::path path_, temp_dir_, temp_file_;
    struct fstWriterContext* ctx_ = nullptr;
    std::vector<Signal> signals_;         // by decoded VCD id
    std::vector<uint32_t> handle_width_;  // by fstapi handle - 1
    // what was handed to fstapi, to be found again on read-back
    uint64_t scopes_ = 0, vars_ = 0, aliases_ = 0;
    uint64_t hier_hash_ = 0;      // order-sensitive hash of the declaration sequence
    uint64_t changes_ = 0;        // value changes handed to fstapi
    uint64_t change_hash_ = 0;    // sum of a hash of (time, handle, value) over all of them
    uint64_t time_ = 0;
    int timescale_exp_ = 0;
    bool stamped_ = false;
    bool handlers_ = false;
};

} // namespace mate::replay
