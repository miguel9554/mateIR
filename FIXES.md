# Fixes

## SystemVerilog extractor

- `src/frontends/systemverilog/passes/extractor.cpp`: `handle(const ParameterDeclarationStatementSyntax&)` currently treats every module-body parameter declaration as a localparam. This is incorrect: module-body `parameter` declarations should be rejected, while module-body `localparam` declarations should be accepted and stored as localparams.
- `src/frontends/systemverilog/syntax_helpers.cpp`: module header parameter extraction currently puts all `#(...)` declarations into `UnresolvedModule::parameters`. This should distinguish by keyword so header `parameter` entries go to `parameters` and header `localparam` entries go to `localparams`.
- Package `parameter` vs `localparam` is intentionally not called out here; per the note from the LRM discussion, treating them equivalently in packages is acceptable for this codebase.

## Frontend diagnostics

- `src/frontends/systemverilog/passes/elaboration.cpp`: frontend helpers that operate on Slang syntax should stop taking ad hoc bags of parameters plus optional `SourceManager*`. Introduce a single context object for the current frontend/elaboration state and make source-aware error reporting mandatory through that context, instead of threading incomplete optional source-manager plumbing through helper calls.
