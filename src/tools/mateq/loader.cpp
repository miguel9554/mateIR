#include "tools/mateq/loader.h"

#include "mateir/ir_json.h"
#include "tools/mateq/sha256.h"

#include <fstream>
#include <regex>
#include <sstream>

namespace mateq {

Loaded loadIR(const std::string& path) {
    std::string data;
    {
        std::ifstream in(path, std::ios::binary);
        if (!in) throw IRError("cannot open " + path);
        std::ostringstream ss;
        ss << in.rdbuf();
        if (in.bad()) throw IRError("cannot read " + path);
        data = ss.str();
    }
    Loaded l;
    try {
        const std::string head = data.substr(0, 4096);
        std::smatch m;
        static const std::regex fv(R"re("format_version"\s*:\s*(\d+))re");
        static const std::regex mv(R"re("mate_version"\s*:\s*"([^"]*)")re");
        if (!std::regex_search(head, m, fv)) throw IRError("no format_version in the first 4 KiB: not a MateIR file");
        l.format_version = std::stoi(m[1]);
        if (!std::regex_search(head, m, mv)) throw IRError("no mate_version in the first 4 KiB: not a MateIR file");
        l.mate_version = m[1];
        std::istringstream is(data);
        mate::MateIRReadOptions opts;
        opts.check_mate_version = false;
        l.ir = std::make_unique<mate::MateIR>(mate::readMateIRJson(is, opts));
        l.ix = std::make_unique<Index>(*l.ir);
        l.top = l.ir->top.name;
        l.sha256 = sha256Hex(data);
    } catch (const IRError&) {
        throw;
    } catch (const std::exception& e) {
        throw IRError(e.what());
    }
    return l;
}

} // namespace mateq
