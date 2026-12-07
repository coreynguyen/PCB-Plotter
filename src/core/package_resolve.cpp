// ============================================================================
// package_resolve.cpp — R16b centroid -> package pipeline + acquisition wizard
// state (see package_resolve.h, specs/ANGLES.md §10).
// ============================================================================
#include "package_resolve.h"
#include "package_edit.h"
#include "package_name.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

namespace pcbp {

namespace {
constexpr double kTwoPi = 6.283185307179586;
std::string up_trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    std::string u = s.substr(a, b - a);
    for (auto& ch : u) ch = (char)std::toupper((unsigned char)ch);
    return u;
}
bool contains(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }
void erase_all(std::vector<std::string>& v, const std::string& s) { v.erase(std::remove(v.begin(), v.end(), s), v.end()); }
} // namespace

bool package_resolved(const Package& p) { return !p.pads.empty() || !p.body.empty(); }

bool placement_package_resolved(const Project& prj, const Component& c) {
    if (c.feature != Feature::Component) return true;
    if (c.package.empty()) return false;
    const Package* p = prj.package_of(c);
    return p && package_resolved(*p);
}

std::vector<std::string> referenced_packages(const Project& prj) {
    std::set<std::string> s;
    for (auto& c : prj.comps) if (c.feature == Feature::Component && !c.package.empty()) s.insert(c.package);
    std::vector<std::string> v(s.begin(), s.end());
    std::stable_sort(v.begin(), v.end(), ref_less);
    return v;
}

int ensure_package_entries(Project& prj) {
    int n = 0;
    for (auto& name : referenced_packages(prj)) {
        if (prj.packages.count(name)) continue;
        Package p;
        p.name = name;
        p.leads = 0;
        p.description = "";          // shown as "Unresolved / no graphics" by the UI (package_resolved() == false)
        prj.packages[name] = p;
        ++n;
    }
    return n;
}

std::vector<std::string> unresolved_packages(const Project& prj) {
    std::vector<std::string> v;
    for (auto& name : referenced_packages(prj)) {
        auto it = prj.packages.find(name);
        if (it == prj.packages.end() || !package_resolved(it->second)) v.push_back(name);
    }
    return v;
}

int placements_using(const Project& prj, const std::string& pkg) {
    int n = 0;
    for (auto& c : prj.comps) if (c.feature == Feature::Component && c.package == pkg) ++n;
    return n;
}

const Package* library_exact_match(const std::map<std::string, Package>& lib, const std::string& name) {
    const std::string u = up_trim(name);
    if (u.empty()) return nullptr;
    auto it = lib.find(name);
    if (it != lib.end()) return &it->second;
    for (auto& kv : lib) if (up_trim(kv.first) == u) return &kv.second;
    return nullptr;
}

// ---------------------------------------------------------------------------
// family recognition (suggestions only)
// ---------------------------------------------------------------------------
namespace {
// first number after token `t` in the key (separators removed), 0 = none
int num_after(const std::string& key, const std::string& t) {
    size_t p = key.find(t);
    if (p == std::string::npos) return 0;
    p += t.size();
    while (p < key.size() && !std::isdigit((unsigned char)key[p])) { if (std::isalpha((unsigned char)key[p]) && key[p] != 'X') break; ++p; }
    int v = 0, d = 0;
    while (p < key.size() && std::isdigit((unsigned char)key[p]) && d < 4) { v = v * 10 + (key[p] - '0'); ++p; ++d; }
    return v;
}
// first number in the original text after token t (keeps separators, so "SOT-23-5" -> 5 after "SOT-23")
int num_after_raw(const std::string& raw, const std::string& t) {
    std::string u = up_trim(raw);
    size_t p = u.find(t);
    if (p == std::string::npos) return 0;
    p += t.size();
    while (p < u.size() && (u[p] == '-' || u[p] == '_' || u[p] == ' ' || u[p] == '.')) ++p;
    int v = 0, d = 0;
    while (p < u.size() && std::isdigit((unsigned char)u[p]) && d < 4) { v = v * 10 + (u[p] - '0'); ++p; ++d; }
    return v;
}
bool has(const std::string& k, const char* t) { return k.find(t) != std::string::npos; }

const char* chip_preset(const std::string& code) {
    static const char* tab[][2] = {{"01005", "01005 / 0402M"}, {"0201", "0201 / 0603M"}, {"0402", "0402 / 1005M"}, {"0603", "0603 / 1608M"},
                                   {"0805", "0805 / 2012M"}, {"1206", "1206 / 3216M"}, {"1210", "1210 / 3225M"}, {"1812", "1812 / 4532M"},
                                   {"2010", "2010 / 5025M"}, {"2512", "2512 / 6332M"}};
    for (auto& r : tab) if (code == r[0]) return r[1];
    return nullptr;
}
const char* xtal_preset(const std::string& k) {
    static const char* tab[][2] = {{"7050", "7050 (7.0x5.0)"}, {"70X50", "7050 (7.0x5.0)"}, {"5032", "5032 (5.0x3.2)"}, {"50X32", "5032 (5.0x3.2)"},
                                   {"3225", "3225 (3.2x2.5)"}, {"32X25", "3225 (3.2x2.5)"}, {"2520", "2520 (2.5x2.0)"}, {"25X20", "2520 (2.5x2.0)"},
                                   {"2016", "2016 (2.0x1.6)"}, {"20X16", "2016 (2.0x1.6)"}, {"1612", "1612 (1.6x1.2)"}, {"16X12", "1612 (1.6x1.2)"}};
    for (auto& r : tab) if (has(k, r[0])) return r[1];
    return nullptr;
}
} // namespace

std::vector<PkgSuggestion> suggest_packages(const std::string& name, const std::map<std::string, Package>* lib) {
    std::vector<PkgSuggestion> out;
    const std::string key = package_key(name);
    std::string u;   // uppercase, separators removed (package_key reduces chips; keep the raw family text too)
    for (unsigned char ch : name) if (!(std::isspace(ch) || ch == '-' || ch == '_' || ch == '.')) u += (char)std::toupper(ch);
    if (lib) {
        if (const Package* e = library_exact_match(*lib, name)) {
            PkgSuggestion s; s.kind = PkgSuggestion::Library; s.name = e->name.empty() ? name : e->name; s.score = 100;
            s.why = "Same name in the package library"; out.push_back(s);
        }
        for (auto& kv : *lib) {
            if (!package_resolved(kv.second) || up_trim(kv.first) == up_trim(name)) continue;
            if (!key.empty() && package_key(kv.first) == key) {
                PkgSuggestion s; s.kind = PkgSuggestion::Library; s.name = kv.first; s.score = 80;
                s.why = "Library package with an equivalent name (" + key + ") - verify pads"; out.push_back(s);
            }
        }
    }
    auto tpl = [&](const char* id, const char* preset, const std::string& why, std::map<std::string, double> prm = {}) {
        PkgSuggestion s; s.kind = PkgSuggestion::Template; s.tpl = id; s.preset = preset ? preset : ""; s.why = why; s.params = std::move(prm); s.score = 50;
        out.push_back(s);
    };
    const bool xtal = has(u, "XTAL") || has(u, "CRYSTAL") || has(u, "OSC") || has(u, "XO") || has(u, "TCXO") || (u.size() >= 1 && u[0] == 'Y' && xtal_preset(u));
    if (xtal) tpl("xtal4", xtal_preset(u), "Crystal / oscillator name: 4-pad crystal template - verify pad count");
    else if (const char* cp = chip_preset(key)) {
        if (has(u, "MELF")) tpl("melf", nullptr, "MELF family");
        else tpl("chip", cp, "Chip size " + key + " (R/C/L/LED chip)");
    }
    if (has(u, "SOT223")) tpl("sot223", nullptr, "SOT-223 family");
    else if (has(u, "SOT89")) tpl("sot89", nullptr, "SOT-89 family");
    else if (has(u, "SC70") || has(u, "SOT323")) tpl("sot23", "SC-70 (SOT-323)", "SC-70 / SOT-323 family");
    else if (has(u, "SOT23") || has(u, "SOT353") || has(u, "SOT363") || has(u, "TSOT")) {
        int n = num_after_raw(name, "SOT-23");
        if (!n) n = num_after_raw(name, "SOT23");
        if (n != 5 && n != 6) n = has(u, "SOT353") ? 5 : has(u, "SOT363") ? 6 : 3;
        tpl("sot23", n == 3 ? "SOT-23-3" : n == 5 ? "SOT-23-5" : "SOT-23-6", "SOT-23 family, " + std::to_string(n) + " leads");
    }
    if (has(u, "MINIMELF") || has(u, "SOD80")) tpl("melf", "MiniMELF (SOD-80)", "MiniMELF / SOD-80");
    else if (has(u, "MELF") && !chip_preset(key)) tpl("melf", nullptr, "MELF family");
    else if (has(u, "SOD123")) tpl("sod", "SOD-123", "SOD-123");
    else if (has(u, "SOD323")) tpl("sod", "SOD-323", "SOD-323");
    else if (has(u, "SOD523")) tpl("sod", "SOD-523", "SOD-523");
    else if (has(u, "SMA") || has(u, "SMB") || has(u, "SMC") || has(u, "DO214")) tpl("sod", nullptr, "Diode (SMA/SMB/SMC): SOD template, adjust sizes");
    auto pins = [&](const char* t) { return num_after(u, t); };
    if (has(u, "TSSOP")) { int n = pins("TSSOP"); tpl("soic", "TSSOP", "TSSOP family", n ? std::map<std::string, double>{{"n", (double)n}} : std::map<std::string, double>{}); }
    else if (has(u, "MSOP")) { int n = pins("MSOP"); tpl("soic", "MSOP", "MSOP family", n ? std::map<std::string, double>{{"n", (double)n}} : std::map<std::string, double>{}); }
    else if (has(u, "SSOP")) { int n = pins("SSOP"); tpl("soic", "SSOP", "SSOP family", n ? std::map<std::string, double>{{"n", (double)n}} : std::map<std::string, double>{}); }
    else if (has(u, "SOIC") || has(u, "SOP") || (u.rfind("SO", 0) == 0 && u.size() > 2 && std::isdigit((unsigned char)u[2]))) {
        int n = pins("SOIC"); if (!n) n = pins("SOP"); if (!n) n = pins("SO");
        tpl("soic", has(u, "W") && n >= 16 ? "SOIC wide" : "SOIC", "SOIC family" + (n ? ", " + std::to_string(n) + " pins" : std::string()),
            n ? std::map<std::string, double>{{"n", (double)n}} : std::map<std::string, double>{});
    }
    if (has(u, "QFP")) {
        int n = pins("QFP");
        std::map<std::string, double> m; if (n >= 8 && n % 4 == 0) m["n"] = n / 4;
        tpl("qfp", nullptr, "QFP family" + (n ? ", " + std::to_string(n) + " pins" : std::string()) + " - set pitch / span", m);
    }
    if (has(u, "QFN") || has(u, "DFN") || has(u, "MLF") || has(u, "LGA")) {
        int n = pins("QFN"); if (!n) n = pins("DFN"); if (!n) n = pins("MLF");
        std::map<std::string, double> m; if (n >= 8 && n % 4 == 0) m["n"] = n / 4;
        tpl("qfn", nullptr, "QFN / DFN family" + (n ? ", " + std::to_string(n) + " pins" : std::string()) + " - set pitch / exposed pad", m);
    }
    if (has(u, "BGA")) tpl("bga", nullptr, "BGA family - set rows, columns, pitch");
    if (has(u, "PLCC")) { int n = pins("PLCC"); std::map<std::string, double> m; if (n >= 20 && n % 4 == 0) m["n"] = n / 4; tpl("plcc", nullptr, "PLCC family", m); }
    if (has(u, "DIP")) { int n = pins("DIP"); tpl("dip", nullptr, "DIP family", n ? std::map<std::string, double>{{"n", (double)n}} : std::map<std::string, double>{}); }
    if (has(u, "HDR") || has(u, "HEADER") || has(u, "PINHEAD")) tpl("header", nullptr, "Pin header");
    if (has(u, "RADIAL") || has(u, "CPRAD") || has(u, "ELEC")) tpl("radial", nullptr, "Radial through-hole");
    if (has(u, "AXIAL")) tpl("axial", nullptr, "Axial through-hole");
    std::stable_sort(out.begin(), out.end(), [](const PkgSuggestion& a, const PkgSuggestion& b) { return a.score > b.score; });
    return out;
}

int assign_package_geometry(Project& prj, const std::string& name, const Package& src, const std::string& how) {
    Package& dst = prj.packages[name];
    const int tape = dst.tape_rot;
    const std::string desc = dst.description;
    dst = src;
    dst.name = name;
    dst.tape_rot = tape;
    if (dst.description.empty() || (!desc.empty() && how == "gerber")) dst.description = desc;
    dst.resolved_by = how;
    if (!dst.leads) dst.leads = (int)dst.pads.size();
    pkg_apply_polarity_default(dst);   // once; a source that already carries a user marker keeps it
    prj.dirty = true;
    return placements_using(prj, name);
}

Package package_from_board_pads(const std::vector<Pad>& board, const Component& c) {
    Package pk;
    Xform t = Xform::translate(c.pos.x, c.pos.y) * Xform::rotation(c.rot);
    const bool mir = c.side == Side::Bottom;
    if (mir) t = t * Xform::scale(-1, 1);
    const Xform inv = t.inverse();
    for (const Pad& b : board) {
        Pad p = b;
        p.pos = inv.apply(b.pos);
        double r = norm_deg(b.rot - c.rot);
        if (mir) r = norm_deg(-r);
        const double r90 = std::fmod(r, 180.0);
        if (std::fabs(r90 - 90) < 0.05) { std::swap(p.w, p.h); p.rot = 0; }
        else if (r90 < 0.05 || r90 > 179.95) p.rot = 0;
        else p.rot = r;
        p.pin = 0;
        pk.pads.push_back(p);
    }
    // pin numbering: pin 1 = left-most pad (lowest for two rows along X, else top-most), then CCW about the pad centroid
    const size_t n = pk.pads.size();
    if (n) {
        Vec2 ctr;
        for (auto& p : pk.pads) ctr = ctr + p.pos;
        ctr = ctr * (1.0 / (double)n);
        double minx = 1e300;
        for (auto& p : pk.pads) minx = std::min(minx, p.pos.x);
        std::set<long long> ys;
        for (auto& p : pk.pads) ys.insert(std::llround(p.pos.y / 0.05));
        const bool two_rows_x = ys.size() == 2 && n > 2;
        int i1 = -1;
        for (size_t i = 0; i < n; ++i) {
            const Pad& p = pk.pads[i];
            if (p.pos.x > minx + 0.05) continue;
            if (i1 < 0) { i1 = (int)i; continue; }
            const double y = p.pos.y, y1 = pk.pads[i1].pos.y;
            if (two_rows_x ? y < y1 : y > y1) i1 = (int)i;
        }
        auto ang = [&](const Pad& p) { return std::atan2(p.pos.y - ctr.y, p.pos.x - ctr.x); };
        const double a1 = ang(pk.pads[i1]);
        double span = 0;
        for (auto& p : pk.pads) span = std::max(span, std::hypot(p.pos.x - ctr.x, p.pos.y - ctr.y));
        std::vector<int> idx(n);
        for (size_t i = 0; i < n; ++i) idx[i] = (int)i;
        auto key = [&](int i) {
            const Pad& p = pk.pads[i];
            if (i != i1 && std::hypot(p.pos.x - ctr.x, p.pos.y - ctr.y) < span * 0.2) return 1e9;   // centre / exposed pad last
            double d = ang(p) - a1;
            while (d < -1e-9) d += kTwoPi;
            while (d >= kTwoPi - 1e-9) d -= kTwoPi;
            return i == i1 ? -1.0 : d;
        };
        std::stable_sort(idx.begin(), idx.end(), [&](int a, int b) { return key(a) < key(b); });
        std::vector<Pad> sorted;
        for (size_t k = 0; k < n; ++k) { Pad p = pk.pads[idx[k]]; p.pin = (int)k + 1; sorted.push_back(p); }
        pk.pads = sorted;
    }
    bool th = false;
    for (auto& p : pk.pads) th = th || p.drill > 0;
    pk.smt = !th;
    pk.leads = (int)pk.pads.size();
    pk.body_source = "pads";
    pk.auto_body();
    return pk;
}

// ---------------------------------------------------------------------------
// R17a: automatic resolution + report
// ---------------------------------------------------------------------------
bool builtin_template_package(const std::string& name, Package& out, std::string* why) {
    const std::string key = package_key(name);
    struct Chip { const char* code; double c, w, h; };
    static const Chip chips[] = {{"0201", 0.60, 0.35, 0.35}, {"0402", 1.00, 0.55, 0.60}, {"0603", 1.60, 0.90, 0.95},
                                 {"0805", 1.90, 1.00, 1.45}, {"1206", 3.00, 1.15, 1.80}, {"1210", 3.00, 1.15, 2.70},
                                 {"1812", 4.20, 1.40, 3.40}, {"2010", 4.60, 1.30, 2.60}, {"2512", 6.00, 1.50, 3.40}};
    std::string u;
    for (unsigned char ch : name) if (!(std::isspace(ch) || ch == '-' || ch == '_' || ch == '.')) u += (char)std::toupper(ch);
    Package p;
    p.name = name;
    if (u.find("MELF") == std::string::npos)
        for (auto& ch : chips)
            if (key == ch.code) {
                p.pads = {Pad{{-ch.c / 2, 0}, ch.w, ch.h, 0, PadShape::Rect, 0, 1}, Pad{{ch.c / 2, 0}, ch.w, ch.h, 0, PadShape::Rect, 0, 2}};
                p.resolved_by = "template:chip";
                if (why) *why = std::string("chip ") + ch.code + " template";
                break;
            }
    if (p.pads.empty() && (key == "SOT23" || key == "SOT233" || key == "TO236" || key == "TO236AB")) {
        p.pads = {Pad{{-1.1, 0.95}, 1.325, 0.6, 0, PadShape::Rect, 0, 1}, Pad{{-1.1, -0.95}, 1.325, 0.6, 0, PadShape::Rect, 0, 2},
                  Pad{{1.1, 0}, 1.325, 0.6, 0, PadShape::Rect, 0, 3}};
        p.resolved_by = "template:sot23";
        if (why) *why = "SOT-23 (3 leads) template";
    }
    if (p.pads.empty()) return false;
    p.smt = true;
    p.leads = (int)p.pads.size();
    p.body_source = "pads";
    p.auto_body();
    p.description = "Built-in template (" + p.resolved_by.substr(9) + "), verify pads";
    out = p;
    return true;
}

static PkgResolveEntry entry_of(const Project& prj, const std::string& name) {
    PkgResolveEntry e;
    e.name = name;
    e.placements = placements_using(prj, name);
    auto it = prj.packages.find(name);
    e.resolved = it != prj.packages.end() && package_resolved(it->second);
    if (e.resolved) {
        e.how = it->second.resolved_by;
        e.detail = std::to_string(it->second.pads.size()) + " pads" + (e.how.empty() ? std::string() : " (" + e.how + ")");
    } else e.detail = "no graphics yet";
    return e;
}

static void tally(PkgResolveReport& r) {
    r.resolved = r.unresolved = r.changed = 0;
    for (auto& e : r.entries) { (e.resolved ? r.resolved : r.unresolved)++; if (e.changed) ++r.changed; }
}

PkgResolveReport package_report(const Project& prj) {
    PkgResolveReport r;
    for (auto& n : referenced_packages(prj)) r.entries.push_back(entry_of(prj, n));
    tally(r);
    return r;
}

PkgResolveReport auto_resolve_packages(Project& prj, const std::map<std::string, Package>* lib, bool templates) {
    ensure_package_entries(prj);
    PkgResolveReport r;
    for (auto& name : referenced_packages(prj)) {
        PkgResolveEntry e = entry_of(prj, name);
        if (!e.resolved) {
            const Package* src = nullptr;
            std::string how, detail;
            if (lib) if (const Package* m = library_exact_match(*lib, name); m && package_resolved(*m)) { src = m; how = "library"; detail = "same name in the package library"; }
            const std::string key = package_key(name);
            if (!src && !key.empty())
                for (auto& kv : prj.packages)
                    if (kv.first != name && package_resolved(kv.second) && package_key(kv.first) == key) { src = &kv.second; how = "project:" + kv.first; detail = "same package as " + kv.first; break; }
            if (!src && lib && !key.empty())
                for (auto& kv : *lib)
                    if (package_resolved(kv.second) && package_key(kv.first) == key) { src = &kv.second; how = "library"; detail = "library package " + kv.first + " (equivalent name)"; break; }
            Package tp;
            std::string tw;
            if (!src && templates && builtin_template_package(name, tp, &tw)) { src = &tp; how = tp.resolved_by; detail = tw; }
            if (src) {
                const Package copy = *src;   // src may point into prj.packages
                assign_package_geometry(prj, name, copy, how.rfind("project:", 0) == 0 ? "library" : how);
                prj.packages[name].resolved_by = how;
                e = entry_of(prj, name);
                e.changed = true;
                e.detail = detail + ", " + std::to_string(copy.pads.size()) + " pads";
            }
        }
        r.entries.push_back(e);
    }
    tally(r);
    return r;
}

std::string PkgResolveReport::summary() const {
    std::string s = std::to_string(resolved) + " of " + std::to_string(entries.size()) + " packages resolved";
    if (changed) {
        s += " (" + std::to_string(changed) + " now:";
        int k = 0;
        for (auto& e : entries) if (e.changed) { if (k++ < 6) s += " " + e.name; }
        if (k > 6) s += " ...";
        s += ")";
    }
    if (unresolved) {
        s += "; unresolved:";
        int k = 0;
        for (auto& e : entries) if (!e.resolved) { if (k++ < 6) s += " " + e.name + " (" + std::to_string(e.placements) + ")"; }
        if (k > 6) s += " ...";
    }
    return s;
}

Vec2 package_pad_centre(const Package& p) {
    BBox b;
    for (auto& d : p.pads) b.add(d.pos);
    return b.empty() ? Vec2{} : b.center();
}

// ---------------------------------------------------------------------------
// wizard
// ---------------------------------------------------------------------------
std::vector<std::string> wizard_queue(const Project& prj) {
    const auto un = unresolved_packages(prj);
    std::vector<std::string> q, sk;
    for (auto& n : un) (contains(prj.pkg_wizard.skipped, n) ? sk : q).push_back(n);
    for (auto& n : prj.pkg_wizard.skipped) if (contains(sk, n)) q.push_back(n);   // revisit in skip order
    return q;
}

WizardProgress wizard_progress(const Project& prj) {
    WizardProgress w;
    const auto refd = referenced_packages(prj);
    const auto un = unresolved_packages(prj);
    for (auto& n : refd) {
        const bool unres = contains(un, n);
        if (!unres && contains(prj.pkg_wizard.done, n)) ++w.done;
        if (unres || contains(prj.pkg_wizard.done, n)) ++w.total;
        if (unres && contains(prj.pkg_wizard.skipped, n)) ++w.skipped;
    }
    w.remaining = (int)un.size();
    return w;
}

std::string wizard_resume(Project& prj) {
    auto& w = prj.pkg_wizard;
    const auto q = wizard_queue(prj);
    w.started = true;
    if (!w.current.empty() && contains(q, w.current)) return w.current;
    w.current = q.empty() ? std::string() : q.front();
    w.placement = 0;
    return w.current;
}

std::string wizard_advance(Project& prj) {
    auto& w = prj.pkg_wizard;
    const auto q = wizard_queue(prj);
    w.placement = 0;
    if (q.empty()) { w.current.clear(); return w.current; }
    auto it = std::find(q.begin(), q.end(), w.current);
    if (it == q.end()) w.current = q.front();
    else { ++it; w.current = it == q.end() ? q.front() : *it; }
    return w.current;
}

void wizard_skip(Project& prj, const std::string& pkg) {
    auto& w = prj.pkg_wizard;
    // the next package is chosen from the order before the skip moves pkg to the end
    const auto q = wizard_queue(prj);
    std::string next;
    auto it = std::find(q.begin(), q.end(), pkg);
    if (it != q.end() && std::next(it) != q.end()) next = *std::next(it);
    erase_all(w.skipped, pkg);
    w.skipped.push_back(pkg);
    w.started = true;
    w.placement = 0;
    if (next.empty() || next == pkg) { const auto q2 = wizard_queue(prj); next = q2.empty() ? std::string() : q2.front(); }
    w.current = next;
    prj.dirty = true;
}

void wizard_mark_done(Project& prj, const std::string& pkg) {
    auto& w = prj.pkg_wizard;
    erase_all(w.skipped, pkg);
    if (!contains(w.done, pkg)) w.done.push_back(pkg);
    w.started = true;
    if (w.current == pkg) { const auto q = wizard_queue(prj); w.current = q.empty() ? std::string() : q.front(); w.placement = 0; }
    prj.dirty = true;
}

int wizard_placement(const Project& prj, const std::string& pkg, int n) {
    std::vector<int> v;
    for (size_t i = 0; i < prj.comps.size(); ++i)
        if (prj.comps[i].feature == Feature::Component && prj.comps[i].package == pkg) v.push_back((int)i);
    if (v.empty()) return -1;
    std::stable_sort(v.begin(), v.end(), [&](int a, int b) { return ref_less(prj.comps[a].ref, prj.comps[b].ref); });
    const int k = ((n % (int)v.size()) + (int)v.size()) % (int)v.size();
    return v[k];
}

// ---------------------------------------------------------------------------
// Packages from Gerber pads at every centroid
// ---------------------------------------------------------------------------
namespace {

std::string cp_num(double v) {
    char b[32]; std::snprintf(b, sizeof b, "%.2f", v);
    std::string s = b;
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

// Pattern key: pads relative to their bounding-box centre (centroid rounding in the source file moves the
// origin by a few hundredths), 0.05 mm grid.
std::string cp_signature(const Package& pk) {
    BBox e;
    for (auto& d : pk.pads) e.add(d.pos);
    const Vec2 c = e.center();
    std::vector<std::string> v;
    for (auto& d : pk.pads) {
        char b[96];
        std::snprintf(b, sizeof b, "%ld,%ld,%ld,%ld,%ld,%d", std::lround((d.pos.x - c.x) / 0.05), std::lround((d.pos.y - c.y) / 0.05),
                      std::lround(d.w / 0.05), std::lround(d.h / 0.05), std::lround(norm_deg(d.rot)) % 180, (int)d.shape);
        v.push_back(b);
    }
    std::sort(v.begin(), v.end());
    std::string s;
    for (auto& x : v) { s += x; s += ';'; }
    return s;
}

} // namespace

int centroid_pad_targets(const Project& prj, bool include_unresolved) {
    int n = 0;
    for (auto& c : prj.comps) {
        if (c.feature != Feature::Component) continue;
        if (c.package.empty()) { ++n; continue; }
        if (include_unresolved) { const Package* p = prj.package_of(c); if (!p || !package_resolved(*p)) ++n; }
    }
    return n;
}

std::string CentroidPadReport::summary() const {
    std::string s = std::to_string(built) + " of " + std::to_string(targets) + " placement(s) got pads from the Gerbers (" +
                    std::to_string(packages) + " package(s))";
    if (!no_pads.empty()) s += "; " + std::to_string(no_pads.size()) + " without pads on the layer";
    if (!off_centre.empty()) s += "; " + std::to_string(off_centre.size()) + " need a box by hand";
    return s;
}

// Voronoi pad grouping per side (every placement claims pads; contested pads without a point-symmetric partner
// are released), shared by build_packages_at_centroids and suggest_pad_groups (R32).
static void group_pads_at_centroids(const Project& prj, const std::vector<Pad>& top_pads, const std::vector<Pad>& bottom_pads,
                                    const CentroidPadOptions& opt, const std::vector<char>& is_target, std::vector<std::vector<Pad>>& groups,
                                    std::vector<char>& ok, std::vector<char>& pruned, std::vector<double>& offr, std::vector<char>& shared) {
    // per-side Voronoi grouping with symmetric pruning
    groups.assign(prj.comps.size(), {});
    ok.assign(prj.comps.size(), 0);
    pruned.assign(prj.comps.size(), 0);   // R31: pads had to be taken away (contested)
    offr.assign(prj.comps.size(), 0);     // centre offset / tolerance
    shared.assign(prj.comps.size(), 0);   // R31: another placement on (nearly) the same spot
    for (int side = 0; side < 2; ++side) {
        const std::vector<Pad>& pads = side == 0 ? top_pads : bottom_pads;
        std::vector<int> owners;   // every placement of this side claims pads
        for (size_t i = 0; i < prj.comps.size(); ++i) {
            const Component& c = prj.comps[i];
            if (c.feature == Feature::Component && (c.side == Side::Bottom) == (side == 1)) owners.push_back((int)i);
        }
        if (owners.empty() || pads.empty()) continue;
        std::set<std::pair<int, int>> banned;   // (pad, comp)
        std::vector<int> owner(pads.size(), -1);
        for (int round = 0; round < 4; ++round) {
            std::map<int, std::vector<int>> g;
            for (size_t k = 0; k < pads.size(); ++k) {
                int best = -1; double bd = opt.reach;
                for (int ci : owners) {
                    if (banned.count({(int)k, ci})) continue;
                    const double d = dist(pads[k].pos, prj.comps[ci].pos);
                    if (d < bd) { bd = d; best = ci; }
                }
                owner[k] = best;
                if (best >= 0) g[best].push_back((int)k);
            }
            bool changed = false;
            for (auto& [ci, idx] : g) {
                const Vec2 cp = prj.comps[ci].pos;
                BBox b;
                for (int k : idx) b.add(pads[k].pos);
                const double tol = std::max(opt.centre_tol, opt.centre_frac * std::max(b.w(), b.h()));
                if (dist(b.center(), cp) <= tol || idx.size() < 2) continue;
                // release pads that have no point-symmetric partner about the centroid
                for (int k : idx) {
                    const Vec2 m = cp * 2.0 - pads[k].pos;
                    bool partner = false;
                    for (int q : idx) if (dist(pads[q].pos, m) <= std::max(0.15, 0.25 * std::min(pads[k].w, pads[k].h))) { partner = true; break; }
                    if (!partner) { banned.insert({k, ci}); changed = true; }
                }
            }
            if (!changed) break;
        }
        for (auto& [k, ci] : banned) pruned[ci] = 1;
        // alternate / overlapping footprints (B1 + J11 on one land): no reliable automatic split, by hand
        for (size_t a = 0; a < owners.size(); ++a)
            for (size_t b = a + 1; b < owners.size(); ++b)
                if (dist(prj.comps[owners[a]].pos, prj.comps[owners[b]].pos) < 1.5) shared[owners[a]] = shared[owners[b]] = 1;
        std::map<int, std::vector<int>> g;
        for (size_t k = 0; k < pads.size(); ++k) if (owner[k] >= 0) g[owner[k]].push_back((int)k);
        for (int ci : owners) {
            if (!is_target[ci]) continue;
            auto it = g.find(ci);
            if (it == g.end()) continue;
            BBox b;
            for (int k : it->second) { groups[ci].push_back(pads[k]); b.add(pads[k].pos); }
            const double tol = std::max(opt.centre_tol, opt.centre_frac * std::max(b.w(), b.h()));
            offr[ci] = dist(b.center(), prj.comps[ci].pos) / tol;
            ok[ci] = offr[ci] <= 1.0 && !shared[ci];
        }
    }

}

CentroidPadReport build_packages_at_centroids(Project& prj, const std::vector<Pad>& top_pads,
                                              const std::vector<Pad>& bottom_pads, const CentroidPadOptions& opt) {
    CentroidPadReport rep;
    ensure_package_entries(prj);
    std::vector<int> target;
    std::vector<char> is_target(prj.comps.size(), 0);
    for (size_t i = 0; i < prj.comps.size(); ++i) {
        const Component& c = prj.comps[i];
        if (c.feature != Feature::Component) continue;
        bool t = c.package.empty();
        if (!t && opt.include_unresolved) { const Package* p = prj.package_of(c); t = !p || !package_resolved(*p); }
        if (t) { target.push_back((int)i); is_target[i] = 1; }
    }
    rep.targets = (int)target.size();
    if (target.empty()) return rep;

    std::vector<std::vector<Pad>> groups;
    std::vector<char> ok, pruned, shared;
    std::vector<double> offr;
    group_pads_at_centroids(prj, top_pads, bottom_pads, opt, is_target, groups, ok, pruned, offr, shared);

    // build + group by pattern
    struct Built { int ci; Package pk; std::string sig; double conf = 1; };
    std::vector<Built> built;
    for (int ci : target) {
        const Component& c = prj.comps[ci];
        if (groups[ci].empty() && !shared[ci]) { rep.no_pads.push_back(c.ref); continue; }
        if (!ok[ci]) { rep.off_centre.push_back(c.ref); continue; }
        Built b{ci, package_from_board_pads(groups[ci], c), ""};
        b.pk.description = "Built from Gerber pads at " + c.ref;
        b.sig = cp_signature(b.pk);
        b.conf = (pruned[ci] ? 0.6 : 1.0) * (1.0 - 0.4 * std::min(1.0, offr[ci])) * (groups[ci].size() == 1 ? 0.8 : 1.0);
        built.push_back(std::move(b));
    }
    rep.built = (int)built.size();
    std::map<std::string, std::string> sig_name;   // GBR name per pattern
    std::set<std::string> used;
    for (auto& [n, pk] : prj.packages) used.insert(n);
    auto gbr_name = [&](const Built& b) -> std::string {
        auto it = sig_name.find(b.sig);
        if (it != sig_name.end()) return it->second;
        BBox e;
        for (auto& d : b.pk.pads) { e.add(d.pos - Vec2{d.w / 2, d.h / 2}); e.add(d.pos + Vec2{d.w / 2, d.h / 2}); }
        const std::string base = "GBR_" + std::to_string(b.pk.pads.size()) + "P_" + cp_num(e.w()) + "x" + cp_num(e.h());
        std::string n = base;
        for (int k = 2; used.count(n); ++k) n = base + "_" + std::to_string(k);
        used.insert(n);
        sig_name[b.sig] = n;
        return n;
    };
    // decide names: per original package name, keep it when one pattern dominates
    std::map<std::string, std::vector<const Built*>> by_name;
    for (auto& b : built) by_name[prj.comps[b.ci].package].push_back(&b);
    std::map<int, std::string> new_name;   // comp -> package
    for (auto& [name, v] : by_name) {
        std::string keep_sig;
        if (!name.empty()) {
            std::map<std::string, int> cnt;
            for (auto* b : v) ++cnt[b->sig];
            for (auto& [sg, k] : cnt) if (k * 5 >= (int)v.size() * 4) keep_sig = sg;
        }
        for (auto* b : v) new_name[b->ci] = (!keep_sig.empty() && b->sig == keep_sig) ? name : gbr_name(*b);
    }
    std::set<std::string> done;
    std::map<std::string, double> conf;   // lowest instance confidence per shape
    for (auto& b : built) {
        Component& c = prj.comps[b.ci];
        const std::string& n = new_name[b.ci];
        if (c.package != n) { c.package = n; c.pkg_src = DataSrc::Inferred; ++rep.renamed; }
        if (done.insert(n).second) { assign_package_geometry(prj, n, b.pk, "gerber-auto"); rep.created.push_back(n); conf[n] = b.conf; }
        else conf[n] = std::min(conf[n], b.conf);
    }
    for (auto& [n, cf] : conf) {   // single-instance shapes are less certain than repeated ones
        Package& pk = prj.packages[n];
        pk.auto_conf = std::max(0.01, cf * (placements_using(prj, n) > 1 ? 1.0 : 0.85));
        pk.reviewed = false;
    }
    // R31 (QA §6): equal pad patterns with a slightly different origin are one shape (GBR names only);
    // pkg_merge keeps every placement's pads where they are
    for (auto& g : pkg_similar_groups(prj)) {
        if (g.keep.rfind("GBR_", 0) != 0) continue;
        std::vector<std::string> from;
        for (auto& n : g.merge) if (n.rfind("GBR_", 0) == 0) from.push_back(n);
        if (from.empty()) continue;
        pkg_merge(prj, g.keep, from);
        for (auto& n : from) done.erase(n);
    }
    rep.packages = (int)done.size();
    // placements still without a package name get their own placeholder ("GBR_<ref>") so the wizard
    // lists them one by one (box their pads by hand, e.g. on the copper layer for through-hole parts)
    for (int ci : target) {
        Component& c = prj.comps[ci];
        if (!c.package.empty() || c.ref.empty()) continue;
        c.package = "GBR_" + c.ref;
        c.pkg_src = DataSrc::Inferred;
    }
    ensure_package_entries(prj);
    // drop placeholder entries no placement uses any more
    std::set<std::string> refd;
    for (auto& c : prj.comps) if (!c.package.empty()) refd.insert(c.package);
    for (auto it = prj.packages.begin(); it != prj.packages.end();) {
        if (!refd.count(it->first) && !package_resolved(it->second)) it = prj.packages.erase(it); else ++it;
    }
    prj.dirty = true;
    return rep;
}

// ---------------------------------------------------------------------------
// R31: shape equivalence, duplicates, metrics
// ---------------------------------------------------------------------------
namespace {
Vec2 pads_centre(const Package& p) {
    BBox e;
    for (auto& d : p.pads) e.add(d.pos);
    return e.center();
}
} // namespace

ShapeMetrics shape_metrics(const Project& prj, const std::string& name) {
    ShapeMetrics m;
    auto it = prj.packages.find(name);
    if (it == prj.packages.end()) return m;
    const Package& p = it->second;
    m.pads = (int)p.pads.size();
    BBox e;
    for (auto& d : p.pads) {
        const double ex = 0.5 * (std::fabs(std::cos(d.rot * 0.017453292519943295)) * d.w + std::fabs(std::sin(d.rot * 0.017453292519943295)) * d.h);
        const double ey = 0.5 * (std::fabs(std::sin(d.rot * 0.017453292519943295)) * d.w + std::fabs(std::cos(d.rot * 0.017453292519943295)) * d.h);
        e.add(d.pos - Vec2{ex, ey}); e.add(d.pos + Vec2{ex, ey});
        bool seen = false;
        for (auto& s : m.sizes) if (std::fabs(s.first - d.w) < 0.005 && std::fabs(s.second - d.h) < 0.005) seen = true;
        if (!seen) m.sizes.push_back({d.w, d.h});
    }
    if (!e.empty()) { m.w = e.w(); m.h = e.h(); }
    m.pad_centre = pads_centre(p);
    for (size_t i = 0; i < p.pads.size(); ++i)
        for (size_t j = i + 1; j < p.pads.size(); ++j) {
            const double d = dist(p.pads[i].pos, p.pads[j].pos);
            if (d > 1e-6 && (m.pitch == 0 || d < m.pitch)) m.pitch = d;
        }
    for (auto& c : prj.comps) if (c.package == name) { ++m.uses; if (m.refs.size() < 400) m.refs.push_back(c.ref); }
    return m;
}

// ---------------------------------------------------------------------------
// R31: Teach Shapes items
// ---------------------------------------------------------------------------
const char* teach_state_name(TeachState s) {
    switch (s) {
    case TeachState::ToDo: return "to do";
    case TeachState::Auto: return "auto";
    case TeachState::Skipped: return "skipped";
    case TeachState::Taught: return "taught";
    case TeachState::Ready: return "ready";
    }
    return "?";
}
bool teach_open(TeachState s) { return s == TeachState::ToDo || s == TeachState::Auto || s == TeachState::Skipped; }

std::vector<TeachItem> teach_items(const Project& prj) {
    std::vector<TeachItem> v;
    for (auto& n : referenced_packages(prj)) {
        TeachItem t;
        t.pkg = n;
        t.uses = placements_using(prj, n);
        auto it = prj.packages.find(n);
        const bool res = it != prj.packages.end() && package_resolved(it->second);
        if (!res) t.st = contains(prj.pkg_wizard.skipped, n) ? TeachState::Skipped : TeachState::ToDo;
        else if (it->second.resolved_by == "gerber-auto" && !it->second.reviewed) { t.st = TeachState::Auto; t.conf = it->second.auto_conf; }
        else if (contains(prj.pkg_wizard.done, n) || it->second.resolved_by == "gerber" || it->second.resolved_by == "gerber-auto") t.st = TeachState::Taught;
        else t.st = TeachState::Ready;
        v.push_back(t);
    }
    std::stable_sort(v.begin(), v.end(), [&](const TeachItem& a, const TeachItem& b) {
        if (a.st != b.st) return (int)a.st < (int)b.st;
        if (a.st == TeachState::Auto && a.conf != b.conf) return a.conf < b.conf;
        if (a.st == TeachState::Skipped) {   // skip order
            const auto& sk = prj.pkg_wizard.skipped;
            return std::find(sk.begin(), sk.end(), a.pkg) < std::find(sk.begin(), sk.end(), b.pkg);
        }
        return a.pkg < b.pkg;
    });
    return v;
}

int unnamed_placements(const Project& prj) {
    int n = 0;
    for (auto& c : prj.comps) if (c.feature == Feature::Component && c.package.empty()) ++n;
    return n;
}

int name_by_reference(Project& prj) {
    int n = 0;
    for (auto& c : prj.comps) {
        if (c.feature != Feature::Component || !c.package.empty() || c.ref.empty()) continue;
        c.package = "GBR_" + c.ref;
        c.pkg_src = DataSrc::Inferred;
        ++n;
    }
    if (n) { ensure_package_entries(prj); prj.dirty = true; }
    return n;
}

// ---------------------------------------------------------------------------
// R32: per-placement teaching
// ---------------------------------------------------------------------------
PlaceState placement_teach_state(const Project& prj, const Component& c) {
    if (c.package.empty()) return PlaceState::Unresolved;
    const Package* p = prj.package_of(c);
    if (!p || !package_resolved(*p)) return PlaceState::Unresolved;
    if (p->resolved_by == "gerber-auto" && !p->reviewed) return PlaceState::Suggested;
    if (contains(prj.pkg_wizard.confirmed_refs, c.ref)) return PlaceState::Confirmed;
    if (contains(prj.pkg_wizard.done, c.package) || p->resolved_by == "gerber") return PlaceState::Matched;
    return PlaceState::Ready;
}

TeachCounts teach_counts(const Project& prj) {
    TeachCounts t;
    std::set<std::string> shapes;
    for (auto& c : prj.comps) {
        if (c.feature != Feature::Component) continue;
        ++t.total;
        const PlaceState s = placement_teach_state(prj, c);
        if (place_resolved(s)) ++t.resolved;
        if (s == PlaceState::Confirmed || s == PlaceState::Matched) shapes.insert(c.package);
    }
    t.remaining = t.total - t.resolved;
    t.confirmed_shapes = (int)shapes.size();
    return t;
}

std::map<int, std::vector<Pad>> suggest_pad_groups(const Project& prj, const std::vector<Pad>& top_pads, const std::vector<Pad>& bottom_pads,
                                                   const CentroidPadOptions& opt) {
    std::vector<char> is_target(prj.comps.size(), 0);
    for (size_t i = 0; i < prj.comps.size(); ++i)
        if (prj.comps[i].feature == Feature::Component && !place_resolved(placement_teach_state(prj, prj.comps[i]))) is_target[i] = 1;
    std::vector<std::vector<Pad>> groups;
    std::vector<char> ok, pruned, shared;
    std::vector<double> offr;
    group_pads_at_centroids(prj, top_pads, bottom_pads, opt, is_target, groups, ok, pruned, offr, shared);
    std::map<int, std::vector<Pad>> out;
    for (size_t i = 0; i < groups.size(); ++i) if (is_target[i] && ok[i] && !groups[i].empty()) out[(int)i] = groups[i];
    return out;
}

bool shape_fits_at(const Project& prj, const Component& c, const Package& pk, const std::vector<Pad>& side_pads, std::vector<Pad>* hit, double tol) {
    if (pk.pads.empty()) return false;
    const Xform X = prj.comp_xform(c);
    std::vector<Pad> found;
    std::vector<char> used(side_pads.size(), 0);
    for (auto& d : pk.pads) {
        const Vec2 w = X.apply(d.pos);
        const double t = std::max(tol, 0.25 * std::min(d.w, d.h));
        int best = -1; double bd = t;
        for (size_t k = 0; k < side_pads.size(); ++k) {
            if (used[k]) continue;
            const Pad& b = side_pads[k];
            if (std::fabs(b.pos.x - w.x) > bd || std::fabs(b.pos.y - w.y) > bd) continue;
            const double dd = dist(b.pos, w);
            if (dd > bd) continue;
            const double la = std::max(d.w, d.h), sa = std::min(d.w, d.h), lb = std::max(b.w, b.h), sb = std::min(b.w, b.h);
            if (std::fabs(la - lb) > 0.1 + 0.15 * std::max(la, lb) || std::fabs(sa - sb) > 0.1 + 0.15 * std::max(sa, sb)) continue;
            bd = dd; best = (int)k;
        }
        if (best < 0) return false;
        used[best] = 1;
        found.push_back(side_pads[best]);
    }
    if (hit) *hit = std::move(found);
    return true;
}

std::string teach_confirm(Project& prj, int comp, const std::vector<Pad>& board_pads, int mount, bool* reused) {
    if (reused) *reused = false;
    if (comp < 0 || comp >= (int)prj.comps.size() || board_pads.empty()) return {};
    Component& c = prj.comps[comp];
    Package pk = package_from_board_pads(board_pads, c);
    pk.smt = mount == 0;
    pk.mount_other = mount == 2;
    pk.description = "Taught from Gerber pads at " + c.ref;
    std::string name = c.package;
    const Package* cur = prj.package_of(c);
    const bool placeholder = name.empty() || name.rfind("GBR_", 0) == 0 || (cur && cur->resolved_by == "gerber-auto");
    if (placeholder) {
        // an equal confirmed shape is reused (origin-normalised, tolerance-aware)
        std::string same;
        for (auto& sn : prj.pkg_wizard.done) {
            auto it = prj.packages.find(sn);
            if (it == prj.packages.end() || it->second.pads.empty() || sn == name) continue;
            if (pkg_similar(it->second, pk, PkgMatchTol{})) { same = sn; break; }
        }
        const std::string old = name;
        if (!same.empty()) {
            name = same;
            if (reused) *reused = true;
        } else {
            BBox e;
            for (auto& d : pk.pads) { e.add(d.pos - Vec2{d.w / 2, d.h / 2}); e.add(d.pos + Vec2{d.w / 2, d.h / 2}); }
            const std::string base = std::string(mount == 1 ? "TH_" : mount == 2 ? "OTHER_" : "SMD_") + std::to_string(pk.pads.size()) + "P_" + cp_num(e.w()) + "x" + cp_num(e.h());
            name = base;
            for (int k = 2; prj.packages.count(name) && !(placements_using(prj, name) == 0); ++k) name = base + "_" + std::to_string(k);
            assign_package_geometry(prj, name, pk, "gerber");
        }
        c.package = name;
        if (c.pkg_src == DataSrc::Unknown) c.pkg_src = DataSrc::User;
        if (!old.empty() && old != name && placements_using(prj, old) == 0) prj.packages.erase(old);
    } else {
        assign_package_geometry(prj, name, pk, "gerber");
    }
    Package& dst = prj.packages[name];
    dst.reviewed = true;
    if (!(reused && *reused)) { dst.smt = mount == 0; dst.mount_other = mount == 2; }
    if (!contains(prj.pkg_wizard.done, name)) prj.pkg_wizard.done.push_back(name);
    erase_all(prj.pkg_wizard.skipped, name);
    if (!contains(prj.pkg_wizard.confirmed_refs, c.ref)) prj.pkg_wizard.confirmed_refs.push_back(c.ref);
    prj.pkg_wizard.started = true;
    prj.dirty = true;
    return name;
}

int teach_match(Project& prj, const std::string& name, const std::vector<Pad>& top_pads, const std::vector<Pad>& bottom_pads) {
    auto it = prj.packages.find(name);
    if (it == prj.packages.end() || it->second.pads.empty()) return 0;
    const Package pk = it->second;
    int n = 0;
    std::set<std::string> emptied;
    for (auto& c : prj.comps) {
        if (c.feature != Feature::Component || c.package == name) continue;
        const PlaceState s = placement_teach_state(prj, c);
        if (place_resolved(s)) continue;
        // only placements without a real shape name: a CAD name is matched by name, never renamed
        const Package* cur = prj.package_of(c);
        const bool placeholder = c.package.empty() || c.package.rfind("GBR_", 0) == 0 || (cur && cur->resolved_by == "gerber-auto");
        if (!placeholder) continue;
        if (!shape_fits_at(prj, c, pk, c.side == Side::Bottom ? bottom_pads : top_pads)) continue;
        if (!c.package.empty()) emptied.insert(c.package);
        c.package = name;
        if (c.pkg_src == DataSrc::Unknown) c.pkg_src = DataSrc::Inferred;
        ++n;
    }
    for (auto& e : emptied) if (placements_using(prj, e) == 0) prj.packages.erase(e);
    if (n) prj.dirty = true;
    return n;
}

// ---------------------------------------------------------------------------
// R33: normalise / split shapes
// ---------------------------------------------------------------------------
bool normalize_shape_orientation(Project& prj, const std::string& name) {
    auto it = prj.packages.find(name);
    if (it == prj.packages.end() || it->second.pads.size() < 2) return false;
    const ShapeMetrics m = shape_metrics(prj, name);
    if (!(m.h > m.w * 1.05)) return false;
    PkgEditOpts o;
    o.confirmed = true;
    o.compensate = true;
    return pkg_rotate(prj, name, -90, o).applied;
}

std::string split_shape(Project& prj, const std::string& name, const std::vector<std::string>& refs, const std::string& new_name) {
    auto it = prj.packages.find(name);
    if (it == prj.packages.end() || refs.empty()) return {};
    std::string nn = new_name;
    if (nn.empty() || prj.packages.count(nn)) {
        const std::string base = new_name.empty() ? name : new_name;
        for (int k = 2;; ++k) { nn = base + "_" + std::to_string(k); if (!prj.packages.count(nn)) break; }
    }
    Package cp = it->second;
    cp.name = nn;
    int moved = 0;
    for (auto& c : prj.comps)
        if (c.package == name && contains(refs, c.ref)) { c.package = nn; ++moved; }
    if (!moved) return {};
    prj.packages[nn] = cp;
    if (contains(prj.pkg_wizard.done, name) && !contains(prj.pkg_wizard.done, nn)) prj.pkg_wizard.done.push_back(nn);
    prj.dirty = true;
    return nn;
}

int split_shape_by_part(Project& prj, const std::string& name) {
    std::map<std::string, std::vector<std::string>> by;
    for (auto& c : prj.comps) if (c.package == name && c.feature == Feature::Component) by[c.number].push_back(c.ref);
    by.erase("");
    if (by.size() < 2) return 0;
    std::string keep;
    size_t kn = 0;
    for (auto& [pn, refs] : by) if (refs.size() > kn) { kn = refs.size(); keep = pn; }
    int n = 0;
    for (auto& [pn, refs] : by) {
        if (pn == keep) continue;
        std::string sfx;
        for (char ch : pn) sfx += (std::isalnum((unsigned char)ch) || ch == '-' || ch == '.') ? ch : '_';
        if (!split_shape(prj, name, refs, name + "_" + sfx).empty()) ++n;
    }
    return n;
}

std::vector<std::string> split_candidates(const Project& prj) {
    auto polar_ref = [](const std::string& r) {
        std::string pfx;
        for (char ch : r) { if (std::isalpha((unsigned char)ch)) pfx += (char)std::toupper((unsigned char)ch); else break; }
        static const char* k[] = {"D", "LED", "Q", "U", "IC", "CP", "ZD", "VR", "CR", "DS", "TR"};
        for (auto* x : k) if (pfx == x) return true;
        return false;
    };
    std::vector<std::string> out;
    for (auto& [n, pk] : prj.packages) {
        std::set<std::string> parts;
        bool polar = pk.polarized || pk.marker_kind != 0;
        for (auto& c : prj.comps) {
            if (c.package != n || c.feature != Feature::Component) continue;
            if (!c.number.empty()) parts.insert(c.number);
            if (polar_ref(c.ref)) polar = true;
        }
        if (parts.size() >= 2 && polar) out.push_back(n);
    }
    return out;
}

} // namespace pcbp
