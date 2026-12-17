// The read-back of FstOutput::finish() must refuse a file whose names, ranges or timescale differ from what was declared.
// A flipped bit in the hierarchy of a published file cannot be produced on demand (it is compressed), so each case makes the
// writer's record of what it declared differ from the file instead: the expectation is taken from a second writer that
// declared another name / range / timescale. The same comparison runs on both sides, so this is the same refusal.
// Built and run by tests/check_fst_replay.py (selftest) against build/dev/libmate-replay.a; prints PASS or exits nonzero.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

// the members that record what was declared are private: reached through this redefinition (test only)
#define private public
#include "replay/fst_output.h"
#undef private

namespace {
using mate::replay::FstOutput;

// One scope with one 4-bit variable and one change.
void fill(FstOutput& o, const std::string& name, const std::string& range) {
    o.scope("top");
    o.declare("!", name, range, 4);
    o.upscope();
    o.stamp(0);
    const std::string line = "b0101 !\n";
    o.values(line.data(), line.size());
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::filesystem::path dir = argv[1];
    int failures = 0;
    auto expectation = [&](const std::string& name, const std::string& range, int ts) {
        FstOutput b(( dir / "expect.fst").string(), ts);
        fill(b, name, range);
        return b.hier_hash_;
    };
    auto run = [&](const char* label, const std::string& name, const std::string& range, int ts, uint64_t expected_hash, int expected_ts,
                   bool must_fail) {
        const auto target = dir / "out.fst";
        std::filesystem::remove(target);
        bool failed = false;
        std::string what;
        try {
            FstOutput a(target.string(), ts);
            fill(a, name, range);
            a.hier_hash_ = expected_hash;
            a.timescale_exp_ = expected_ts;
            a.finish();
        } catch (const std::exception& e) {
            failed = true;
            what = e.what();
        }
        const bool published = std::filesystem::exists(target);
        const bool ok = failed == must_fail && published == !must_fail;
        std::printf("%s %s: %s%s\n", ok ? "ok  " : "FAIL", label, failed ? "refused" : "accepted", failed ? (": " + what.substr(0, 90)).c_str() : "");
        failures += !ok;
    };
    const uint64_t good = expectation("alpha_signal", "[3:0]", -12);
    run("unchanged file", "alpha_signal", "[3:0]", -12, good, -12, false);
    run("name differs", "alpha_signal", "[3:0]", -12, expectation("alpia_signal", "[3:0]", -12), -12, true);
    run("range differs", "alpha_signal", "[3:0]", -12, expectation("alpha_signal", "[2:0]", -12), -12, true);
    run("timescale differs", "alpha_signal", "[3:0]", -12, good, -11, true);
    std::printf(failures ? "FAIL\n" : "PASS\n");
    return failures != 0;
}
