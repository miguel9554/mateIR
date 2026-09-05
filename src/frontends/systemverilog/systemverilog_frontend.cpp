#include "frontends/systemverilog/systemverilog_frontend.h"

#include "frontends/systemverilog/systemverilog_pipeline.h"
#include "frontends/systemverilog/passes/extractor.h"
#include "util/source_loc.h"

#include "slang/syntax/SyntaxTree.h"

#include <format>
#include <memory>
#include <set>
#include <span>
#include <string_view>

namespace mate {

std::string SystemVerilogFrontend::name() const {
    return "systemverilog";
}

MateIR SystemVerilogFrontend::compile(const FrontendOptions& options) const {
    std::shared_ptr<slang::syntax::SyntaxTree> tree;

    if (options.source_files.empty()) {
        throw CompilerError("SystemVerilog frontend requires at least one source file");
    }

    if (options.source_files.size() == 1) {
        auto treeResult = slang::syntax::SyntaxTree::fromFile(options.source_files.front());
        if (!treeResult) {
            throw CompilerError("Failed to load file: " + options.source_files.front());
        }
        tree = std::move(treeResult).value();
    } else {
        std::vector<std::string_view> paths(options.source_files.begin(),
                                            options.source_files.end());
        auto treeResult = slang::syntax::SyntaxTree::fromFiles(std::span<const std::string_view>(paths));
        if (!treeResult) {
            throw CompilerError("Failed to load source files");
        }
        tree = std::move(treeResult).value();
    }

    auto& diagnostics = tree->diagnostics();
    bool hasErrors = false;
    for (const auto& diag : diagnostics) {
        if (diag.isError()) {
            hasErrors = true;
            break;
        }
    }
    if (hasErrors) {
        throw CompilerError("Syntax errors found: " + std::to_string(diagnostics.size()) + " diagnostic(s)");
    }

    // The two ways of naming a black box belong to the two modes and do not mix.
    // Infer mode reads no sidecar of any kind -- that is the point of it -- so
    // externality comes from --external there; YAML mode takes it from the
    // '<module>.external.yaml' sidecars, alongside every other sidecar it reads.
    std::set<std::string> externalModules;
    if (options.top_domain_mode == TopDomainMode::Infer) {
        externalModules.insert(options.external_modules.begin(), options.external_modules.end());
    } else {
        externalModules = loadExternalModuleNames(options.source_files, options.domain_files);
    }

    auto extracted = buildIR(*tree, externalModules);

    // Naming a module the source set never declares is a typo, not a black box:
    // fail loudly rather than silently having no effect.
    std::set<std::string> extractedNames;
    for (const auto& module : extracted.modules) extractedNames.insert(module->name);
    for (const auto& name : externalModules) {
        if (!extractedNames.contains(name)) {
            throw CompilerError(std::format(
                "Module '{}' is declared external, but is not declared in any source file",
                name));
        }
    }
    if (options.top_module && externalModules.contains(*options.top_module)) {
        throw CompilerError(std::format(
            "Top module '{}' is declared external; the top module must be elaborated",
            *options.top_module));
    }

    return lowerSystemVerilogToMateIR(extracted, tree->sourceManager(), options);
}

} // namespace mate
