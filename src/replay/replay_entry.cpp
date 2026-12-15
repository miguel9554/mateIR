// mate-replay entry point. Linked per test with libmate-replay.a and the test's generated DPI
// model archive (<top>_dpi.a), which provides mate_model_create and the native ABI.
#include "replay/replay_main.h"

int main(int argc, char** argv) { return mate::replay::replayMain(argc, argv); }
