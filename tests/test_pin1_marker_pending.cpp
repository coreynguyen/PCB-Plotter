// ============================================================================
// test_pin1_marker_pending.cpp — R27
//  * automatic polarity dot reads as pin 1: on a SOT-223-like row and a 2x3 crystal the dot used to land
//    between pins 1 and 2 (diagonal toward the centroid); now the lead nearest to the dot is pin 1.
//  * Project::pending_documents (raw M1 BOM dump) are written into the job archive and indexed.
// Synthetic geometry only.
// ============================================================================
#include "../src/core/job_archive.h"
#include "../src/core/package_edit.h"
#include "../src/core/project.h"
#include <cmath>
#include <cstdio>
#include <filesystem>

using namespace pcbp;
namespace jz = pcbp::io::jobzip;
static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) ++g_pass; else { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static double edge(const Pad& q, Vec2 v) {
    const double dx = std::max(0.0, std::fabs(v.x - q.pos.x) - q.w / 2), dy = std::max(0.0, std::fabs(v.y - q.pos.y) - q.h / 2);
    return std::hypot(dx, dy);
}
static int nearest(const Package& p, Vec2 v) {
    int b = -1; double bd = 1e9;
    for (size_t i = 0; i < p.pads.size(); ++i) if (edge(p.pads[i], v) < bd - 1e-9) { bd = edge(p.pads[i], v); b = (int)i; }
    return b;
}
static Pad pad(double x, double y, double w, double h, int pin) { Pad d; d.pos = {x, y}; d.w = w; d.h = h; d.pin = pin; return d; }

int main() {
    {   // SOT-223-5 style: 4 leads in a row, tab opposite
        Package p; p.name = "sot";
        for (int i = 0; i < 4; ++i) p.pads.push_back(pad(-2.25 + 1.5 * i, -3.15, 1.2, 1.7, i + 1));
        p.pads.push_back(pad(0, 3.15, 3.5, 1.7, 5));
        const MarkerGeom g = marker_geom(p);
        CHECK(g.valid);
        CHECK(nearest(p, g.at) == 0);
        CHECK(std::fabs(g.at.x - p.pads[0].pos.x) < 1e-6);   // straight inboard of pin 1, not diagonal
        CHECK(g.at.y > p.pads[0].pos.y);
    }
    {   // 2x3 crystal, near-square leads
        Package p; p.name = "xtal";
        const double xs[3] = {-1.05, 0, 1.05};
        for (int i = 0; i < 3; ++i) p.pads.push_back(pad(xs[i], -0.8, i == 1 ? 0.6 : 1.0, 0.85, i + 1));
        for (int i = 0; i < 3; ++i) p.pads.push_back(pad(xs[2 - i], 0.8, i == 1 ? 0.6 : 1.0, 0.85, i + 4));
        const MarkerGeom g = marker_geom(p);
        CHECK(nearest(p, g.at) == 0);
        CHECK(std::fabs(g.at.x - p.pads[0].pos.x) < 1e-6);
    }
    {   // SOT-353 / SC-70-5: 3 + 2 leads, small body; the clamp used to turn the offset diagonal toward pin 2
        Package p; p.name = "sot353";
        for (int i = 0; i < 3; ++i) p.pads.push_back(pad(-0.95, 0.65 - 0.65 * i, 1.2, 0.4, i + 1));
        p.pads.push_back(pad(0.95, -0.65, 1.2, 0.4, 4));
        p.pads.push_back(pad(0.95, 0.65, 1.2, 0.4, 5));
        const MarkerGeom g = marker_geom(p);
        CHECK(nearest(p, g.at) == 0);
        CHECK(std::fabs(g.at.y - p.pads[0].pos.y) < 1e-6 && g.at.x > p.pads[0].pos.x);
    }
    {   // QFP-like corner pin 1 keeps the along-the-lead rule
        Package p; p.name = "qfp";
        for (int i = 0; i < 8; ++i) p.pads.push_back(pad(-3.4, 1.75 - 0.5 * i, 0.7, 0.25, i + 1));
        for (int i = 0; i < 8; ++i) p.pads.push_back(pad(-1.75 + 0.5 * i, -3.4, 0.25, 0.7, i + 9));
        for (int i = 0; i < 8; ++i) p.pads.push_back(pad(3.4, -1.75 + 0.5 * i, 0.7, 0.25, i + 17));
        for (int i = 0; i < 8; ++i) p.pads.push_back(pad(1.75 - 0.5 * i, 3.4, 0.25, 0.7, i + 25));
        const MarkerGeom g = marker_geom(p);
        CHECK(nearest(p, g.at) == 0);
        CHECK(std::fabs(g.at.y - p.pads[0].pos.y) < 1e-6 && g.at.x > p.pads[0].pos.x);
    }
    {   // pending documents -> archive + index
        namespace fs = std::filesystem;
        const fs::path d = fs::temp_directory_path() / "pcbp_test_pending_docs";
        fs::remove_all(d); fs::create_directories(d);
        const std::string pcbp = (d / "job.pcbp").string();
        Project p; p.info.name = "JOB1";
        std::string err; int n = -1;
        CHECK(jz::flush_pending_documents(p, "", err, &n) && n == 0);   // nothing queued: no-op even without a path
        Project::PendingDocument pd;
        pd.path = "BOM/M1 job 1.xlsx"; pd.data = {'P', 'K', 3, 4}; pd.tags = {"M1"}; pd.note = "raw fetch";
        p.pending_documents.push_back(pd);
        CHECK(!jz::flush_pending_documents(p, "", err, &n));            // no project file yet: stays queued
        CHECK(p.pending_documents.size() == 1);
        const std::string zp = jz::project_archive_path(p, pcbp);
        CHECK(zp.find("JOB1.zip") != std::string::npos);
        CHECK(jz::flush_pending_documents(p, zp, err, &n) && n == 1);
        CHECK(p.pending_documents.empty());
        CHECK(fs::exists(zp));
        const DocumentRef* r = nullptr;
        for (auto& x : p.documents) if (x.path == "BOM/M1 job 1.xlsx") r = &x;
        CHECK(r && r->size == 4 && r->note == "raw fetch" && r->tags.size() == 1 && r->tags[0] == "M1");
        jz::Zip z;
        std::vector<uint8_t> back;
        CHECK(z.open_file(zp, err) && z.read("BOM/M1 job 1.xlsx", back, err) && back == pd.data);
        p.documents_archive = "sub/other.zip";
        CHECK(jz::project_archive_path(p, pcbp).find("other.zip") != std::string::npos);
        fs::remove_all(d);
    }
    std::printf("test_pin1_marker_pending: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
