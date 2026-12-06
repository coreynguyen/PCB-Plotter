// ============================================================================
// test_placement_verify.cpp — Verify Placements against Gerber pads
// (majority-vote alignment, locate, alternate footprints, unclaimed pads,
// snapping, double-fitted check). Synthetic data only.
// ============================================================================
#include "../src/core/placement_verify.h"
#include "../src/core/placement_check.h"
#include "../src/io/digitize.h"
#include "../src/io/gerber.h"
#include <cmath>
#include <cstdio>

using namespace pcbp;
static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) ++g_pass; else { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static Package chip() { Package p; p.name = "0603"; p.pads = {Pad{{-0.8, 0}, 0.8, 0.9}, Pad{{0.8, 0}, 0.8, 0.9}}; return p; }
static Package sot23() { Package p; p.name = "SOT23"; p.pads = {Pad{{-0.95, -1.0}, 0.6, 0.8}, Pad{{0.95, -1.0}, 0.6, 0.8}, Pad{{0, 1.0}, 0.6, 0.8}}; return p; }
static Package dpak() { Package p; p.name = "DPAK"; p.pads = {Pad{{-2.28, -2.6}, 1.0, 1.6}, Pad{{2.28, -2.6}, 1.0, 1.6}, Pad{{0, 1.6}, 5.8, 6.0}}; return p; }

// board pads of package pk placed at (pos, rot) in world, through xform W (plot->world)
static void place(std::vector<Pad>& out, const Package& pk, Vec2 pos, double rot, const Xform& W = {}) {
    const Xform X = W * Xform::translate(pos.x, pos.y) * Xform::rotation(rot);
    const Vec2 ex = X.apply({1, 0}) - X.apply({0, 0});
    const double a = std::atan2(ex.y, ex.x) * 180.0 / 3.14159265358979323846;
    for (auto d : pk.pads) {
        Pad b = d;
        b.pos = X.apply(d.pos);
        const double r = std::fmod(std::fabs(a) + 1e-9, 180.0);
        if (std::fabs(r - 90) < 1e-6) std::swap(b.w, b.h);   // board pads carry board-axis sizes
        b.rot = 0;
        out.push_back(b);
    }
}

struct Board {
    Project p;
    std::vector<Pad> pads;
};

static Board make(const Xform& W) {
    Board b;
    b.p.packages["0603"] = chip();
    b.p.packages["SOT23"] = sot23();
    b.p.packages["DPAK"] = dpak();
    auto add = [&](const char* ref, const char* pkg, Vec2 cad, double rot, Vec2 real, double real_rot, const char* pn = "") {
        Component c; c.ref = ref; c.package = pkg; c.pos = cad; c.rot = rot; c.number = pn;
        b.p.add_component(c);
        if (real.x > -999) place(b.pads, b.p.packages[pkg], real, real_rot, W);
    };
    // a grid of chips that agree (the majority)
    int k = 0;
    for (int i = 0; i < 6; ++i)
        for (int j = 0; j < 4; ++j) {
            char r[8]; std::snprintf(r, sizeof r, "R%d", ++k);
            const Vec2 at{5.0 + i * 6, 5.0 + j * 5};
            add(r, "0603", at, (i + j) % 2 ? 90 : 0, at, (i + j) % 2 ? 90 : 0);
        }
    add("C1", "0603", {50, 5}, 0, {50.4, 5.1}, 0);               // shifted 0.41 mm
    add("Q1", "SOT23", {50, 15}, 0, {50, 15}, 90);               // rotated 90
    add("Q2", "SOT23", {50, 25}, 0, {-1000, 0}, 0);              // no pads anywhere near -> not found
    add("U9", "UNKNOWN", {60, 5}, 0, {-1000, 0}, 0);             // no package -> no package
    // alternate footprints: SOT-23 and DPAK on one land, both fitted
    add("Q5", "SOT23", {60, 20}, 0, {60, 20}, 0, "PN-SOT");
    add("Q6", "DPAK", {60, 20.5}, 0, {60, 20.5}, 0, "PN-DPAK");
    // artwork with no placement (added in this revision)
    place(b.pads, chip(), {42, 28}, 0, W);
    return b;
}

static void test_verify_aligned() {
    Board b = make({});
    const VerifyReport r = verify_placements(b.p, b.pads, {}, Xform{});
    auto res = [&](const char* ref) -> const VerifyResult* {
        for (auto& x : r.results) if (b.p.comps[x.comp].ref == ref) return &x;
        return nullptr;
    };
    CHECK(res("R1") && res("R1")->status == VerifyStatus::OK);
    CHECK(res("R6") && res("R6")->status == VerifyStatus::OK && res("R6")->drot == 0);   // rot 90 chip, symmetric
    const VerifyResult* c1 = res("C1");
    CHECK(c1 && c1->status == VerifyStatus::Shifted);
    CHECK(c1 && std::fabs(c1->offset.x - 0.4) < 1e-6 && std::fabs(c1->offset.y - 0.1) < 1e-6);
    const VerifyResult* q1 = res("Q1");
    CHECK(q1 && q1->status == VerifyStatus::Rotated && q1->drot == 90 && q1->dist() < 1e-6);
    CHECK(res("Q2") && res("Q2")->status == VerifyStatus::NotFound);
    CHECK(res("U9") && res("U9")->status == VerifyStatus::NoPackage);
    CHECK(res("Q5") && res("Q5")->status == VerifyStatus::OK && res("Q5")->alt_group >= 0);
    CHECK(res("Q6") && res("Q6")->status == VerifyStatus::OK && res("Q6")->alt_group == res("Q5")->alt_group);
    CHECK(r.alt_groups.size() == 1 && r.alt_groups[0].double_fitted());
    CHECK(r.unclaimed.size() == 1 && r.unclaimed[0].pads.size() == 2);
    CHECK(r.unclaimed.size() == 1 && dist(r.unclaimed[0].centre, {42, 28}) < 0.6 && r.unclaimed[0].near_ref == "Q2");
    CHECK(r.n[0] == 26 && r.n[1] == 1 && r.n[2] == 1 && r.n[4] == 1 && r.n[5] == 1);
    CHECK(r.verifiable == 29);

    // snapping moves C1 onto its pads and turns Q1; cad_pos keeps the source
    Project p = b.p;
    for (auto& x : r.results) if (x.status == VerifyStatus::Shifted || x.status == VerifyStatus::Rotated) CHECK(snap_to_gerber(p, x, Xform{}));
    for (auto& c : p.comps) {
        if (c.ref == "C1") { CHECK(dist(c.pos, {50.4, 5.1}) < 1e-6); CHECK(dist(c.cad_pos, {50, 5}) < 1e-6); }
        if (c.ref == "Q1") CHECK(std::fabs(c.rot - 90) < 1e-6);
    }
    const VerifyReport r2 = verify_placements(p, b.pads, {}, Xform{});
    CHECK(r2.n[0] == 28);

    // Validation: double-fitted alternate footprints
    int dbl = 0;
    for (auto& i : check_placements(b.p)) if (i.code == CheckCode::DoubleFitted) { ++dbl; CHECK(i.comps.size() == 2); }
    CHECK(dbl == 1);
    for (auto& c : b.p.comps) if (c.ref == "Q6") c.dnp = true;
    dbl = 0;
    for (auto& i : check_placements(b.p)) if (i.code == CheckCode::DoubleFitted) ++dbl;
    CHECK(dbl == 0);

    const std::string csv = verify_report_csv(b.p, r, "test");
    CHECK(csv.find("C1,1,0603,Shifted,0.4000,0.1000") != std::string::npos);
    CHECK(csv.find("Pad groups with no placement") != std::string::npos);
    CHECK(csv.find("Q5 Q6") != std::string::npos);
}

static void test_vote() {
    // Gerbers 100 mm away and turned 90 degrees; C1 / Q1 moved parts must not bias the result
    const Xform W = Xform::translate(100, 100) * Xform::rotation(90);
    Board b = make(W);
    const VoteAlignment v = vote_alignment(b.p, b.pads);
    CHECK(v.ok);
    CHECK(v.rot == 90 && !v.mirror);
    CHECK(std::fabs(v.offset.x - 100) < 1e-6 && std::fabs(v.offset.y - 100) < 1e-6);
    CHECK(v.votes >= 24);   // the chips (SOT / DPAK centroids are not on a pad or pad midpoint)
    if (v.votes < 24) std::printf("votes %d of %d\n", v.votes, v.voters);
    const VerifyReport r = verify_placements(b.p, b.pads, {}, v.T);
    CHECK(r.n[0] == 26 && r.n[1] == 1 && r.n[2] == 1);
    // snapping through a rotated T lands C1 at its real plot position
    Project p = b.p;
    for (auto& x : r.results) if (p.comps[x.comp].ref == "C1") CHECK(snap_to_gerber(p, x, v.T));
    for (auto& c : p.comps) if (c.ref == "C1") CHECK(dist(c.pos, {50.4, 5.1}) < 1e-6);
}

static void test_sides() {
    // a bottom chip under a top chip: each side is searched in its own pad list
    Project p;
    p.packages["0603"] = chip();
    Component a; a.ref = "RT"; a.package = "0603"; a.pos = {10, 10}; p.add_component(a);
    Component b; b.ref = "RB"; b.package = "0603"; b.pos = {10, 10}; b.side = Side::Bottom; p.add_component(b);
    std::vector<Pad> top, bot;
    place(top, chip(), {10, 10}, 0);
    place(bot, chip(), {10.3, 10}, 0);
    const VerifyReport r = verify_placements(p, top, bot, Xform{});
    CHECK(r.results.size() == 2);
    for (auto& x : r.results) {
        if (p.comps[x.comp].ref == "RT") CHECK(x.status == VerifyStatus::OK && !x.bottom);
        if (p.comps[x.comp].ref == "RB") CHECK(x.status == VerifyStatus::Shifted && x.bottom && std::fabs(x.offset.x - 0.3) < 1e-6);
    }
    CHECK(r.alt_groups.empty());   // different sides never share a land
}

static void test_stroke_pads() {
    // a fine-pitch pad drawn with a 0.3 mm pen (1.5 mm long): a trace on copper, a pad on paste / mask
    const char* g = "%FSLAX46Y46*%\n%MOMM*%\n%ADD10C,0.300000*%\nD10*\nX0Y0D02*\nX0Y1200000D01*\nX500000Y0D02*\nX500000Y1200000D01*\nM02*\n";
    gerber::Layer L;
    gerber::ParseOptions po;
    std::string err;
    CHECK(gerber::parse(g, po, L, err));
    digitize::DigitizeOptions o;
    CHECK(digitize::extract_pads(L, o).pads.empty());
    o.pad_layer = true;
    const digitize::PadSet ps = digitize::extract_pads(L, o);
    CHECK(ps.pads.size() == 2);
    if (ps.pads.size() == 2) { CHECK(std::fabs(ps.pads[0].h - 1.5) < 1e-6 || std::fabs(ps.pads[0].w - 1.5) < 1e-6); }
}

int main() {
    test_stroke_pads();
    test_sides();
    test_verify_aligned();
    test_vote();
    std::printf("test_placement_verify: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
