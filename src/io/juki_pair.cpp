// ============================================================================
// juki_pair.cpp — R28: two-sided machine-program pairs (see juki_pair.h).
// ============================================================================
#include "juki_pair.h"
#include "juki_import.h"
#include "core/fileio.h"
#include <algorithm>
#include <cctype>
#include <filesystem>

namespace pcbp::juki {

namespace fs = std::filesystem;

namespace {

std::string lower(std::string s) { for (auto& c : s) c = (char)std::tolower((unsigned char)c); return s; }
fs::path up(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string u8(const fs::path& p) { const std::u8string s = p.u8string(); return std::string(s.begin(), s.end()); }

// side tokens, side 1 then side 2 (lower case). Bracketed forms first; "top"/"bottom" only as whole words.
struct Tok { const char* a; const char* b; bool word; };
const Tok kToks[] = {
    {"[side 1]", "[side 2]", false}, {"[side1]", "[side2]", false}, {"[side_1]", "[side_2]", false},
    {"(side 1)", "(side 2)", false}, {"side 1", "side 2", false}, {"side1", "side2", false}, {"side_1", "side_2", false},
    {"top", "bottom", true}, {"top", "bot", true}, {"[top]", "[bottom]", false}, {"[top]", "[bot]", false},
};

bool word_at(const std::string& s, size_t pos, size_t len) {
    auto alnum = [](char c) { return std::isalnum((unsigned char)c) != 0; };
    return (pos == 0 || !alnum(s[pos - 1])) && (pos + len >= s.size() || !alnum(s[pos + len]));
}

} // namespace

std::string find_side_partner(const std::string& path, int* this_side) {
    std::error_code ec;
    const fs::path p = up(path);
    const std::string name = u8(p.filename()), lname = lower(name);
    const fs::path dir = p.parent_path().empty() ? fs::path(".") : p.parent_path();
    std::vector<std::string> cands;   // lower-case candidate names, with the side we are
    std::vector<int> sides;
    for (const Tok& t : kToks)
        for (int side = 1; side <= 2; ++side) {
            const std::string from = side == 1 ? t.a : t.b, to = side == 1 ? t.b : t.a;
            const size_t pos = lname.rfind(from);
            if (pos == std::string::npos || (t.word && !word_at(lname, pos, from.size()))) continue;
            cands.push_back(lname.substr(0, pos) + to + lname.substr(pos + from.size()));
            sides.push_back(side);
        }
    if (cands.empty()) return {};
    for (auto& e : fs::directory_iterator(dir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        const std::string n = lower(u8(e.path().filename()));
        if (n == lname) continue;
        for (size_t i = 0; i < cands.size(); ++i)
            if (n == cands[i]) {
                if (this_side) *this_side = sides[i];
                return u8(e.path());
            }
    }
    return {};
}

bool import_program_pair(const std::string& side1, const std::string& side2, Project& out, PairResult& res, std::string& err) {
    std::vector<uint8_t> d1, d2;
    if (!read_file(side1, d1, err) || !read_file(side2, d2, err)) return false;
    Project a, b;
    ImportOptions o1, o2;
    o1.point_name = kSmdSide1;
    o2.point_name = kSmdSide2;
    ImportResult r1, r2;
    if (!import_juki(d1, a, o1, r1, err)) { err = u8(up(side1).filename()) + ": " + err; return false; }
    if (!import_juki(d2, b, o2, r2, err)) { err = u8(up(side2).filename()) + ": " + err; return false; }
    for (auto& w : r1.warnings) res.warnings.push_back("Side 1: " + w);
    for (auto& w : r2.warnings) res.warnings.push_back("Side 2: " + w);
    res.side1_placements = r1.placements;
    res.side2_placements = r2.placements;

    // ---- Side 2 layer: b's machine setup on a's "SMD Side 2"
    const int pb = b.point_index(kSmdSide2);
    int pa = a.point_index(kSmdSide2);
    if (pb < 0) { err = "side 2 program produced no layer"; return false; }
    if (pa < 0) { a.model.points.push_back(b.model.points[(size_t)pb]); pa = (int)a.model.points.size() - 1; }
    else a.model.points[(size_t)pa] = b.model.points[(size_t)pb];
    const int p1 = a.point_index(kSmdSide1);
    if (p1 >= 0) { a.model.points[(size_t)p1].link = 1; }
    a.model.points[(size_t)pa].link = 1;

    // ---- parts / packages (program-derived names; keep Side 1's on a clash)
    for (auto& [k, v] : b.packages) a.packages.emplace(k, v);
    for (auto& [k, v] : b.parts) a.parts.emplace(k, v);

    // ---- placements (fiducials stay Side 1's: the two programs' marks are the same board marks)
    int moved = 0;
    for (auto c : b.comps) {
        if (c.feature != Feature::Component) continue;
        c.assigned_point = pa;
        a.add_component(c);
        ++moved;
    }
    if (a.images.size() != b.images.size())
        res.warnings.push_back("the two programs have different panel layouts (" + std::to_string(a.images.size()) + " vs " +
                               std::to_string(b.images.size()) + " boards); Side 1's layout is kept");
    res.warnings.push_back("Side 2 placements are shown in Side 2 program coordinates (machine view), not mirrored onto Side 1");
    {   // job name = file name without the side token (the programs' internal names carry the side)
        std::string stem = u8(up(side1).stem());
        for (const Tok& t : kToks) {   // job name without the side token
            const std::string ls = lower(stem);
            const size_t pos = ls.rfind(t.a);
            if (pos != std::string::npos && (!t.word || word_at(ls, pos, std::string(t.a).size()))) { stem.erase(pos, std::string(t.a).size()); break; }
        }
        std::string t;   // collapse the gap the token left; drop a trailing "SMT" ("<job> Top SMT")
        for (char ch : stem) if (!(ch == ' ' && !t.empty() && t.back() == ' ')) t += ch;
        auto strip_end = [&]() { while (!t.empty() && (t.back() == ' ' || t.back() == '_' || t.back() == '-')) t.pop_back(); };
        strip_end();
        if (t.size() > 4 && lower(t.substr(t.size() - 4)) == " smt") { t.resize(t.size() - 4); strip_end(); }
        if (!t.empty()) a.info.name = t;
    }
    a.info.original_filename = side1;
    out = std::move(a);
    (void)moved;
    return true;
}

} // namespace pcbp::juki
