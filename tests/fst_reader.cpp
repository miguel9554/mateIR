// Decodes an FST file with the fstapi that ships with Verilator (the one mate-replay writes with) into VCD text on
// stdout: the header (fstReaderProcessHier) and every value change (fstReaderIterBlocks). Used by
// tests/check_fst_replay.py, which compares that text with mate-replay's VCD.
#include "fstapi.h"

#include <cstdio>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fputs("usage: fst-reader FILE.fst\n", stderr);
        return 2;
    }
    fstReaderContext* reader = fstReaderOpen(argv[1]);
    if (!reader) {
        std::fprintf(stderr, "cannot open FST: %s\n", argv[1]);
        return 1;
    }
    bool ok = fstReaderProcessHier(reader, stdout) != 0;
    if (ok) {
        fstReaderSetFacProcessMaskAll(reader);
        ok = fstReaderIterBlocks(reader, nullptr, nullptr, stdout) != 0;
    }
    fstReaderClose(reader);
    if (!ok || std::fflush(stdout) != 0 || std::ferror(stdout)) {
        std::fprintf(stderr, "cannot decode FST: %s\n", argv[1]);
        return 1;
    }
    return 0;
}
