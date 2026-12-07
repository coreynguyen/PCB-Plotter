// ============================================================================
// test_labeled_xy.cpp — labelled XY placement lists (Quad ".100" layout) and
// packages built from Gerber pads at every centroid (synthetic data only).
// ============================================================================
#include "../src/io/text_table.h"
#include "../src/io/centroid_import.h"
#include "../src/io/pnp_import.h"
#include "../src/core/package_resolve.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace pcbp;
static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) ++g_pass; else { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// REF field 5 characters wide, then "X", x, "Y", y, rotation, name ("Missing" = none)
static const char* kQuad =
    "R1   X  1000 Y  2000  90 Missing \r\n"
    "C12  X   250 Y   125 180 Missing \r\n"
    "X2   X  1234 Y   567   0 Missing \r\n"
    "ALTU1X  2400 Y  1800   0 Missing \r\n"
    "Q7   X    60 Y   900 270 SOT23\r\n"
    "\r\n";

static void test_normalize() {
    std::string out;
    int rows = 0;
    CHECK(io::normalize_labeled_xy(kQuad, out, &rows));
    CHECK(rows == 5);
    CHECK(out.rfind("Reference,X,Y,Rotation,Part Number\n", 0) == 0);
    CHECK(out.find("\nALTU1,2400,1800,0,\n") != std::string::npos);
    CHECK(out.find("\nX2,1234,567,0,\n") != std::string::npos);
    CHECK(out.find("\nQ7,60,900,270,SOT23\n") != std::string::npos);
    // ordinary tables are left alone
    CHECK(!io::normalize_labeled_xy("Ref,X,Y,Rot\nR1,1,2,0\nR2,3,4,90\n", out));
    CHECK(!io::normalize_labeled_xy("R1 X 10 Y 20 0\n", out));   // one row is not a list
}

static void test_import() {
    io::CentroidOptions co;
    io::CentroidReport cr;
    std::string err;
    CHECK(io::parse_centroid_text(kQuad, co, cr, err));
    CHECK(cr.rows_parsed.size() == 5);
    CHECK(cr.units == io::LenUnit::Mil);
    CHECK(cr.map.package < 0);
    bool alt = false;
    for (auto& r : cr.rows_parsed) {
        CHECK(r.package.empty());
        if (r.ref == "ALTU1") { alt = true; CHECK(std::fabs(r.pos.x - 2400 * 0.0254) < 1e-6); CHECK(std::fabs(r.pos.y - 1800 * 0.0254) < 1e-6); }
        if (r.ref == "R1") { CHECK(r.rot == 90); CHECK(r.part.empty()); }
        if (r.ref == "Q7") CHECK(r.part == "SOT23");
    }
    CHECK(alt);
    io::PnpOptions po;
    io::PnpPreview pp;
    CHECK(io::pnp_preview(kQuad, po, pp, err));
    CHECK(pp.rows.size() == 5);
    CHECK(pp.units == io::LenUnit::Mil);
    bool r1 = false;
    for (auto& r : pp.rows) if (r.ref == "R1") { r1 = true; CHECK(std::fabs(r.pos.x - 25.4) < 1e-6); CHECK(std::fabs(r.pos.y - 50.8) < 1e-6); CHECK(r.rot == 90); }
    CHECK(r1);
}

// board pads of a horizontal 2-pad chip at c (rotation 0) or vertical (90)
static void chip(std::vector<Pad>& v, Vec2 c, bool vert, double pitch = 1.5, double w = 0.8, double h = 0.9) {
    for (int s : {-1, 1}) {
        Pad d; d.shape = PadShape::Rect;
        d.pos = vert ? Vec2{c.x, c.y + s * pitch / 2} : Vec2{c.x + s * pitch / 2, c.y};
        d.w = vert ? h : w; d.h = vert ? w : h;
        v.push_back(d);
    }
}

static void test_build() {
    Project p;
    std::vector<Pad> top;
    auto add = [&](const char* ref, Vec2 pos, double rot, const char* pkg = "") {
        Component c; c.ref = ref; c.pos = pos; c.rot = rot; c.package = pkg; p.add_component(c);
    };
    // three equal chips (two orientations) -> one package
    add("R1", {10, 10}, 0);   chip(top, {10, 10}, false);
    add("R2", {20, 10}, 90);  chip(top, {20, 10}, true);
    add("R3", {30, 10}, 180); chip(top, {30.02, 10}, false);   // centroid rounded by 0.02 mm in the file
    // a different chip
    add("C1", {10, 20}, 0);   chip(top, {10, 20}, false, 2.0, 1.0, 1.2);
    // an unresolved name shared by different patterns ("Y" for everything) -> GBR names
    add("D1", {20, 20}, 0, "Y"); chip(top, {20, 20}, false, 3.0, 1.2, 1.5);
    add("D2", {30, 20}, 0, "Y"); chip(top, {30, 20}, false, 4.0, 1.4, 1.8);
    // no pads on the layer (through-hole part on the paste layer)
    add("J1", {60, 60}, 0);
    // an already resolved package is left alone, its pads are still claimed by it
    Package q; q.name = "SOT23"; q.pads = {Pad{{-0.95, -1}, 0.6, 0.7}, Pad{{0.95, -1}, 0.6, 0.7}, Pad{{0, 1}, 0.6, 0.7}};
    p.packages["SOT23"] = q;
    add("Q1", {12, 13}, 0, "SOT23");
    for (auto& d : q.pads) { Pad b = d; b.pos = b.pos + Vec2{12, 13}; top.push_back(b); }

    CHECK(centroid_pad_targets(p) == 7);
    const CentroidPadReport r = build_packages_at_centroids(p, top, {});
    CHECK(r.targets == 7);
    CHECK(r.built == 6);
    CHECK(r.no_pads.size() == 1 && r.no_pads[0] == "J1");
    CHECK(r.off_centre.empty());
    auto pk = [&](const char* ref) { for (auto& c : p.comps) if (c.ref == ref) return c.package; return std::string("?"); };
    CHECK(!pk("R1").empty() && pk("R1") == pk("R2") && pk("R1") == pk("R3"));
    CHECK(pk("C1") != pk("R1") && pk("C1").rfind("GBR_2P_", 0) == 0);
    CHECK(pk("D1") != "Y" && pk("D2") != "Y" && pk("D1") != pk("D2"));
    CHECK(pk("J1") == "GBR_J1");                       // own placeholder: the wizard lists it
    CHECK(pk("Q1") == "SOT23" && p.packages["SOT23"].pads.size() == 3);
    CHECK(p.packages.count("Y") == 0);                 // unused placeholder dropped
    const Package& rp = p.packages[pk("R1")];
    CHECK(rp.pads.size() == 2);
    // package is relative to R1's centroid and rotation 0: pads on the X axis at -/+0.75
    bool left = false, right = false;
    for (auto& d : rp.pads) { if (std::fabs(d.pos.x + 0.75) < 1e-6 && std::fabs(d.pos.y) < 1e-6) left = true; if (std::fabs(d.pos.x - 0.75) < 1e-6) right = true; }
    CHECK(left && right);
    CHECK(placement_package_resolved(p, p.comps[1]));   // R2 (rotated 90) resolved through the shared package
    CHECK(centroid_pad_targets(p) == 1);                // only J1 left
}

static void test_teach_r31() {
    // two equal chips whose centroids sit 0.04 mm differently on their pads -> one shape (origin ignored)
    Project p;
    std::vector<Pad> top;
    auto add = [&](const char* ref, Vec2 pos, double rot, const char* pkg = "") {
        Component c; c.ref = ref; c.pos = pos; c.rot = rot; c.package = pkg; p.add_component(c);
    };
    add("C15", {10, 10}, 90); chip(top, {10, 10}, true);
    add("C16", {20, 10}, 0);  chip(top, {20.04, 10}, false);
    // alternate footprints on one spot: not split automatically
    add("B1", {40, 40}, 0);   chip(top, {40, 40}, false, 3.0, 1.5, 1.5);
    add("J11", {40.2, 40}, 0);
    const CentroidPadReport r = build_packages_at_centroids(p, top, {});
    auto pk = [&](const char* ref) { for (auto& c : p.comps) if (c.ref == ref) return c.package; return std::string("?"); };
    CHECK(!pk("C15").empty() && pk("C15") == pk("C16"));
    CHECK(p.packages[pk("C15")].resolved_by == "gerber-auto");
    CHECK(p.packages[pk("C15")].auto_conf > 0 && !p.packages[pk("C15")].reviewed);
    CHECK(pk("B1") == "GBR_B1" && pk("J11") == "GBR_J11");
    CHECK(std::find(r.off_centre.begin(), r.off_centre.end(), "B1") != r.off_centre.end());
    // teach items: to do first, then auto, ready last
    const auto items = teach_items(p);
    CHECK(items.size() == 3);
    CHECK(items.size() == 3 && items[0].st == TeachState::ToDo && items[2].st == TeachState::Auto);
    CHECK(teach_open(items[2].st));
    p.packages[pk("C15")].reviewed = true;
    p.pkg_wizard.done.push_back(pk("C15"));
    for (auto& it : teach_items(p)) if (it.pkg == pk("C15")) CHECK(it.st == TeachState::Taught);
    // metrics
    const ShapeMetrics m = shape_metrics(p, pk("C15"));
    CHECK(m.pads == 2 && m.uses == 2 && std::fabs(m.pitch - 1.5) < 1e-6);
    CHECK(m.refs.size() == 2);
    // name by reference
    Project q;
    Component c; c.ref = "U1"; q.add_component(c);
    CHECK(unnamed_placements(q) == 1);
    CHECK(name_by_reference(q) == 1 && q.comps[0].package == "GBR_U1" && unnamed_placements(q) == 0);
}

static void test_teach_r32() {
    // centroid-only placements: suggestions are not committed; teaching one matches the identical ones
    Project p;
    std::vector<Pad> top;
    auto add = [&](const char* ref, Vec2 pos, double rot) { Component c; c.ref = ref; c.pos = pos; c.rot = rot; p.add_component(c); };
    add("R1", {10, 10}, 0);  chip(top, {10, 10}, false);
    add("R2", {20, 10}, 90); chip(top, {20, 10}, true);
    add("R3", {30, 10}, 0);  chip(top, {30, 10}, false);
    add("C1", {10, 20}, 0);  chip(top, {10, 20}, false, 2.0, 1.0, 1.2);
    add("J1", {40, 40}, 0);   // no pads
    const auto sg = suggest_pad_groups(p, top, {});
    CHECK(sg.size() == 4 && sg.count(0) && sg.at(0).size() == 2);
    for (auto& c : p.comps) CHECK(c.package.empty());          // nothing committed
    TeachCounts tc = teach_counts(p);
    CHECK(tc.total == 5 && tc.resolved == 0 && tc.remaining == 5 && tc.confirmed_shapes == 0);
    bool reused = true;
    const std::string n = teach_confirm(p, 0, sg.at(0), 0, &reused);
    CHECK(!reused && n.rfind("SMD_2P_", 0) == 0);
    CHECK(placement_teach_state(p, p.comps[0]) == PlaceState::Confirmed);
    const int m = teach_match(p, n, top, {});
    CHECK(m == 2);                                              // R2 (turned 90) and R3, not C1
    CHECK(p.comps[1].package == n && p.comps[2].package == n && p.comps[3].package.empty());
    CHECK(placement_teach_state(p, p.comps[1]) == PlaceState::Matched);
    tc = teach_counts(p);
    CHECK(tc.resolved == 3 && tc.remaining == 2 && tc.confirmed_shapes == 1);
    // C1 taught -> its own shape; a second identical C taught by hand reuses it
    const std::string n2 = teach_confirm(p, 3, sg.at(3), 0, &reused);
    CHECK(n2 != n && !reused);
    add("C2", {50, 20}, 0); chip(top, {50.03, 20}, false, 2.0, 1.0, 1.2);
    std::vector<Pad> c2;
    chip(c2, {50.03, 20}, false, 2.0, 1.0, 1.2);
    CHECK(teach_confirm(p, 5, c2, 0, &reused) == n2 && reused);
    // through-hole mounting kept on the shape
    std::vector<Pad> j1{Pad{{39, 40}, 1.6, 1.6}, Pad{{41, 40}, 1.6, 1.6}};
    const std::string n3 = teach_confirm(p, 4, j1, 1);
    CHECK(n3.rfind("TH_", 0) == 0 && !p.packages[n3].smt);
    CHECK(teach_counts(p).remaining == 0);
}

static void test_shapes_r33() {
    Project p;
    Package v; v.name = "V2"; v.pads = {Pad{{0, -0.8}, 0.9, 0.8}, Pad{{0, 0.8}, 0.9, 0.8}};   // vertical diode land
    p.packages["V2"] = v;
    auto add = [&](const char* ref, const char* pn, double rot) { Component c; c.ref = ref; c.package = "V2"; c.number = pn; c.rot = rot; c.pos = {10, 10}; p.add_component(c); };
    add("D1", "LED-RED", 0); add("D2", "LED-RED", 90); add("D3", "LED-GRN", 0);
    // board pad positions before
    std::vector<Vec2> before;
    for (auto& c : p.comps) for (auto& d : p.packages["V2"].pads) before.push_back(p.comp_xform(c).apply(d.pos));
    CHECK(normalize_shape_orientation(p, "V2"));
    const ShapeMetrics m = shape_metrics(p, "V2");
    CHECK(m.w > m.h);
    size_t k = 0;
    bool same = true;
    for (auto& c : p.comps) for (auto& d : p.packages["V2"].pads) {
        bool hit = false;
        for (auto& b : before) if (dist(b, p.comp_xform(c).apply(d.pos)) < 1e-6) hit = true;
        same = same && hit; ++k;
    }
    CHECK(same);                                  // board unchanged
    CHECK(!normalize_shape_orientation(p, "V2"));   // already horizontal
    // split by part number: diodes with two part numbers
    CHECK(split_candidates(p).size() == 1);
    CHECK(split_shape_by_part(p, "V2") == 1);
    CHECK(p.comps[2].package == "V2_LED-GRN" && p.comps[0].package == "V2" && p.packages.count("V2_LED-GRN"));
    CHECK(split_candidates(p).empty());
    // manual split
    const std::string nn = split_shape(p, "V2", {"D2"});
    CHECK(nn == "V2_2" && p.comps[1].package == "V2_2");
}

int main() {
    test_shapes_r33();
    test_teach_r32();
    test_teach_r31();
    test_normalize();
    test_import();
    test_build();
    std::printf("test_labeled_xy: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
