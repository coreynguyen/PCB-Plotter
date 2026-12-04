// ============================================================================
// test_side_bom.cpp — R28: kitting BOM split by side (synthetic data only).
// ============================================================================
#include "../src/core/side_bom.h"
#include "../src/core/sheet.h"
#include "../src/core/sides.h"
#include "../src/io/xlsx.h"
#include <cstdio>

using namespace pcbp;
static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) ++g_pass; else { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static Project make() {
    Project p;
    p.info.name = "TEST-01";
    Package r; r.name = "0603"; r.pads = {Pad{{-0.75, 0}, 0.8, 0.9}, Pad{{0.75, 0}, 0.8, 0.9}};
    p.packages["0603"] = r;
    PartNumber a; a.number = "CAP-100N"; a.description = "100nF 50V"; a.manufacturer = "Maker"; a.manf_pn = "MPN-1"; p.parts[a.number] = a;
    PartNumber b; b.number = "RES-10K"; b.description = "10k"; p.parts[b.number] = b;
    PartNumber u; u.number = "IC-1"; u.description = "Regulator"; p.parts[u.number] = u;
    auto add = [&](const char* ref, double x, Side s, const char* pn) {
        Component c; c.ref = ref; c.pos = {x, 5}; c.package = "0603"; c.number = pn; c.side = s;
        p.add_component(c);
        return &p.comps.back();
    };
    add("C1", 1, Side::Top, "CAP-100N"); add("C10", 2, Side::Top, "CAP-100N"); add("C2", 3, Side::Top, "CAP-100N");
    add("U1", 4, Side::Top, "IC-1");
    add("C3", 5, Side::Bottom, "CAP-100N"); add("R1", 6, Side::Bottom, "RES-10K"); add("R2", 7, Side::Bottom, "RES-10K");
    add("R7", 8, Side::Bottom, "");                                   // not in the BOM
    Component* d = add("C9", 9, Side::Bottom, ""); d->dnp = true; d->bom_state = BomState::Dnp;
    Package th; th.name = "HDR-2"; th.smt = false; th.pads = {Pad{{0, 0}, 1.7, 1.7}, Pad{{2.54, 0}, 1.7, 1.7}};
    p.packages["HDR-2"] = th;
    PartNumber hd; hd.number = "HDR-1X2"; p.parts[hd.number] = hd;
    Component j; j.ref = "J1"; j.pos = {20, 5}; j.package = "HDR-2"; j.number = "HDR-1X2"; j.side = Side::Top; p.add_component(j);
    Component mh; mh.ref = "MT1"; mh.pos = {30, 5}; mh.package = "HDR-2"; mh.side = Side::Top; p.add_component(mh);   // hole, no P/N
    Component f; f.ref = "FID1"; f.feature = Feature::Fiducial; p.add_component(f);
    return p;
}

int main() {
    {   // before layers: physical side, Top = Side 1
        Project p = make();
        for (auto& c : p.comps) c.assigned_point = -1;
        SideBom b = build_side_bom(p);
        CHECK(b.sides.size() == 2);
        CHECK(b.sides[0].physical == Side::Top && b.sides[1].physical == Side::Bottom);
        CHECK(b.sides[0].placements == 5 && b.sides[1].placements == 5);   // J1 (TH) counted; MT1 (hole, no P/N) not
        CHECK(b.sides[0].lines.size() == 3);
        const SideBomLine& cap = b.sides[0].lines[0];
        CHECK(cap.part == "CAP-100N" && cap.refs.size() == 3 && cap.refs[0] == "C1" && cap.refs[1] == "C2" && cap.refs[2] == "C10");
        CHECK(cap.other_side_qty == 1 && cap.manf_pn == "MPN-1");
        CHECK(b.sides[1].lines.back().part == "???" && b.sides[1].lines.back().unknown);   // "???" last
        CHECK(b.unknown_refs == 1);
        CHECK(b.dnp.size() == 1 && b.dnp[0].refs[0] == "C9");
        CHECK(b.both.size() == 1 && b.both[0].part == "CAP-100N" && b.both[0].other_side_qty == 1);
        CHECK(b.basis.find("component side") != std::string::npos);
        bool hdr = false;   // through-hole parts stay on their side's sheet, marked TH; holes without a P/N are skipped
        for (auto& l : b.sides[0].lines) hdr |= l.part == "HDR-1X2" && l.through_hole && l.refs.size() == 1;
        CHECK(hdr && b.mech_skipped == 1);
        CHECK(b.sides[0].placements == 5);
    }
    {   // linked pair: Side 1 = the upper layer, even when it is the bottom of the board
        Project p = make();
        p.assign_by_side();
        int first = -1, second = -1;
        for (size_t i = 0; i < p.model.points.size(); ++i)
            if (p.model.points[i].kind == PointKind::Placement) { if (first < 0) first = (int)i; else if (second < 0) second = (int)i; }
        CHECK(first >= 0 && second >= 0);
        for (auto& c : p.comps)   // put the bottom parts on the upper layer
            if (c.feature == Feature::Component) c.assigned_point = c.side == Side::Bottom ? first : second;
        sync_auto_sides(p);
        SideBom b = build_side_bom(p);
        CHECK(b.sides[0].physical == Side::Bottom && b.sides[0].placements == 5);
        CHECK(b.sides[0].layer == p.model.points[first].name);
        CHECK(b.sides[0].title() == "Side 1 (Bottom)");

        const std::vector<uint8_t> x = side_bom_xlsx(b, "2026-12-04 10:00");
        CHECK(x.size() > 1000);
        sheet::Book back;
        std::string err;
        CHECK(io::xlsx_read(x, back, err));
        CHECK(back.sheet_count() == 4);
        CHECK(back.sheets[0].name == "Side 1 (Bottom)" && back.sheets[1].name == "Side 2 (Top)" &&
              back.sheets[2].name == "Both sides" && back.sheets[3].name == "DNP");
        bool found = false;
        for (int r = 0; r < back.sheets[1].nrows(); ++r)
            if (back.display_text(1, r, 1) == "CAP-100N") found = back.display_text(1, r, 2) == "SMT" && back.display_text(1, r, 8).find("C1") == 0;
        CHECK(found);
        const std::string csv = side_bom_csv(b);
        CHECK(csv.find("Side 2 (Top),CAP-100N") != std::string::npos);
        CHECK(csv.find("DNP,DNP") != std::string::npos);
    }
    std::printf("test_side_bom: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
