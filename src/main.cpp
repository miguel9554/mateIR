#include "dpi_codegen/dpi_codegen.h"
#include "dpi_codegen/dpi_lib_link.h"
#include "frontends/systemverilog/systemverilog_frontend.h"
#include "mateir/ir_json.h"
#include "sim/runtime_model.h"
#include "util/cli_version.h"
#include "util/source_loc.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace mate;

namespace {

// 64-bit FNV-1a, lowercase hex: the IR identity recorded in +MATE_DPI_RECORD headers
// (src/abi/dpi_recording_format.md).
std::string fnv1a64Hex(const std::string& bytes) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (unsigned char c : bytes) {
        h ^= c;
        h *= 0x100000001b3ULL;
    }
    char buf[17];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(h));
    return buf;
}

void printUsage(const char* progName) {
    std::cerr << "Usage: " << progName << " [options] <source1.v> [source2.v ...]\n"
              << "\nOptions:\n"
              << "  --version                 Print release and MateIR version information\n"
              << "  --frontend <name>         HDL frontend: systemverilog (default)\n"
              << "  --top <module>            Top module name (required for multi-file designs)\n"
              << "  --domains <file>          Top-level domain YAML file\n"
              << "  --infer-top-domains       Infer top-level clocks/resets instead of loading --domains\n"
              << "  --infer-synchronizers     Infer CDC synchronizer flops instead of loading .cdc.yaml sidecars\n"
              << "  --emit-inferred-domains <file>\n"
              << "                            Write inferred top-level domains YAML (infer mode only)\n"
              << "  --emit-inferred-synchronizers <dir>\n"
              << "                            Write inferred CDC synchronizer YAMLs to dir (infer mode only)\n"
              << "  --ir <path>               Load a MateIR JSON file (from --emit-ir or debug_output/<top>/mateir.json)\n"
              << "                            instead of compiling sources; incompatible with frontend options\n"
              << "  --emit-ir <path>          Also write the final MateIR as JSON to <path>\n"
              << "  --dpi-lib                 Generate DPI glue/native model and compile them into\n"
              << "                            a single static library any SV simulator can link\n"
              << "  --output-dir <dir>        Directory for --dpi-lib generated .cpp/.sv output\n"
              << "  --module-name <name>      SV module name for --dpi-lib generated wrapper\n"
              << "  --function-prefix <name>  C function name prefix for --dpi-lib generated glue\n"
              << "  --dpi-no-observables      Build a compute-only --dpi-lib model: drop the per-node\n"
              << "                            internal-signal storage writes. Faster, but the model\n"
              << "                            cannot be introspected or replayed with internal signals\n"
              << "  --dpi-out-lib <path>      Output path for the --dpi-lib compiled static library\n"
              << "  --dpi-include-dirs <d1,d2,...>\n"
              << "                            Extra -I directories for compiling --dpi-lib output\n"
              << "  --dpi-link-libs <lib1.a,lib2.a,...>\n"
              << "                            Static libraries whose objects are folded into the\n"
              << "                            --dpi-lib output archive\n"
              << "  --dpi-cxx-flags <flags>   Extra whitespace-separated compile flags for the\n"
              << "                            --dpi-lib output (e.g. sanitizer flags)\n"
              << "  --cxx <path>              C++ compiler for --dpi-lib (default: c++)\n"
              << "  --ar <path>               Archiver for --dpi-lib (default: ar)\n"
              << "  --strict-flop-init        ASIC-strict mode: reject declaration initializers\n"
              << "                            on flops (e.g. `logic q = 1'b0;`)\n"
              << "  --debug-nodes <n1,n2,...> Comma-separated node names for debug DOTs\n"
              << "  --dump-passes             Dump per-pass DFG .dot/.json\n"
              << "  --check-dfg-types=<mode>  DFG node-type checks after every pass: off, log (compare with\n"
              << "                            the forward type rule, dfg_type_check.log) or check (throw on\n"
              << "                            a non-width-only node type). Default: check in dev builds\n"
              << "                            (not release)\n"
              << "  --params <K=V,K=V,...>    Comma-separated top parameter overrides\n";
}

// Splits at commas outside braces and parentheses, so `P={a,b}` stays one entry.
std::vector<std::string> splitComma(const std::string& s) {
    std::vector<std::string> result;
    std::string token;
    int depth = 0;
    for (char ch : s) {
        if (ch == '{' || ch == '(') ++depth;
        else if ((ch == '}' || ch == ')') && depth > 0) --depth;
        if (ch == ',' && depth == 0) {
            if (!token.empty()) result.push_back(token);
            token.clear();
        } else {
            token += ch;
        }
    }
    if (!token.empty()) result.push_back(token);
    return result;
}

void parseParams(const std::string& paramsStr, std::map<std::string, std::string>& out) {
    if (paramsStr.empty()) return;
    for (const auto& kv : splitComma(paramsStr)) {
        auto eq = kv.find('=');
        if (eq == std::string::npos) {
            throw CompilerError("--params entry '" + kv + "' must be KEY=VALUE");
        }
        out[kv.substr(0, eq)] = kv.substr(eq + 1);
    }
}

std::vector<DebugNodeSpec> parseDebugNodes(const std::string& debugNodesStr) {
    std::vector<DebugNodeSpec> specs;
    if (debugNodesStr.empty()) return specs;
    for (const auto& entry : splitComma(debugNodesStr)) {
        auto colon = entry.find(':');
        if (colon == std::string::npos)
            specs.push_back({"", entry});
        else
            specs.push_back({entry.substr(0, colon), entry.substr(colon + 1)});
    }
    return specs;
}

std::unique_ptr<Frontend> makeFrontend(const std::string& frontendName) {
    if (frontendName == "systemverilog" || frontendName == "sv" || frontendName == "verilog") {
        return std::make_unique<SystemVerilogFrontend>();
    }
    throw CompilerError("Unknown frontend: " + frontendName);
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--version") == 0) {
        printCliVersion(std::cout, "mate");
        return 0;
    }

    bool dpiLibMode = false;
    bool dpiObservables = true;
    bool dumpPasses = false;
    std::string frontendName = "systemverilog";
    std::string topModule;
    std::string outputDir;
    std::string debugNodesStr;
    std::string paramsStr;
    std::string checkDfgTypesStr;
    std::string emitInferredDomainsPath;
    std::string emitInferredSynchronizersDir;
    std::string emitIrPath;
    std::string irPath;
    std::vector<std::string> frontendOnlyFlags;  // frontend options given, an error with --ir
    std::string moduleName;
    std::string functionPrefix;
    std::string dpiOutLibStr;
    std::string dpiIncludeDirsStr;
    std::string dpiLinkLibsStr;
    std::string dpiCxxFlagsStr;
    std::string cxxPath = "c++";
    std::string arPath = "ar";
    std::vector<std::string> domainFiles;
    std::vector<std::string> sourceFiles;
    TopDomainMode topDomainMode = TopDomainMode::Yaml;
    bool inferSynchronizers = false;
    bool strictFlopInit = false;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--dpi-lib") == 0) {
            dpiLibMode = true;
        } else if (std::strcmp(argv[i], "--dpi-no-observables") == 0) {
            dpiObservables = false;
        } else if (std::strcmp(argv[i], "--infer-top-domains") == 0) {
            topDomainMode = TopDomainMode::Infer;
            frontendOnlyFlags.push_back(argv[i]);
        } else if (std::strcmp(argv[i], "--infer-synchronizers") == 0) {
            inferSynchronizers = true;
            frontendOnlyFlags.push_back(argv[i]);
        } else if (std::strncmp(argv[i], "--check-dfg-types=", 18) == 0) {
            checkDfgTypesStr = argv[i] + 18;
            frontendOnlyFlags.push_back("--check-dfg-types");
        } else if (std::strcmp(argv[i], "--dump-passes") == 0) {
            dumpPasses = true;
            frontendOnlyFlags.push_back(argv[i]);
        } else if (std::strcmp(argv[i], "--strict-flop-init") == 0) {
            strictFlopInit = true;
            frontendOnlyFlags.push_back(argv[i]);
        } else if (std::strcmp(argv[i], "--frontend") == 0 ||
                   std::strcmp(argv[i], "--top") == 0 ||
                   std::strcmp(argv[i], "--output-dir") == 0 ||
                   std::strcmp(argv[i], "--debug-nodes") == 0 ||
                   std::strcmp(argv[i], "--params") == 0 ||
                   std::strcmp(argv[i], "--emit-inferred-domains") == 0 ||
                   std::strcmp(argv[i], "--emit-inferred-synchronizers") == 0 ||
                   std::strcmp(argv[i], "--emit-ir") == 0 ||
                   std::strcmp(argv[i], "--ir") == 0 ||
                   std::strcmp(argv[i], "--module-name") == 0 ||
                   std::strcmp(argv[i], "--function-prefix") == 0 ||
                   std::strcmp(argv[i], "--dpi-out-lib") == 0 ||
                   std::strcmp(argv[i], "--dpi-include-dirs") == 0 ||
                   std::strcmp(argv[i], "--dpi-link-libs") == 0 ||
                   std::strcmp(argv[i], "--dpi-cxx-flags") == 0 ||
                   std::strcmp(argv[i], "--cxx") == 0 ||
                   std::strcmp(argv[i], "--ar") == 0) {
            if (i + 1 >= argc) {
                std::cerr << "ERROR: " << argv[i] << " requires an argument\n";
                printUsage(argv[0]);
                return 1;
            }
            std::string opt = argv[i];
            std::string value = argv[++i];
            if (opt == "--frontend" || opt == "--debug-nodes" || opt == "--params" ||
                opt == "--emit-inferred-domains" || opt == "--emit-inferred-synchronizers") {
                frontendOnlyFlags.push_back(opt);
            }
            if (opt == "--frontend") frontendName = value;
            else if (opt == "--top") topModule = value;
            else if (opt == "--output-dir") outputDir = value;
            else if (opt == "--debug-nodes") debugNodesStr = value;
            else if (opt == "--params") paramsStr = value;
            else if (opt == "--emit-inferred-domains") emitInferredDomainsPath = value;
            else if (opt == "--emit-inferred-synchronizers") emitInferredSynchronizersDir = value;
            else if (opt == "--emit-ir") emitIrPath = value;
            else if (opt == "--ir") irPath = value;
            else if (opt == "--module-name") moduleName = value;
            else if (opt == "--function-prefix") functionPrefix = value;
            else if (opt == "--dpi-out-lib") dpiOutLibStr = value;
            else if (opt == "--dpi-include-dirs") dpiIncludeDirsStr = value;
            else if (opt == "--dpi-link-libs") dpiLinkLibsStr = value;
            else if (opt == "--dpi-cxx-flags") dpiCxxFlagsStr = value;
            else if (opt == "--cxx") cxxPath = value;
            else if (opt == "--ar") arPath = value;
        } else if (std::strcmp(argv[i], "--domains") == 0) {
            while (i + 1 < argc && argv[i + 1][0] != '-') {
                std::string_view arg(argv[i + 1]);
                if (!arg.ends_with(".yaml") && !arg.ends_with(".yml")) break;
                domainFiles.push_back(argv[++i]);
            }
            frontendOnlyFlags.push_back("--domains");
            if (domainFiles.empty()) {
                std::cerr << "ERROR: --domains requires at least one .yaml file\n";
                printUsage(argv[0]);
                return 1;
            }
        } else if (argv[i][0] == '-') {
            std::cerr << "ERROR: Unknown option: " << argv[i] << "\n";
            printUsage(argv[0]);
            return 1;
        } else {
            sourceFiles.push_back(argv[i]);
        }
    }

    try {
        const bool fromIr = !irPath.empty();
        if (fromIr) {
            // The IR is the final output of the frontend: nothing a frontend option controls can
            // still apply, so refuse rather than silently ignore.
            if (!sourceFiles.empty()) throw CompilerError("--ir cannot be combined with source files");
            if (!frontendOnlyFlags.empty()) {
                std::string list;
                for (const auto& f : frontendOnlyFlags) list += (list.empty() ? "" : ", ") + f;
                throw CompilerError("--ir cannot be combined with frontend-only option(s): " + list);
            }
        } else if (sourceFiles.empty()) {
            printUsage(argv[0]);
            return 1;
        }
        if (sourceFiles.size() > 1 && topModule.empty()) {
            throw CompilerError("Multiple source files require --top <module>");
        }
        if (dpiLibMode) {
            // With --ir the top module defaults to the IR's top (checked after loading).
            if (topModule.empty() && !fromIr) throw CompilerError("--dpi-lib requires --top <module>");
            if (outputDir.empty()) throw CompilerError("--dpi-lib requires --output-dir <dir>");
            if (moduleName.empty()) throw CompilerError("--dpi-lib requires --module-name <name>");
            if (functionPrefix.empty()) {
                throw CompilerError("--dpi-lib requires --function-prefix <prefix>");
            }
            if (dpiOutLibStr.empty()) throw CompilerError("--dpi-lib requires --dpi-out-lib <path>");
        }
        if (!dpiObservables && !dpiLibMode) {
            throw CompilerError("--dpi-no-observables requires --dpi-lib");
        }
        if (topDomainMode == TopDomainMode::Infer && !domainFiles.empty()) {
            throw CompilerError("--infer-top-domains cannot be used with --domains");
        }
        if (!emitInferredDomainsPath.empty() && topDomainMode != TopDomainMode::Infer) {
            throw CompilerError("--emit-inferred-domains requires --infer-top-domains");
        }
        if (!emitInferredSynchronizersDir.empty() && !inferSynchronizers) {
            throw CompilerError("--emit-inferred-synchronizers requires --infer-synchronizers");
        }

        std::cout << "========================================\n";
        std::cout << "mate\n";
        std::cout << "========================================\n";
        if (fromIr) {
            std::cout << "IR: " << irPath << "\n";
        } else {
            std::cout << "Frontend: " << frontendName << "\n";
            std::cout << "Sources: ";
            for (size_t i = 0; i < sourceFiles.size(); ++i) {
                if (i > 0) std::cout << ", ";
                std::cout << sourceFiles[i];
            }
            std::cout << "\n";
        }
        std::cout << "----------------------------------------\n";

        FrontendOptions frontendOptions;
        frontendOptions.source_files = sourceFiles;
        frontendOptions.infer_synchronizers = inferSynchronizers;
        if (!topModule.empty()) frontendOptions.top_module = topModule;
        frontendOptions.domain_files = domainFiles;
        frontendOptions.top_domain_mode = topDomainMode;
        if (!emitInferredDomainsPath.empty()) {
            frontendOptions.emit_inferred_domains_path = emitInferredDomainsPath;
        }
        if (!emitInferredSynchronizersDir.empty()) {
            frontendOptions.emit_inferred_synchronizers_dir = emitInferredSynchronizersDir;
        }
        frontendOptions.debug_dfg_nodes = parseDebugNodes(debugNodesStr);
        frontendOptions.dump_passes = dumpPasses;
        if (checkDfgTypesStr == "log") {
            frontendOptions.check_dfg_types = DfgTypeCheckMode::Log;
        } else if (checkDfgTypesStr == "check") {
            frontendOptions.check_dfg_types = DfgTypeCheckMode::Check;
        } else if (checkDfgTypesStr == "off") {
            frontendOptions.check_dfg_types = DfgTypeCheckMode::Off;
        } else if (!checkDfgTypesStr.empty()) {
            throw CompilerError("--check-dfg-types must be 'off', 'log' or 'check', got '" +
                                checkDfgTypesStr + "'");
        }
        frontendOptions.allow_flop_initial_values = !strictFlopInit;
        parseParams(paramsStr, frontendOptions.parameters);

        MateIR mateir;
        if (fromIr) {
            std::ifstream irIn(irPath);
            if (!irIn) throw CompilerError("--ir: cannot open " + irPath + " for reading");
            const auto loadStart = std::chrono::steady_clock::now();
            mateir = readMateIRJson(irIn);
            const auto loadMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - loadStart).count();
            std::cout << "Loaded IR in " << loadMs << " ms\n";
            if (!topModule.empty() && topModule != mateir.top.name) {
                throw CompilerError("--top '" + topModule + "' does not match the IR's top module '" +
                                    mateir.top.name + "'");
            }
            topModule = mateir.top.name;
        } else {
            auto frontend = makeFrontend(frontendName);
            mateir = frontend->compile(frontendOptions);
        }
        const size_t frontendModuleCount = mateir.frontend_module_count;

        if (!emitIrPath.empty()) {
            std::ofstream irOut(emitIrPath);
            if (!irOut) throw CompilerError("--emit-ir: cannot open " + emitIrPath + " for writing");
            writeMateIRJson(mateir, irOut);
        }

        // A run that only writes the IR (--emit-ir without --dpi-lib) skips the full dump;
        // mateq queries the written file.
        if (!dpiLibMode && emitIrPath.empty()) {
            std::cout << "----------------------------------------\n";
            std::cout << "\nmateir:\n";
            std::cout << "========================================\n";
            mateir.top.print();
            std::cout << "\n";
        }

        if (dpiLibMode) {
            // Identity of the IR the model is generated from: the bytes of the --ir file, or the
            // serialization of the compiled IR (the two agree: the IR round-trips exactly).
            std::string irHash;
            if (fromIr) {
                std::ifstream irBytes(irPath, std::ios::binary);
                std::ostringstream irText;
                irText << irBytes.rdbuf();
                irHash = fnv1a64Hex(irText.str());
            } else {
                std::ostringstream irText;
                writeMateIRJson(mateir, irText);
                irHash = fnv1a64Hex(irText.str());
            }
            std::cout << "========================================\n";
            std::cout << "Generating DPI glue and native model...\n";
            std::cout << "========================================\n";
            RtlRuntimeModel runtimeModel(std::move(mateir));

            DpiCodegenConfig dpiConfig;
            dpiConfig.top_module = topModule;
            dpiConfig.out_dir = outputDir;
            dpiConfig.module_name = moduleName;
            dpiConfig.function_prefix = functionPrefix;
            dpiConfig.emit_observables = dpiObservables;
            dpiConfig.mate_version = MATE_VERSION_STRING;
            dpiConfig.top_params = paramsStr;
            dpiConfig.strict_flop_init = fromIr ? 2 : (strictFlopInit ? 1 : 0);
            dpiConfig.ir_hash = irHash;
            DpiCodegenOutput codegenOutput = generateDpiCodegen(dpiConfig, runtimeModel);

            std::cout << "Compiling into " << dpiOutLibStr << "...\n";
            DpiLibLinkConfig linkConfig;
            linkConfig.sources.push_back(codegenOutput.dpi_cpp);
            linkConfig.o2_sources.push_back(codegenOutput.dpi_cpp);
            linkConfig.sources.insert(linkConfig.sources.end(),
                                      codegenOutput.model_cpps.begin(),
                                      codegenOutput.model_cpps.end());
            linkConfig.out_lib = dpiOutLibStr;
            linkConfig.cxx = cxxPath;
            linkConfig.ar = arPath;
            for (const auto& dir : splitComma(dpiIncludeDirsStr)) {
                linkConfig.include_dirs.emplace_back(dir);
            }
            for (const auto& lib : splitComma(dpiLinkLibsStr)) {
                linkConfig.link_libs.emplace_back(lib);
            }
            {
                std::istringstream flagStream(dpiCxxFlagsStr);
                std::string flag;
                while (flagStream >> flag) linkConfig.extra_cxx_flags.push_back(flag);
            }
            linkDpiLib(linkConfig);
        }

        std::cout << "========================================\n";
        std::cout << "Compilation completed successfully\n";
        std::cout << "Found " << frontendModuleCount << " module(s).\n";
    } catch (const CompilerError& e) {
        std::cerr << "ERROR: " << e.what() << "\n";
        for (const auto& note : e.notes) std::cerr << "  " << note << '\n';
        return 1;
    } catch (const std::exception& e) {
        std::cerr << "ERROR: " << e.what() << "\n";
        return 1;
    }

    return 0;
}
