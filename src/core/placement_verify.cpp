// ============================================================================
// placement_verify.cpp — Verify Placements against the Gerber pads.
// ============================================================================
#include "placement_verify.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <tuple>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace pcbp {

namespace {

// uniform grid over pad centres
struct PadGrid {
    double cell = 1.0;
    std::unordered_map<long long, std::vector<int>> m;
    const std::vector<Pad>* pads = nullptr;
    static long long key(long long ix, long long iy) { return (ix << 32) ^ (iy & 0xffffffffLL); }
    void build(const std::vector<Pad>& v, double c) {
        pads = &v; cell = c; m.clear();
        for (size_t i = 0; i < v.size(); ++i)
            m[key((long long)std::floor(v[i].pos.x / cell), (long long)std::floor(v[i].pos.y / cell))].push_back((int)i);
    }
    template <class F> void near(Vec2 p, double r, F&& f) const {
        const long long x0 = (long long)std::floor((p.x - r) / cell), x1 = (long long)std::floor((p.x + r) / cell);
        const long long y0 = (long long)std::floor((p.y - r) / cell), y1 = (long long)std::floor((p.y + r) / cell);
        for (long long ix = x0; ix <= x1; ++ix)
            for (long long iy = y0; iy <= y1; ++iy) {
                auto it = m.find(key(ix, iy));
                if (it == m.end()) continue;
                for (int i : it->second) {
                    const double d = dist((*pads)[i].pos, p);
                    if (d <= r) f(i, d);
                }
            }
    }
};

double long_side(const Pad& p) { return std::max(p.w, p.h); }
double short_side(const Pad& p) { return std::min(p.w, p.h); }
bool size_ok(const Pad& a, const Pad& b, double rel) {
    auto ok = [&](double x, double y) { return std::fabs(x - y) <= 0.1 + rel * std::max(x, y); };
    return ok(long_side(a), long_side(b)) && ok(short_side(a), short_side(b));
}

Xform orient(int rot4, bool mirror) {
    Xform t = Xform::rotation(90.0 * rot4);
    if (mirror) t = t * Xform::scale(-1, 1);
    return t;
}

} // namespace

const char* verify_status_name(VerifyStatus s) {
    switch (s) {
    case VerifyStatus::OK: return "OK";
    case VerifyStatus::Shifted: return "Shifted";
    case VerifyStatus::Rotated: return "Rotated";
    case VerifyStatus::Partial: return "Partial";
    case VerifyStatus::NotFound: return "Not found";
    case VerifyStatus::NoPackage: return "No package";
    }
    return "?";
}

std::string VoteAlignment::describe() const {
    char b[200];
    std::snprintf(b, sizeof b, "offset %.3f, %.3f mm%s%s: %d of %d placements agree", offset.x, offset.y,
                  rot != 0 ? (", rotated " + std::to_string((int)rot) + "\xC2\xB0").c_str() : "", mirror ? ", mirrored" : "", votes, voters);
    return b;
}

// ---------------------------------------------------------------------------
// majority-vote alignment
// ---------------------------------------------------------------------------
VoteAlignment vote_alignment(const Project& prj, const std::vector<Pad>& pads, bool try_mirror) {
    VoteAlignment best;
    if (pads.empty()) return best;
    // candidate centres: every pad, and the midpoint of each pad with its 3 nearest similar pads (chips, SOTs ...)
    PadGrid g;
    g.build(pads, 2.0);
    std::vector<Vec2> cand;
    cand.reserve(pads.size() * 4);
    for (size_t i = 0; i < pads.size(); ++i) {
        cand.push_back(pads[i].pos);
        std::vector<std::pair<double, int>> nb;
        g.near(pads[i].pos, 8.0, [&](int j, double d) { if (j != (int)i && size_ok(pads[i], pads[j], 0.3)) nb.push_back({d, j}); });
        std::sort(nb.begin(), nb.end());
        for (size_t k = 0; k < nb.size() && k < 3; ++k) cand.push_back((pads[i].pos + pads[nb[k].second].pos) * 0.5);
    }
    // voters: placement instances (capped, evenly sampled)
    std::vector<Vec2> vp;
    for (auto& c : prj.comps) {
        if (c.feature != Feature::Component) continue;
        for (int k = 0; k < prj.instance_count(c); ++k) vp.push_back(prj.instance_xform(c, k).apply({0, 0}));
    }
    if (vp.empty()) return best;
    const size_t cap = cand.size() > 8000 ? 120 : 300;
    if (vp.size() > cap) {
        std::vector<Vec2> s;
        const double step = (double)vp.size() / cap;
        for (size_t k = 0; k < cap; ++k) s.push_back(vp[(size_t)(k * step)]);
        vp.swap(s);
    }
    const double bin = 0.1;
    for (int m = 0; m < (try_mirror ? 2 : 1); ++m)
        for (int r = 0; r < 4; ++r) {
            const Xform O = orient(r, m == 1);
            std::unordered_map<long long, int> h;
            h.reserve(vp.size() * cand.size() / 4 + 16);
            for (const Vec2 p0 : vp) {
                const Vec2 q = O.apply(p0);
                std::unordered_set<long long> mine;
                for (const Vec2 cc : cand) {
                    const long long kx = std::llround((cc.x - q.x) / bin), ky = std::llround((cc.y - q.y) / bin);
                    const long long k = (kx << 32) ^ (ky & 0xffffffffLL);
                    if (mine.insert(k).second) ++h[k];
                }
            }
            long long bk = 0; int bn = -1;
            for (auto& [k, n] : h) if (n > bn) { bn = n; bk = k; }
            if (bn <= best.votes) continue;
            const long long kx = bk >> 32;
            const long long ky = (long long)(int32_t)(bk & 0xffffffffLL);
            Vec2 off{kx * bin, ky * bin};
            // refine: mean exact offset of the voters agreeing within 0.15 mm
            Vec2 sum; int n = 0;
            for (const Vec2 p0 : vp) {
                const Vec2 q = O.apply(p0) + off;
                double bd = 0.15; Vec2 bdv; bool hit = false;
                for (const Vec2 cc : cand) { const double d = dist(cc, q); if (d < bd) { bd = d; bdv = cc - q; hit = true; } }
                if (hit) { sum = sum + bdv; ++n; }
            }
            if (n) off = off + sum * (1.0 / n);
            best.ok = true;
            best.votes = n;
            best.voters = (int)vp.size();
            best.rot = 90.0 * r;
            best.mirror = m == 1;
            best.offset = off;
            best.T = Xform::translate(off.x, off.y) * O;
        }
    return best;
}

// ---------------------------------------------------------------------------
// alternate footprints
// ---------------------------------------------------------------------------
std::vector<AltGroup> find_alternate_footprints(const Project& prj, double overlap) {
    struct Item { int ci; BBox b; bool bottom; };
    std::vector<Item> v;
    for (size_t i = 0; i < prj.comps.size(); ++i) {
        const Component& c = prj.comps[i];
        if (c.feature != Feature::Component) continue;
        const Package* pk = prj.package_of(c);
        if (!pk || pk->pads.empty()) continue;
        const Xform X = prj.comp_xform(c);
        BBox b;
        for (auto& d : pk->pads) {
            const double r = 0.5 * std::max(d.w, d.h);
            const Vec2 q = X.apply(d.pos);
            b.add(q - Vec2{r, r}); b.add(q + Vec2{r, r});
        }
        v.push_back({(int)i, b, c.side == Side::Bottom});
    }
    std::sort(v.begin(), v.end(), [](const Item& a, const Item& b) { return a.b.x0 < b.b.x0; });
    std::vector<int> par(v.size());
    std::iota(par.begin(), par.end(), 0);
    std::function<int(int)> find = [&](int x) { return par[x] == x ? x : par[x] = find(par[x]); };
    for (size_t i = 0; i < v.size(); ++i)
        for (size_t j = i + 1; j < v.size() && v[j].b.x0 <= v[i].b.x1; ++j) {
            if (v[i].bottom != v[j].bottom) continue;
            const double ix = std::min(v[i].b.x1, v[j].b.x1) - std::max(v[i].b.x0, v[j].b.x0);
            const double iy = std::min(v[i].b.y1, v[j].b.y1) - std::max(v[i].b.y0, v[j].b.y0);
            if (ix <= 0 || iy <= 0) continue;
            const double a = std::min(v[i].b.w() * v[i].b.h(), v[j].b.w() * v[j].b.h());
            if (a > 0 && ix * iy >= overlap * a) par[find((int)i)] = find((int)j);
        }
    std::map<int, AltGroup> m;
    for (size_t i = 0; i < v.size(); ++i) m[find((int)i)].comps.push_back(v[i].ci);
    std::vector<AltGroup> out;
    for (auto& [k, g] : m) {
        if (g.comps.size() < 2) continue;
        std::sort(g.comps.begin(), g.comps.end());
        for (int ci : g.comps) if (comp_state(prj.comps[ci]) == CompState::Placed) ++g.fitted;
        out.push_back(std::move(g));
    }
    return out;
}

// ---------------------------------------------------------------------------
// verification
// ---------------------------------------------------------------------------
std::string VerifyReport::summary() const {
    char b[320];
    std::snprintf(b, sizeof b, "%.1f%% on their pads (%d of %d): %d OK, %d shifted, %d rotated, %d partial, %d not found, %d without package",
                  verifiable ? 100.0 * (n[0] + n[1] + n[2]) / verifiable : 0.0, n[0] + n[1] + n[2], verifiable, n[0], n[1], n[2], n[3], n[4], n[5]);
    std::string s = b;
    if (!unclaimed.empty()) s += "; " + std::to_string(unclaimed.size()) + " pad group(s) with no placement";
    int dbl = 0;
    for (auto& g : alt_groups) if (g.double_fitted()) ++dbl;
    if (!alt_groups.empty()) s += "; " + std::to_string(alt_groups.size()) + " alternate footprint group(s)";
    if (dbl) s += " (" + std::to_string(dbl) + " double-fitted)";
    return s;
}

static void verify_side(const Project& prj, const std::vector<Pad>& pads, const Xform& T, const VerifyOptions& opt, bool bottom,
                        const std::map<int, int>& alt_of, VerifyReport& rep) {
    const size_t first = rep.results.size();
    PadGrid g;
    g.build(pads, 1.0);

    for (size_t ci = 0; ci < prj.comps.size(); ++ci) {
        const Component& c = prj.comps[ci];
        if (c.feature != Feature::Component || (c.side == Side::Bottom) != bottom) continue;
        const Package* pk = prj.package_of(c);
        for (int img = 0; img < prj.instance_count(c); ++img) {
            VerifyResult r;
            r.comp = (int)ci;
            r.image = img;
            r.bottom = bottom;
            if (auto it = alt_of.find((int)ci); it != alt_of.end()) r.alt_group = it->second;
            const Xform X = T * prj.instance_xform(c, img);
            r.expected = r.found = X.apply({0, 0});
            if (!pk || pk->pads.empty()) {
                r.status = VerifyStatus::NoPackage;
                rep.results.push_back(r);
                continue;
            }
            // expected pads in world, with world-oriented sizes
            std::vector<Pad> q;
            const Vec2 ex = X.apply({1, 0}) - r.expected;
            const double xang = std::atan2(ex.y, ex.x) * (180.0 / 3.14159265358979323846);
            for (auto& d : pk->pads) {
                Pad w = d;
                w.pos = X.apply(d.pos);
                w.rot = norm_deg(d.rot + xang);
                q.push_back(w);
            }
            r.total = (int)q.size();
            size_t a = 0;
            for (size_t i = 1; i < q.size(); ++i) if (q[i].w * q[i].h > q[a].w * q[a].h) a = i;
            struct Hyp { int dr; Vec2 o; int matched = 0; double rms = 0; std::vector<int> pads; };
            std::vector<Hyp> hyps;
            for (int dr = 0; dr < 4; ++dr) {
                std::vector<Vec2> qp(q.size());
                for (size_t i = 0; i < q.size(); ++i) qp[i] = r.expected + rotate(q[i].pos - r.expected, 90.0 * dr);
                std::set<std::pair<long, long>> seen;
                g.near(qp[a], opt.search, [&](int j, double) {
                    if (opt.check_size && !size_ok(q[a], pads[j], opt.size_tol)) return;
                    Hyp h; h.dr = dr; h.o = pads[j].pos - qp[a];
                    if (!seen.insert({std::lround(h.o.x / 0.02), std::lround(h.o.y / 0.02)}).second) return;
                    // score + refine once
                    for (int pass = 0; pass < 2; ++pass) {
                        h.matched = 0; h.pads.clear();
                        Vec2 sum; double ss = 0;
                        for (size_t i = 0; i < q.size(); ++i) {
                            const Vec2 t = qp[i] + h.o;
                            const double tol = std::max(opt.pad_tol, 0.3 * short_side(q[i]));
                            int bj = -1; double bd = tol;
                            g.near(t, tol, [&](int k, double d) {
                                if (d <= bd && (!opt.check_size || size_ok(q[i], pads[k], opt.size_tol))) { bd = d; bj = k; }
                            });
                            if (bj >= 0) { ++h.matched; h.pads.push_back(bj); sum = sum + (pads[bj].pos - t); ss += bd * bd; }
                        }
                        h.rms = h.matched ? std::sqrt(ss / h.matched) : 0;
                        if (pass == 0 && h.matched) h.o = h.o + sum * (1.0 / h.matched);
                    }
                    hyps.push_back(std::move(h));
                });
            }
            if (hyps.empty()) { r.status = VerifyStatus::NotFound; rep.results.push_back(r); continue; }
            int maxm = 0;
            for (auto& h : hyps) maxm = std::max(maxm, h.matched);
            double minr = 1e9;
            for (auto& h : hyps) if (h.matched == maxm) minr = std::min(minr, h.rms);
            const Hyp* best = nullptr;
            auto rank = [&](const Hyp& h) {   // smaller is better
                const double od = std::hypot(h.o.x, h.o.y);
                return std::make_tuple(std::lround(od / 0.5), h.dr == 0 ? 0 : (h.dr == 2 ? 1 : 2), od);
            };
            for (auto& h : hyps) {
                if (h.matched != maxm || h.rms > minr + 0.02) continue;
                if (!best || rank(h) < rank(*best)) best = &h;
            }
            r.matched = best->matched;
            r.rms = best->rms;
            r.pads = best->pads;
            r.offset = best->o;
            r.drot = 90.0 * best->dr;
            r.found = r.expected + r.offset;
            const int need = std::max(1, (r.total + 1) / 2);
            if (r.matched < need) { r.status = VerifyStatus::NotFound; r.found = r.expected; r.offset = {}; r.drot = 0; r.pads.clear(); }
            else if (r.matched < r.total) r.status = VerifyStatus::Partial;
            else if (best->dr != 0) r.status = VerifyStatus::Rotated;
            else if (r.dist() > opt.ok_tol) r.status = VerifyStatus::Shifted;
            else r.status = VerifyStatus::OK;
            rep.results.push_back(std::move(r));
        }
    }

    // unclaimed pad groups inside the placement area
    std::vector<char> claimed(pads.size(), 0);
    BBox area;
    for (size_t i = first; i < rep.results.size(); ++i) { for (int j : rep.results[i].pads) claimed[j] = 1; area.add(rep.results[i].expected); }
    if (!area.empty()) {
        area.inflate(opt.search + 2.0);
        std::vector<int> un;
        for (size_t j = 0; j < pads.size(); ++j)
            if (!claimed[j] && pads[j].pos.x >= area.x0 && pads[j].pos.x <= area.x1 && pads[j].pos.y >= area.y0 && pads[j].pos.y <= area.y1) un.push_back((int)j);
        std::vector<char> inun(pads.size(), 0);
        for (int j : un) inun[j] = 1;
        std::vector<char> done(pads.size(), 0);
        for (int s : un) {
            if (done[s]) continue;
            UnclaimedGroup grp;
            grp.bottom = bottom;
            std::vector<int> st{s};
            done[s] = 1;
            while (!st.empty()) {
                const int j = st.back(); st.pop_back();
                grp.pads.push_back(j);
                const double link = std::max(2.5, 1.5 * long_side(pads[j]));
                g.near(pads[j].pos, link, [&](int k, double) { if (inun[k] && !done[k]) { done[k] = 1; st.push_back(k); } });
            }
            for (int j : grp.pads) {
                const Pad& p = pads[j];
                const double h = 0.5 * long_side(p);
                grp.box.add(p.pos - Vec2{h, h}); grp.box.add(p.pos + Vec2{h, h});
            }
            grp.centre = grp.box.center();
            double bd = 10.0;
            for (size_t i = first; i < rep.results.size(); ++i) {
                const VerifyResult& r = rep.results[i];
                if (r.status != VerifyStatus::NotFound && r.status != VerifyStatus::Partial && r.status != VerifyStatus::NoPackage) continue;
                const double d = dist(r.expected, grp.centre);
                if (d < bd) { bd = d; grp.near_ref = prj.comps[r.comp].ref; }
            }
            rep.unclaimed.push_back(std::move(grp));
        }
    }
}

VerifyReport verify_placements(const Project& prj, const std::vector<Pad>& top_pads, const std::vector<Pad>& bottom_pads,
                               const Xform& T, const VerifyOptions& opt) {
    VerifyReport rep;
    rep.alt_groups = find_alternate_footprints(prj, opt.alt_overlap);
    std::map<int, int> alt_of;
    for (size_t k = 0; k < rep.alt_groups.size(); ++k) for (int ci : rep.alt_groups[k].comps) alt_of[ci] = (int)k;
    verify_side(prj, top_pads, T, opt, false, alt_of, rep);
    verify_side(prj, bottom_pads, T, opt, true, alt_of, rep);
    std::stable_sort(rep.results.begin(), rep.results.end(), [](const VerifyResult& a, const VerifyResult& b) { return a.comp != b.comp ? a.comp < b.comp : a.image < b.image; });
    for (auto& r : rep.results) {
        ++rep.n[(int)r.status];
        if (r.status != VerifyStatus::NoPackage) ++rep.verifiable;
    }
    return rep;
}

// ---------------------------------------------------------------------------
// snapping
// ---------------------------------------------------------------------------
bool move_instance_to(Project& prj, int comp, int image, Vec2 w, const Xform& T) {
    if (comp < 0 || comp >= (int)prj.comps.size()) return false;
    Component& c = prj.comps[comp];
    const Vec2 plot = T.inverse().apply(w);
    const int img = prj.instanced(c) ? image : 0;
    c.pos = prj.image_xform(img).inverse().apply(plot);
    prj.dirty = true;
    return true;
}

bool snap_to_gerber(Project& prj, const VerifyResult& r, const Xform& T) {
    if (r.status == VerifyStatus::NotFound || r.status == VerifyStatus::NoPackage) return false;
    if (!move_instance_to(prj, r.comp, r.image, r.found, T)) return false;
    Component& c = prj.comps[r.comp];
    if (r.drot != 0) c.rot = norm_deg(c.rot + (T.det() < 0 ? -r.drot : r.drot));
    return true;
}

// ---------------------------------------------------------------------------
// report
// ---------------------------------------------------------------------------
std::string verify_report_csv(const Project& prj, const VerifyReport& r, const std::string& header_note) {
    auto q = [](const std::string& s) {
        if (s.find_first_of(",\"\n") == std::string::npos) return s;
        std::string o = "\"";
        for (char ch : s) { if (ch == '"') o += '"'; o += ch; }
        return o + "\"";
    };
    std::ostringstream o;
    o << "# Verify Placements\n";
    if (!header_note.empty()) o << "# " << header_note << "\n";
    o << "# " << r.summary() << "\n";
    o << "Reference,Circuit,Package,Status,dX mm,dY mm,Distance mm,Rotation change deg,Pads found,Pads,RMS mm,Alternate group,Snapped\n";
    char b[64];
    for (auto& x : r.results) {
        const Component& c = prj.comps[x.comp];
        o << q(c.ref) << ',' << (x.image + 1) << ',' << q(c.package) << ',' << verify_status_name(x.status) << ',';
        std::snprintf(b, sizeof b, "%.4f,%.4f,%.4f,%g", x.offset.x, x.offset.y, x.dist(), x.drot);
        o << b << ',' << x.matched << ',' << x.total << ',';
        std::snprintf(b, sizeof b, "%.4f", x.rms);
        o << b << ',' << (x.alt_group >= 0 ? std::to_string(x.alt_group + 1) : std::string()) << ',' << (x.snapped ? "yes" : "") << '\n';
    }
    if (!r.unclaimed.empty()) {
        o << "\nPad groups with no placement\nGroup,Pads,Centre X,Centre Y,Width,Height,Nearest unlocated placement\n";
        for (size_t k = 0; k < r.unclaimed.size(); ++k) {
            const auto& u = r.unclaimed[k];
            std::snprintf(b, sizeof b, "%.4f,%.4f,%.3f,%.3f", u.centre.x, u.centre.y, u.box.w(), u.box.h());
            o << (k + 1) << ',' << u.pads.size() << ',' << b << ',' << q(u.near_ref) << '\n';
        }
    }
    if (!r.alt_groups.empty()) {
        o << "\nAlternate footprints (shared land)\nGroup,Placements,Fitted,Double-fitted\n";
        for (size_t k = 0; k < r.alt_groups.size(); ++k) {
            const auto& a = r.alt_groups[k];
            std::string refs;
            for (int ci : a.comps) refs += (refs.empty() ? "" : " ") + prj.comps[ci].ref;
            o << (k + 1) << ',' << q(refs) << ',' << a.fitted << ',' << (a.double_fitted() ? "yes" : "") << '\n';
        }
    }
    return o.str();
}

} // namespace pcbp
