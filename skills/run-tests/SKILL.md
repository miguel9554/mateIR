---
name: run-tests
description: Run the repo's canonical build and test workflows. Use this when validating compiler changes, running one test, running regression, or understanding expected-failure tests. Prefer the existing Makefile and tests/regression.py flows.
---

Canonical builds:
- `make dev`
- `make sanitized`
- `make debug`
- `python tests/regression.py`

Important:
- regression is DPI-only: PASS tests run `make simulate DPI=1` in `work/verilator` (a frontend run writes `rtl/generated/<top>.mateir.json`, then `mate --ir ... --dpi-lib` builds the model from it); FAIL tests run a plain `mate` compile
- `--build sanitized` (default `dev`) runs mate, the generated DPI model, and the Verilator link under ASan/UBSan
- debug builds require Debug slang
- prefer wrapping build, test, and compiler commands with `scripts/docker-run.sh` unless the current environment is already known-good

Per-test workflows:
- PASS test: `make -C tests/<name>/work/verilator simulate DPI=1`
- static only: `make -C tests/<name>/work/static stats` (builds the IR, runs `mateq stats`; query it further with the `mateq` skill)

Regression behavior:
- runs `tests/check_dfg_api_surface.py`
- runs `tests/check_module_node_api_surface.py`
- then runs tests from `tests/regression_tests.txt`

Test layout:
- `rtl/`
- `tb/`
- `work/static`
- `work/verilator`

Do not invent alternate test entry points unless the repo lacks one.
