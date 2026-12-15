// ============================================================================
// test_juki_pair.cpp — R28: two-sided program pairs -> one project, two linked layers (synthetic programs).
// ============================================================================
#include "../src/core/side_bom.h"
#include "../src/core/sides.h"
#include "../src/io/juki_pair.h"
#include <cstdio>
#include <filesystem>

using namespace pcbp;
namespace fs = std::filesystem;
static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) ++g_pass; else { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static std::string touch(const fs::path& p, const fs::path& src = {}) {
    if (src.empty()) { FILE* f = std::fopen(p.string().c_str(), "wb"); if (f) std::fclose(f); }
    else fs::copy_file(src, p, fs::copy_options::overwrite_existing);
    return p.string();
}

int main() {
    const fs::path src = fs::absolute("tests/data/hlc/juki_resave/single.h8h");
    const fs::path d = fs::temp_directory_path() / "pcbp_test_juki_pair";
    fs::remove_all(d); fs::create_directories(d);
    {   // partner names
        const std::string a = touch(d / "123-01 [Side 1].h8h"), b = touch(d / "123-01 [Side 2].h8h");
        int side = 0;
        CHECK(juki::find_side_partner(a, &side) == b && side == 1);
        CHECK(juki::find_side_partner(b, &side) == a && side == 2);
        const std::string c = touch(d / "456 [SIDE1].H8H"), e = touch(d / "456 [SIDE2].H8H");
        CHECK(juki::find_side_partner(c, &side) == e && side == 1);
        const std::string t = touch(d / "789-40-01 Top SMT.h8h"), bo = touch(d / "789-40-01 Bottom SMT.h8h");
        CHECK(juki::find_side_partner(bo, &side) == t && side == 2);
        const std::string lone = touch(d / "single side.h8h");
        CHECK(juki::find_side_partner(lone).empty());
        const std::string stop = touch(d / "Stopwatch Side 1.h8h");   // "top" inside a word is not a side token
        CHECK(juki::find_side_partner(stop).empty());
        CHECK(juki::find_side_partner((d / "123-01 [Side 1].h7h").string()).empty());   // other extension
    }
    if (fs::exists(src)) {   // pair import
        const std::string s1 = touch(d / "JOB [Side 1].h8h", src), s2 = touch(d / "JOB [Side 2].h8h", src);
        Project p; juki::PairResult r; std::string err;
        CHECK(juki::import_program_pair(s1, s2, p, r, err));
        CHECK(r.side1_placements > 0 && r.side1_placements == r.side2_placements);
        const int a = p.point_index(kSmdSide1), b = p.point_index(kSmdSide2);
        CHECK(a >= 0 && b >= 0 && p.model.points[a].link == 1 && p.model.points[b].link == 1);
        CHECK(link_members(p, 1).size() == 2);
        int na = 0, nb = 0;
        for (auto& c : p.comps) if (c.feature == Feature::Component) { na += c.assigned_point == a; nb += c.assigned_point == b; }
        CHECK(na > 0 && na == nb);
        CHECK(p.info.name == "JOB");
        SideBom sb = build_side_bom(p);
        CHECK(sb.basis == "linked layers");
        CHECK(sb.sides[0].layer == kSmdSide1 && sb.sides[1].layer == kSmdSide2);
        CHECK(sb.sides[0].lines.size() == sb.sides[1].lines.size() && !sb.sides[0].lines.empty());
        int placeholder = 0;   // R36: a component named "???" is the placeholder for "no part number"
        for (auto& c : p.comps) if (c.feature == Feature::Component && c.number == "???") ++placeholder;
        CHECK(sb.unknown_refs <= placeholder);   // program component names are part numbers
    } else std::printf("note: %s missing, pair import not tested\n", src.string().c_str());
    fs::remove_all(d);
    std::printf("test_juki_pair: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
