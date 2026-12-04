// ============================================================================
// side_bom.cpp — R28: kitting BOM split by manufacturing side (see side_bom.h).
// ============================================================================
#include "side_bom.h"
#include "machine_job.h"
#include "sheet.h"
#include "sides.h"
#include "../io/xlsx.h"
#include <algorithm>
#include <map>
#include <set>

namespace pcbp {

std::string SideBomGroup::title() const {
    return "Side " + std::to_string(seq) + " (" + (physical == Side::Bottom ? "Bottom" : "Top") + ")";
}

namespace {

std::string trimmed(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') ++a;
    while (b > a && (unsigned char)s[b - 1] <= ' ') --b;
    return s.substr(a, b - a);
}

bool nat_less(const std::string& a, const std::string& b) { return sheet::natural_cmp(a, b) < 0; }


} // namespace

SideBom build_side_bom(const Project& p) {
    SideBom out;
    out.job = !p.info.name.empty() ? p.info.name : !p.info.number.empty() ? p.info.number : p.info.pcb_id;
    out.sides.resize(2);
    out.sides[0].seq = 1; out.sides[1].seq = 2;

    // ---- which export layer is Side 1 / Side 2
    int pt[2] = {-1, -1};
    for (int link = 1; link <= max_link(p) && pt[0] < 0; ++link) {
        const std::vector<int> m = link_members(p, link);
        if (m.size() != 2) continue;
        bool any = false;   // an empty pair says nothing about the sides yet
        for (auto& c : p.comps) any |= c.feature == Feature::Component && (c.assigned_point == m[0] || c.assigned_point == m[1]);
        if (any) { pt[0] = m[0]; pt[1] = m[1]; out.basis = "linked layers"; }
    }
    if (pt[0] < 0) {
        std::vector<int> used;
        for (size_t i = 0; i < p.model.points.size(); ++i) {
            if (p.model.points[i].kind != PointKind::Placement) continue;
            for (auto& c : p.comps)
                if (c.feature == Feature::Component && c.assigned_point == (int)i) { used.push_back((int)i); break; }
        }
        if (used.size() >= 2) { pt[0] = used[0]; pt[1] = used[1]; out.basis = "first two placement layers"; }
    }
    if (pt[0] >= 0) {
        for (int k = 0; k < 2; ++k) {
            out.sides[k].layer = p.model.points[pt[k]].name;
            out.sides[k].physical = effective_point_side(p, pt[k]);
        }
        if (out.sides[0].physical == out.sides[1].physical)   // both layers resolve to one side: keep the order, label by majority
            out.sides[1].physical = out.sides[0].physical == Side::Top ? Side::Bottom : Side::Top;
    } else {
        out.sides[0].physical = Side::Top; out.sides[1].physical = Side::Bottom;
        out.basis = "component side (Top = Side 1)";
    }
    auto side_of = [&](const Component& c) {
        if (pt[0] >= 0) {
            if (c.assigned_point == pt[0]) return 0;
            if (c.assigned_point == pt[1]) return 1;
        }
        return c.side == out.sides[0].physical ? 0 : 1;   // unassigned / other layer: physical side
    };

    // ---- collect
    std::map<std::string, SideBomLine> per[2];          // key: part (or "???\x01package")
    std::map<std::string, SideBomLine> dnp, tht;
    for (auto& c : p.comps) {
        if (c.feature != Feature::Component) continue;
        const int s = side_of(c);
        ++out.sides[s].placements;
        const PartNumber* pn = p.part_of(c);
        const Package* pk = p.package_of(c);
        const std::string pkg = pk ? pk->name : c.package;
        const std::string number = trimmed(c.number);
        const bool bom_dnp = c.dnp && number.empty();
        if (pk && !pk->smt) {   // through-hole: not an SMT bin
            --out.sides[s].placements;
            if (number.empty()) { ++out.mech_skipped; continue; }   // mounting hole, mechanical
            SideBomLine& l = tht[number];
            if (l.refs.empty()) { l.part = number; l.package = pkg; if (pn) { l.description = pn->description; l.manufacturer = pn->manufacturer; l.manf_pn = pn->manf_pn; } }
            l.refs.push_back(c.ref);
            continue;
        }
        if (bom_dnp || c.bom_state == BomState::Dnp) {
            const std::string key = number.empty() ? "DNP\x01" + pkg : number;
            SideBomLine& l = dnp[key];
            if (l.refs.empty()) { l.part = number.empty() ? "DNP" : number; l.package = pkg; l.description = pn ? pn->description : "Do not populate"; }
            l.refs.push_back(c.ref);
            continue;
        }
        const bool unknown = number.empty();
        const std::string key = unknown ? std::string("???\x01") + pkg : number;
        SideBomLine& l = per[s][key];
        if (l.refs.empty()) {
            l.part = unknown ? "???" : number;
            l.unknown = unknown;
            l.package = pkg;
            if (pn) { l.description = pn->description; l.manufacturer = pn->manufacturer; l.manf_pn = pn->manf_pn; }
            if (unknown) l.description = "No part number (" + pkg + ")";
        }
        l.refs.push_back(c.ref.empty() ? "(no ref)" : c.ref);
        if (unknown) ++out.unknown_refs;
    }
    for (int s = 0; s < 2; ++s) {
        for (auto& [k, l] : per[s]) {
            std::sort(l.refs.begin(), l.refs.end(), nat_less);
            auto o = per[1 - s].find(k);
            l.other_side_qty = o == per[1 - s].end() ? 0 : (int)o->second.refs.size();
            out.sides[s].lines.push_back(l);
        }
        // real part numbers first (natural order), "???" lines last
        std::stable_sort(out.sides[s].lines.begin(), out.sides[s].lines.end(), [](const SideBomLine& a, const SideBomLine& b) {
            if (a.unknown != b.unknown) return !a.unknown;
            return nat_less(a.part, b.part) || (a.part == b.part && nat_less(a.package, b.package));
        });
    }
    for (auto& [k, l] : per[0]) {
        auto o = per[1].find(k);
        if (o == per[1].end() || l.unknown) continue;
        SideBomLine b = l;
        b.other_side_qty = (int)o->second.refs.size();   // here: qty on Side 2; refs = Side 1 refs
        out.both.push_back(b);
    }
    std::sort(out.both.begin(), out.both.end(), [](const SideBomLine& a, const SideBomLine& b) { return nat_less(a.part, b.part); });
    for (auto& [k, l] : dnp) { std::sort(l.refs.begin(), l.refs.end(), nat_less); out.dnp.push_back(l); }
    for (auto& [k, l] : tht) { std::sort(l.refs.begin(), l.refs.end(), nat_less); out.not_smt.push_back(l); }
    std::sort(out.dnp.begin(), out.dnp.end(), [](const SideBomLine& a, const SideBomLine& b) { return nat_less(a.refs.front(), b.refs.front()); });
    return out;
}

// ------------------------------------------------------------------ xlsx --
namespace {

using sheet::Argb;
using sheet::Book;
using sheet::Style;
using sheet::Value;

struct Styles {
    uint32_t title, info, head, cell, cell_num, cell_wrap, unknown, unknown_wrap, both_mark;
};

Styles make_styles(Book& b) {
    auto border = [](Style& s) {
        sheet::BorderSide t{sheet::BorderStyle::Thin, 0xFFB0B7C3};
        s.border.left = s.border.right = s.border.top = s.border.bottom = t;
    };
    Styles st{};
    Style t; t.font.size = 14; t.font.bold = true; st.title = b.styles.intern(t);
    Style i; i.font.color = 0xFF5A6270; st.info = b.styles.intern(i);
    Style h; h.font.bold = true; h.font.color = 0xFFFFFFFF; h.fill = {sheet::FillPattern::Solid, 0xFF2F5597, 0};
    h.valign = sheet::VAlign::Center; h.wrap = true; border(h); st.head = b.styles.intern(h);
    Style c; c.valign = sheet::VAlign::Top; border(c); st.cell = b.styles.intern(c);
    Style n = c; n.halign = sheet::HAlign::Center; st.cell_num = b.styles.intern(n);
    Style w = c; w.wrap = true; st.cell_wrap = b.styles.intern(w);
    Style u = c; u.fill = {sheet::FillPattern::Solid, 0xFFFFF2CC, 0}; st.unknown = b.styles.intern(u);
    Style uw = u; uw.wrap = true; st.unknown_wrap = b.styles.intern(uw);
    Style bm = n; bm.font.bold = true; bm.font.color = 0xFFC00000; st.both_mark = b.styles.intern(bm);
    return st;
}

void put(sheet::Worksheet& ws, int r, int c, const std::string& s, uint32_t style) {
    auto& cell = ws.at(r, c);
    cell.v = Value::text(s);
    cell.style = style;
}
void put_num(sheet::Worksheet& ws, int r, int c, double v, uint32_t style) {
    auto& cell = ws.at(r, c);
    cell.v = Value::number(v);
    cell.style = style;
}

std::string sheet_name(const std::string& s) {   // Excel: max 31 chars, none of []:*?/ and no backslash
    std::string o;
    for (char ch : s) o += std::string("[]:*?/\\").find(ch) == std::string::npos ? ch : '-';
    if (o.size() > 31) o.resize(31);
    return o;
}

// one list sheet; returns the sheet index
int list_sheet(Book& b, const Styles& st, const std::string& name, const std::string& heading, const std::vector<std::string>& info,
               const std::vector<SideBomLine>& lines, const std::string& other_col, bool show_other, const std::string& footer) {
    const int si = b.add_sheet(sheet_name(name));
    auto& ws = b.sheets[si];
    int r = 0;
    put(ws, r++, 0, heading, st.title);
    for (auto& s : info) put(ws, r++, 0, s, st.info);
    ++r;
    const int head = r;
    std::vector<std::string> cols = {"#", "Part number", "Description", "Manufacturer", "MPN", "Package", "Qty", "References"};
    if (show_other) cols.push_back(other_col);
    cols.push_back("Kitted");
    for (size_t c = 0; c < cols.size(); ++c) put(ws, r, (int)c, cols[c], st.head);
    ++r;
    int n = 0, total = 0;
    for (auto& l : lines) {
        const uint32_t cs = l.unknown ? st.unknown : st.cell, cw = l.unknown ? st.unknown_wrap : st.cell_wrap;
        int c = 0;
        put_num(ws, r, c++, ++n, st.cell_num);
        put(ws, r, c++, l.part, cs);
        put(ws, r, c++, l.description, cw);
        put(ws, r, c++, l.manufacturer, cs);
        put(ws, r, c++, l.manf_pn, cs);
        put(ws, r, c++, l.package, cs);
        put_num(ws, r, c++, (double)l.refs.size(), st.cell_num);
        put(ws, r, c++, sheet::compress_refs(l.refs, ", "), cw);
        if (show_other) {
            if (l.other_side_qty > 0) put_num(ws, r, c++, l.other_side_qty, st.both_mark);
            else put(ws, r, c++, "", st.cell_num);
        }
        put(ws, r, c++, "", st.cell_num);
        total += (int)l.refs.size();
        ++r;
    }
    put(ws, r + 1, 0, std::to_string(lines.size()) + " line(s), " + std::to_string(total) + " placement(s)", st.info);
    const double widths[] = {5, 22, 38, 18, 22, 18, 6, 46, 10, 8};
    for (size_t c = 0; c < cols.size(); ++c) {
        double w = widths[std::min(c, sizeof widths / sizeof widths[0] - 1)];
        if (cols[c] == "Kitted") w = 8;
        if (cols[c] == other_col) w = 11;
        ws.col((int)c).width = w;
    }
    ws.freeze_rows = head + 1;
    if (!lines.empty()) ws.autofilter.range = sheet::Range(head, 0, head + (int)lines.size(), (int)cols.size() - 1);
    ws.print_orientation = 2;
    ws.print_fit_width = true;
    ws.print_footer = footer;
    sheet::DefinedName pt;
    pt.name = "_xlnm.Print_Titles";
    pt.scope = si;
    pt.formula = "'" + ws.name + "'!$" + std::to_string(head + 1) + ":$" + std::to_string(head + 1);
    b.names.push_back(pt);
    return si;
}

} // namespace

std::vector<uint8_t> side_bom_xlsx(const SideBom& sb, const std::string& generated_at) {
    Book b;
    const Styles st = make_styles(b);
    const std::string job = sb.job.empty() ? std::string("Job") : sb.job;
    const std::string foot = "&L" + job + " - &A&RPage &P of &N";
    const std::string basis = "Sides from: " + sb.basis + (generated_at.empty() ? "" : "   Generated: " + generated_at);
    for (auto& g : sb.sides) {
        std::vector<std::string> info = {job + " - parts for " + g.title() + (g.layer.empty() ? "" : "   (export layer: " + g.layer + ")"),
                                         std::to_string(g.placements) + " placement(s). Qty is per board.", basis};
        list_sheet(b, st, g.title(), "Kit list - " + g.title(), info, g.lines, "Other side", true, foot);
    }
    {
        std::vector<std::string> info = {job + " - parts used on both sides: split the stock between the two bins",
                                         "Qty = Side 1 placements; Other side = Side 2 placements. References are Side 1.", basis};
        list_sheet(b, st, "Both sides", "Parts on both sides", info, sb.both, "Side 2 qty", true, foot);
    }
    if (!sb.not_smt.empty()) {
        std::vector<std::string> info = {job + " - through-hole parts (not in the SMT side lists)", basis};
        list_sheet(b, st, "Through-hole", "Through-hole parts", info, sb.not_smt, "", false, foot);
    }
    if (!sb.dnp.empty()) {
        std::vector<std::string> info = {job + " - do not populate (not kitted)", basis};
        list_sheet(b, st, "DNP", "Do not populate", info, sb.dnp, "", false, foot);
    }
    b.remove_sheet(0);   // the default empty "Sheet1"
    b.active_sheet = 0;
    return io::xlsx_write(b);
}

std::string side_bom_csv(const SideBom& sb) {
    auto q = [](const std::string& x) {
        if (x.find_first_of(",\"\r\n") == std::string::npos) return x;
        std::string r = "\"";
        for (char c : x) { if (c == '"') r += '"'; r += c; }
        return r + "\"";
    };
    std::string o = "Side,Part number,Description,Manufacturer,MPN,Package,Qty,References,Other side\r\n";
    for (auto& g : sb.sides)
        for (auto& l : g.lines)
            o += q(g.title()) + "," + q(l.part) + "," + q(l.description) + "," + q(l.manufacturer) + "," + q(l.manf_pn) + "," + q(l.package) + "," +
                 std::to_string(l.refs.size()) + "," + q(sheet::compress_refs(l.refs, " ")) + "," + (l.other_side_qty ? std::to_string(l.other_side_qty) : "") + "\r\n";
    for (auto& l : sb.dnp)
        o += "DNP," + q(l.part) + "," + q(l.description) + ",,," + q(l.package) + "," + std::to_string(l.refs.size()) + "," +
             q(sheet::compress_refs(l.refs, " ")) + ",\r\n";
    return o;
}

} // namespace pcbp
