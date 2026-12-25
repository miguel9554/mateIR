#include "frontends/systemverilog/systemverilog_frontend.h"

#include "frontends/systemverilog/systemverilog_pipeline.h"
#include "frontends/systemverilog/passes/extractor.h"
#include "util/source_loc.h"

#include "slang/syntax/SyntaxTree.h"
#include "slang/text/SourceManager.h"

#include <cctype>
#include <format>
#include <fstream>
#include <memory>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace mate {

namespace {

// Return a view of `s` with leading ASCII whitespace removed.
std::string_view ltrim(std::string_view s) {
    size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) {
        ++i;
    }
    return s.substr(i);
}

bool isTranslatePragma(std::string_view line, std::string_view command) {
    constexpr std::string_view comment = "//";
    constexpr std::string_view pragma = "pragma";
    if (!line.starts_with(comment)) {
        return false;
    }
    line = ltrim(line.substr(comment.size()));
    if (!line.starts_with(pragma) || line.size() == pragma.size() ||
        !std::isspace(static_cast<unsigned char>(line[pragma.size()]))) {
        return false;
    }
    line = ltrim(line.substr(pragma.size()));
    return line.starts_with(command) &&
           (line.size() == command.size() || std::isspace(static_cast<unsigned char>(line[command.size()])));
}

// Read the entire contents of a source file into a string.
std::string readFileText(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw CompilerError("Failed to open source file: " + path);
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    if (file.bad()) {
        throw CompilerError("Failed to read source file: " + path);
    }
    return buffer.str();
}

// Replace regions between matching // pragma translate_off / // pragma translate_on
// pairs with blank lines.  Blank lines keep source line numbers aligned with the
// original file so slang diagnostics remain useful.  Mismatched pairs are reported
// as located errors.
std::string stripTranslateOffRegions(const std::string& path, const std::string& text) {
    std::istringstream in(text);
    std::ostringstream out;
    std::string line;
    bool inRegion = false;
    size_t lineNo = 0;
    size_t offLineNo = 0;

    while (std::getline(in, line)) {
        ++lineNo;
        const std::string_view trimmed = ltrim(line);
        const bool off = isTranslatePragma(trimmed, "translate_off");
        const bool on = isTranslatePragma(trimmed, "translate_on");

        if (off) {
            if (inRegion) {
                throw CompilerError(std::format(
                    "Nested '// pragma translate_off' at {}:{} (previous region started at {}:{})",
                    path, lineNo, path, offLineNo));
            }
            inRegion = true;
            offLineNo = lineNo;
            out << "\n";
        } else if (on) {
            if (!inRegion) {
                throw CompilerError(std::format(
                    "Unmatched '// pragma translate_on' at {}:{}", path, lineNo));
            }
            inRegion = false;
            out << "\n";
        } else if (inRegion) {
            // Preserve the line number but drop the simulation-only text.
            out << "\n";
        } else {
            out << line << "\n";
        }
    }

    if (inRegion) {
        throw CompilerError(std::format(
            "Unmatched '// pragma translate_off' at {}:{} (no matching '// pragma translate_on')",
            path, offLineNo));
    }

    return out.str();
}

} // namespace

std::string SystemVerilogFrontend::name() const {
    return "systemverilog";
}

MateIR SystemVerilogFrontend::compile(const FrontendOptions& options) const {
    if (options.source_files.empty()) {
        throw CompilerError("SystemVerilog frontend requires at least one source file");
    }

    // Load every source file, strip // pragma translate_off / // pragma translate_on
    // regions, and hand the resulting in-memory buffers to slang.  Using a local
    // SourceManager keeps paths intact for diagnostics and `include resolution.
    slang::SourceManager sourceManager;
    std::vector<slang::SourceBuffer> buffers;
    buffers.reserve(options.source_files.size());

    for (const auto& path : options.source_files) {
        const std::string originalText = readFileText(path);
        const std::string strippedText = stripTranslateOffRegions(path, originalText);
        slang::SourceBuffer buffer = sourceManager.assignText(path, strippedText);
        if (!buffer) {
            throw CompilerError("Failed to assign source buffer for: " + path);
        }
        buffers.push_back(buffer);
    }

    auto tree = slang::syntax::SyntaxTree::fromBuffers(buffers, sourceManager);
    if (!tree) {
        throw CompilerError("Failed to parse source files");
    }

    auto& diagnostics = tree->diagnostics();
    for (const auto& diag : diagnostics) {
        if (diag.isError()) {
            const auto loc = sourceManager.getFullyExpandedLoc(diag.location);
            throw CompilerError("Syntax errors found: " + std::to_string(diagnostics.size()) + " diagnostic(s)",
                                SourceLoc{.file = std::string(sourceManager.getFileName(loc)),
                                          .line = sourceManager.getLineNumber(loc),
                                          .column = sourceManager.getColumnNumber(loc)});
        }
    }

    std::set<std::string> externalModules = loadExternalModuleNames(
        options.source_files, options.domain_files);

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
