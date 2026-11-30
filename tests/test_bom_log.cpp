// ============================================================================
// test_bom_log.cpp — R26: findings of the last BOM import are kept with the project (Project::bom_log),
// survive save/load, come back in Checks (CheckCode::BomImport) and in export Validation as Warnings
// (never Errors: export is never blocked by them). Synthetic data only.
// ============================================================================
#include "../src/core/export_preflight.h"
#include "../src/core/json.h"
#include "../src/core/machine_job.h"
#include "../src/core/placement_check.h"
#include "../src/core/project.h"
#include "../src/core/project_io.h"
#include "../src/io/bom_review.h"
#include <cstdio>
#include <string>

using namespace pcbp;
static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) ++g_pass; else { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static io::BomReview sample_review() {
    io::BomReview r;
    r.source = "sample.csv"; r.job = "J1"; r.date = "2026-01-01 00:00";
    r.bom_lines = 3; r.bom_refs = 5; r.matched = 4;
    io::ReviewGroup q; q.cat = io::ReviewCat::QtyMismatch;
    q.items.push_back({"", 7, "Qty 3 but 2 references (R1,R2)"});
    io::ReviewGroup nb; nb.cat = io::ReviewCat::NotOnBoard;
    nb.items.push_back({"R9", 8, "R9 not on the board"});
    io::ReviewGroup pc; pc.cat = io::ReviewCat::PnConflict;
    pc.items.push_back({"R1", 9, "R1 on lines 7 and 9 with different parts"});
    io::ReviewGroup un; un.cat = io::ReviewCat::Unmatched;
    un.items.push_back({"C1", 0, "C1 not in the BOM"});
    io::ReviewGroup dn; dn.cat = io::ReviewCat::Dnp;
    dn.items.push_back({"R2", 7, "R2 DNP"});
    r.groups = {pc, q, nb, un, dn};
    return r;
}

int main() {
    Project p;
    for (const char* ref : {"R1", "R2", "C1"}) {
        Component c; c.ref = ref; c.pos = {1, 1}; c.package = "0603"; c.number = "PN1"; c.assigned_point = 0;
        p.add_component(c);
    }
    CHECK(p.bom_log.empty());

    // ---- log from the review
    p.bom_log = io::bom_import_log(sample_review(), "REPORT TEXT", "2026-02-02 10:00");
    CHECK(p.bom_log.source == "sample.csv" && p.bom_log.job == "J1" && p.bom_log.imported_at == "2026-02-02 10:00");
    CHECK(p.bom_log.findings.size() == 5);
    CHECK(p.bom_log.findings[0].cat == "pn_conflict" && p.bom_log.findings[0].sev == 2 && p.bom_log.findings[0].ref == "R1");
    CHECK(p.bom_log.findings[1].cat == "qty_mismatch" && p.bom_log.findings[1].sev == 1 && p.bom_log.findings[1].line == 7);
    CHECK(p.bom_log.report == "REPORT TEXT");

    // ---- save / load round trip
    {
        json::Value v = project_to_json(p);
        Project q; std::string err;
        CHECK(project_from_json(v, q, err));
        CHECK(q.bom_log.findings.size() == p.bom_log.findings.size());
        bool same = true;
        for (size_t i = 0; i < q.bom_log.findings.size() && i < p.bom_log.findings.size(); ++i) {
            auto& a = p.bom_log.findings[i]; auto& b = q.bom_log.findings[i];
            same &= a.cat == b.cat && a.title == b.title && a.sev == b.sev && a.ref == b.ref && a.line == b.line && a.text == b.text;
        }
        CHECK(same);
        CHECK(q.bom_log.report == "REPORT TEXT" && q.bom_log.job == "J1" && q.bom_log.bom_refs == 5 && q.bom_log.matched == 4);
        Project e; json::Value ve = project_to_json(e);
        CHECK(!ve.has("bom_log"));      // nothing written when no import was recorded
    }

    // ---- Checks: qty mismatch / not-on-board / conflict come back; unmatched + DNP are not repeated
    {
        auto is = check_placements(p);
        int n = 0; bool qty = false, conflict_linked = false, err = false;
        for (auto& i : is) {
            if (i.code != CheckCode::BomImport) continue;
            ++n;
            err |= i.severity == Severity::Error;
            qty |= i.message.find("line 7") != std::string::npos && i.message.find("Qty 3") != std::string::npos;
            if (i.message.find("different parts") != std::string::npos) conflict_linked = i.comps.size() == 1 && p.comps[i.comps[0]].ref == "R1";
        }
        CHECK(n == 3);
        CHECK(qty);
        CHECK(conflict_linked);
        CHECK(!err);
    }

    // ---- export Validation: one Warning per category, no Error added, mentions the report
    {
        std::vector<ExportIssue> v;
        bom_log_issues(p, v);
        CHECK(v.size() == 3);
        bool all_warn = true, qty = false;
        for (auto& i : v) {
            all_warn &= i.sev == ExportIssue::Warning;
            qty |= i.msg.find("Quantity differs") != std::string::npos && i.msg.find("Last Import Report") != std::string::npos;
        }
        CHECK(all_warn);
        CHECK(qty);
        auto pf = export_preflight_point(p, 0);
        int bw = 0;
        for (auto& i : pf) if (i.msg.rfind("BOM import", 0) == 0) { ++bw; CHECK(i.sev == ExportIssue::Warning); }
        CHECK(bw == 3);
        Project clean = p; clean.bom_log = {};
        auto pf2 = export_preflight_point(clean, 0);
        CHECK(count_issues(pf).errors == count_issues(pf2).errors);
    }

    std::printf("test_bom_log: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
