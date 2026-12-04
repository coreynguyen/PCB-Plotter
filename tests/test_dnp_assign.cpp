// ============================================================================
// test_dnp_assign.cpp — R27
//  * BOM DNP placements stay on their export layer and are written as part "DNP" (not skipped / left out);
//    a machine-program skip (DNP that keeps its part number) keeps its part and the skip flag.
//  * Project::assign_by_side: CAD import puts Top on the first placement layer, Bottom on the second.
// Synthetic data only.
// ============================================================================
#include "../src/core/machine_job.h"
#include "../src/core/project.h"
#include <cstdio>

using namespace pcbp;
static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) ++g_pass; else { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static Project make() {
    Project p;
    Package r; r.name = "0603"; r.pads = {Pad{{-0.75, 0}, 0.8, 0.9}, Pad{{0.75, 0}, 0.8, 0.9}};
    p.packages["0603"] = r;
    PartNumber a; a.number = "CAP-100N"; a.description = "100nF"; p.parts[a.number] = a;
    auto add = [&](const char* ref, double x, Side s, const char* pn, bool dnp) {
        Component c; c.ref = ref; c.pos = {x, 5}; c.package = "0603"; c.number = pn; c.side = s; c.dnp = dnp;
        if (dnp && !*pn) c.bom_state = BomState::Dnp;
        p.add_component(c);
    };
    add("C1", 1, Side::Top, "CAP-100N", false);
    add("C2", 2, Side::Top, "", true);              // BOM DNP: number cleared
    add("C3", 3, Side::Top, "CAP-100N", true);      // machine skip flag (program import)
    add("C4", 4, Side::Bottom, "CAP-100N", false);
    add("C5", 5, Side::Bottom, "", true);
    Component f; f.ref = "FID1"; f.feature = Feature::Fiducial; f.pos = {0, 0}; p.add_component(f);
    return p;
}

int main() {
    Project p = make();
    int place = 0;
    for (auto& m : p.model.points) place += m.kind == PointKind::Placement;
    CHECK(place >= 2);
    CHECK(p.assign_by_side() == 5);
    int first = -1, second = -1;
    for (size_t i = 0; i < p.model.points.size(); ++i)
        if (p.model.points[i].kind == PointKind::Placement) { if (first < 0) first = (int)i; else if (second < 0) second = (int)i; }
    CHECK(p.find_ref("C1")->assigned_point == first && p.find_ref("C2")->assigned_point == first);
    CHECK(p.find_ref("C4")->assigned_point == second && p.find_ref("C5")->assigned_point == second);
    CHECK(p.find_ref("FID1")->assigned_point < 0);
    CHECK(p.assign_by_side() == 0);                 // already assigned: untouched

    MachineJob j; std::string err;
    CHECK(build_machine_job(p, first, j, err));
    const JobPlacement *c2 = nullptr, *c3 = nullptr;
    for (auto& x : j.placements) { if (x.ref == "C2") c2 = &x; if (x.ref == "C3") c3 = &x; }
    CHECK(c2 && c2->part == "DNP" && !c2->skip);    // in the program, as the placeholder part
    CHECK(c3 && c3->part == "CAP-100N" && c3->skip);
    bool dnp_part = false;
    for (auto& jp : j.parts) dnp_part |= jp.part == "DNP";
    CHECK(dnp_part);
    CHECK(j.placements.size() == 3);

    {   // R28: no blank reference / part name reaches a program
        Project q = make();
        Package big; big.name = "0805"; big.pads = {Pad{{-1, 0}, 1, 1.2}, Pad{{1, 0}, 1, 1.2}};
        q.packages["0805"] = big;
        Component a; a.pos = {7, 5}; a.package = "0603"; a.side = Side::Top; q.add_component(a);           // no ref, no P/N
        Component b; b.ref = "R7"; b.pos = {8, 5}; b.package = "0603"; b.side = Side::Top; q.add_component(b);   // no P/N
        Component d; d.ref = "C45"; d.pos = {9, 5}; d.package = "0805"; d.side = Side::Top; q.add_component(d);  // no P/N, other package
        Component g; g.ref = "no_refdes+1"; g.pos = {11, 5}; g.package = "0603"; g.number = "CAP-100N"; g.side = Side::Top; q.add_component(g);
        Component e; e.ref = "#1"; e.pos = {10, 5}; e.package = "0603"; e.number = "CAP-100N"; e.side = Side::Top; q.add_component(e);
        q.assign_by_side();
        MachineJob k; std::string er;
        CHECK(build_machine_job(q, first, k, er));
        std::string blank_ref;
        const JobPlacement *r7 = nullptr, *c45 = nullptr;
        int blanks = 0;
        for (auto& x : k.placements) {
            blanks += x.ref.empty() || x.part.empty();
            if (x.ref == "R7") r7 = &x;
            if (x.ref == "C45") c45 = &x;
            if (x.ref == "#2") blank_ref = x.part;   // "#1" is taken by a real reference
        }
        CHECK(blanks == 0);
        CHECK(r7 && r7->part == "???" && r7->package == "0603");
        CHECK(c45 && c45->part == "???-2" && c45->package == "0805");
        CHECK(blank_ref == "???");
        bool g3 = false;
        for (auto& x : k.placements) { CHECK(x.ref.rfind("no_refdes", 0) != 0); g3 |= x.ref == "#3" && x.part == "CAP-100N"; }
        CHECK(g3);
        bool p1 = false, p2 = false;
        for (auto& jp : k.parts) { p1 |= jp.part == "???" && jp.package == "0603"; p2 |= jp.part == "???-2" && jp.package == "0805"; }
        CHECK(p1 && p2);
    }

    std::printf("test_dnp_assign: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
