// ============================================================================
// side_bom.cpp — R28: kitting BOM split by manufacturing side (see side_bom.h).
// ============================================================================
#include "side_bom.h"
#include "machine_job.h"
#include "sheet.h"
#include "sides.h"
#include "../io/pdf_write.h"
#include "../io/xlsx.h"
#include <algorithm>
#include <cstdlib>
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

// R35: kits are bagged in BOM sequence: lines with a sequence first, in sequence order, then by part number
bool seq_less(const SideBomLine& a, const SideBomLine& b) {
    if (a.seq.empty() != b.seq.empty()) return !a.seq.empty();
    if (!a.seq.empty()) {
        const int c = sheet::natural_cmp(a.seq, b.seq);
        if (c) return c < 0;
    }
    return nat_less(a.part, b.part) || (a.part == b.part && nat_less(a.package, b.package));
}

std::string upper(std::string s) {
    for (auto& ch : s) if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
    return s;
}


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
    std::map<std::string, SideBomLine> dnp;
    for (auto& c : p.comps) {
        if (c.feature != Feature::Component) continue;
        const int s = side_of(c);
        ++out.sides[s].placements;
        const PartNumber* pn = p.part_of(c);
        const Package* pk = p.package_of(c);
        const std::string pkg = pk ? pk->name : c.package;
        std::string number = trimmed(c.number);
        if (number == "???") number.clear();   // R36: the placeholder some imports write is no part number
        const bool bom_dnp = c.dnp && number.empty();
        // R36: the part's process (BOM class, component override) first, then the package; a via in a pad
        // no longer makes an 0402 "TH"
        const bool th = p.process_of(c) == Process::TH;
        if (th && number.empty() && !c.dnp) {   // mounting hole / mechanical: nothing to kit
            --out.sides[s].placements;
            ++out.mech_skipped;
            continue;
        }
        if (number.empty() && !c.dnp && pk && pk->pads.size() <= 1) {   // test point / fiducial pad: nothing to kit
            --out.sides[s].placements;
            ++out.pads_skipped;
            continue;
        }
        if (bom_dnp || c.bom_state == BomState::Dnp) {
            const std::string key = number.empty() ? "DNP\x01" + pkg : number;
            SideBomLine& l = dnp[key];
            if (l.refs.empty()) {
                l.part = number.empty() ? "DNP" : number; l.package = pkg; l.description = pn ? pn->description : "Do not populate";
                if (pn) { l.seq = trimmed(pn->line_item); l.bin = trimmed(pn->bin); }
            }
            l.refs.push_back(c.ref);
            continue;
        }
        const bool unknown = number.empty();
        const std::string key = unknown ? std::string("???\x01") + pkg : number;
        SideBomLine& l = per[s][key];
        if (l.refs.empty()) {
            l.part = unknown ? "???" : number;
            l.unknown = unknown;
            l.through_hole = th;
            l.package = pkg;
            if (pn) { l.description = pn->description; l.manufacturer = pn->manufacturer; l.manf_pn = pn->manf_pn; l.seq = trimmed(pn->line_item); l.bin = trimmed(pn->bin); }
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
        // real part numbers first (BOM sequence, then natural order), "???" lines last
        std::stable_sort(out.sides[s].lines.begin(), out.sides[s].lines.end(), [](const SideBomLine& a, const SideBomLine& b) {
            if (a.unknown != b.unknown) return !a.unknown;
            return seq_less(a, b);
        });
    }
    for (auto& [k, l] : per[0]) {
        auto o = per[1].find(k);
        if (o == per[1].end() || l.unknown) continue;
        SideBomLine b = l;
        b.other_side_qty = (int)o->second.refs.size();   // here: qty on Side 2; refs = Side 1 refs
        out.both.push_back(b);
    }
    std::sort(out.both.begin(), out.both.end(), seq_less);
    for (auto& [k, l] : dnp) { std::sort(l.refs.begin(), l.refs.end(), nat_less); out.dnp.push_back(l); }
    std::sort(out.dnp.begin(), out.dnp.end(), [](const SideBomLine& a, const SideBomLine& b) { return nat_less(a.refs.front(), b.refs.front()); });

    // ---- R35: BOM part numbers no placement uses (PCB, hardware, references not on the board)
    std::set<std::string> used;
    for (auto& c : p.comps)
        if (c.feature == Feature::Component) used.insert(trimmed(c.number));
    for (auto& [k, pn] : p.parts) {
        const std::string number = trimmed(pn.number.empty() ? k : pn.number);
        if (number.empty() || used.count(number) || used.count(trimmed(k)) || upper(number) == "DNP" || number == "???" || upper(number) == "SUPPLIED") continue;   // placeholders, not parts
        SideBomLine l;
        l.part = number;
        l.description = pn.description;
        l.manufacturer = pn.manufacturer;
        l.manf_pn = pn.manf_pn;
        l.seq = trimmed(pn.line_item);
        l.bin = trimmed(pn.bin);
        l.package = pn.package;
        out.unused.push_back(l);
    }
    std::sort(out.unused.begin(), out.unused.end(), seq_less);

    auto any_seq = [](const std::vector<SideBomLine>& v) {
        for (auto& l : v) if (!l.seq.empty()) return true;
        return false;
    };
    out.has_seq = any_seq(out.sides[0].lines) || any_seq(out.sides[1].lines) || any_seq(out.dnp) || any_seq(out.unused);
    return out;
}

// ------------------------------------------------------------- sections --
// One section per workbook sheet / PDF chapter, with its columns; xlsx and PDF lay out the same thing.
namespace {

enum class Cell { Text, Wrap, Num, Center, OtherQty, Tick };

struct Col {
    std::string head;
    double xlsx_width;   // characters
    double pdf_width;    // points
    Cell kind;
    std::string (*get)(const SideBomLine&);
};

struct Section {
    std::string sheet, heading;
    std::vector<std::string> info;
    const std::vector<SideBomLine>* lines = nullptr;
    std::vector<Col> cols;
    std::string summary;   // under the table
    bool shade_shared = false;   // R36: rows also used on the other side get a fill
};

std::string qty_text(const SideBomLine& l) { return std::to_string(l.refs.size()); }
std::string other_text(const SideBomLine& l) { return l.other_side_qty > 0 ? std::to_string(l.other_side_qty) : std::string(); }
std::string refs_text(const SideBomLine& l) { return sheet::compress_refs(l.refs, ", "); }
std::string blank(const SideBomLine&) { return std::string(); }

std::vector<Section> sections(const SideBom& sb, const std::string& generated_at) {
    const std::string job = sb.job.empty() ? std::string("Job") : sb.job;
    const std::string basis = "Sides from: " + sb.basis + (sb.has_seq ? "   Sorted by BOM sequence" : "") +
                              (generated_at.empty() ? "" : "   Generated: " + generated_at);
    const Col seq = sb.has_seq ? Col{"Seq", 6, 30, Cell::Num, [](const SideBomLine& l) { return l.seq; }}
                               : Col{"#", 5, 30, Cell::Num, nullptr};   // nullptr = row counter
    const Col part{"Part number", 22, 112, Cell::Text, [](const SideBomLine& l) { return l.part; }};
    const Col type{"Type", 6, 26, Cell::Center, [](const SideBomLine& l) { return std::string(l.through_hole ? "TH" : "SMT"); }};
    const Col desc{"Description", 38, 150, Cell::Wrap, [](const SideBomLine& l) { return l.description; }};
    const Col mfr{"Manufacturer", 18, 0, Cell::Text, [](const SideBomLine& l) { return l.manufacturer; }};   // pdf_width 0 = xlsx only
    const Col mpn{"MPN", 22, 104, Cell::Text, [](const SideBomLine& l) { return l.manf_pn; }};
    const Col pkg{"Package", 18, 66, Cell::Text, [](const SideBomLine& l) { return l.package; }};
    const Col qty{"Qty", 6, 26, Cell::Num, qty_text};
    const Col refs{"References", 46, 136, Cell::Wrap, refs_text};
    const Col kitted{"Kitted", 7, 34, Cell::Tick, blank};   // R36: first column, a box to tick
    auto side_cols = [&](const std::string& other) {
        return std::vector<Col>{kitted, seq, part, type, desc, mfr, mpn, pkg, qty, refs, Col{other, 11, 36, Cell::OtherQty, other_text}};
    };
    auto count = [](const std::vector<SideBomLine>& v) {
        int t = 0;
        for (auto& l : v) t += (int)l.refs.size();
        return std::to_string(v.size()) + " line(s), " + std::to_string(t) + " placement(s)";
    };
    std::vector<Section> out;
    for (auto& g : sb.sides) {
        Section s;
        s.sheet = g.title();
        s.heading = "Kit list - " + g.title();
        s.info = {job + " - parts for " + g.title() + (g.layer.empty() ? "" : "   (export layer: " + g.layer + ")"),
                  std::to_string(g.placements) + " placement(s). Qty is per board. Blue rows: also used on the other side (split the stock).",
                  basis};
        if (sb.mech_skipped || sb.pads_skipped)
            s.info.push_back("Not listed (no part number): " + std::to_string(sb.pads_skipped) + " test point / fiducial pad(s), " +
                             std::to_string(sb.mech_skipped) + " mounting hole(s).");
        s.lines = &g.lines;
        s.cols = side_cols("Other side");
        s.shade_shared = true;
        s.summary = count(g.lines);
        out.push_back(s);
    }
    {
        Section s;
        s.sheet = "Both sides";
        s.heading = "Parts on both sides";
        s.info = {job + " - parts used on both sides: split the stock between the two bins",
                  "Qty = Side 1 placements; Side 2 qty = Side 2 placements. References are Side 1.", basis};
        s.lines = &sb.both;
        s.cols = side_cols("Side 2 qty");
        s.summary = count(sb.both);
        out.push_back(s);
    }
    if (!sb.dnp.empty()) {
        Section s;
        s.sheet = "DNP";
        s.heading = "Do not populate";
        s.info = {job + " - do not populate (not kitted)", basis};
        s.lines = &sb.dnp;
        Col d = desc; d.pdf_width = 200;
        Col r = refs; r.pdf_width = 268;
        Col k = pkg; k.pdf_width = 80;
        Col q = qty; q.pdf_width = 30;
        s.cols = {seq, part, type, d, mfr, mpn, k, q, r};
        for (auto& c : s.cols) if (c.head == "Type" || c.head == "MPN") c.pdf_width = 0;
        s.summary = count(sb.dnp);
        out.push_back(s);
    }
    if (!sb.unused.empty()) {
        Section s;
        s.sheet = "Not placed";
        s.heading = "In the BOM, not placed";
        s.info = {job + " - BOM part numbers that no placement on either side uses (PCB, hardware, lines whose references are not on the board)",
                  "Not part of the SMT kit: check them and return what is not needed elsewhere.", basis};
        s.lines = &sb.unused;
        Col sq = seq; sq.pdf_width = 30;
        Col pt = part; pt.pdf_width = 130;
        Col d = desc; d.pdf_width = 236;
        Col m = mfr; m.pdf_width = 100;
        Col mp = mpn; mp.pdf_width = 130;
        const Col bin{"Bin", 12, 50, Cell::Text, [](const SideBomLine& l) { return l.bin; }};
        const Col back{"Returned", 9, 44, Cell::Tick, blank};
        s.cols = {back, sq, pt, d, m, mp, bin};
        s.summary = std::to_string(sb.unused.size()) + " part number(s)";
        out.push_back(s);
    }
    return out;
}

std::string cell_text(const Col& c, const SideBomLine& l, int row) {
    return c.get ? c.get(l) : std::to_string(row);
}

bool is_number(const std::string& s, double& v) {
    if (s.empty()) return false;
    char* e = nullptr;
    v = std::strtod(s.c_str(), &e);
    return e && *e == 0;
}

} // namespace

// ------------------------------------------------------------------ xlsx --
namespace {

using sheet::Book;
using sheet::Style;
using sheet::Value;

struct Styles {
    uint32_t title, info, head, cell, cell_num, cell_wrap, unknown, unknown_wrap, both_mark;
    uint32_t sh_cell, sh_num, sh_wrap, sh_mark, tick, sh_tick;   // R36: shared-row fill, tick box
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
    const sheet::Fill blue{sheet::FillPattern::Solid, 0xFFDDEBF7, 0};
    Style sc = c; sc.fill = blue; st.sh_cell = b.styles.intern(sc);
    Style sn = n; sn.fill = blue; st.sh_num = b.styles.intern(sn);
    Style sw = w; sw.fill = blue; st.sh_wrap = b.styles.intern(sw);
    Style sm = bm; sm.fill = blue; st.sh_mark = b.styles.intern(sm);
    Style tk = n; tk.font.size = 14; tk.valign = sheet::VAlign::Center; st.tick = b.styles.intern(tk);
    Style stk = tk; stk.fill = blue; st.sh_tick = b.styles.intern(stk);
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

void list_sheet(Book& b, const Styles& st, const Section& sec, const std::string& footer) {
    const int si = b.add_sheet(sheet_name(sec.sheet));
    auto& ws = b.sheets[si];
    int r = 0;
    put(ws, r++, 0, sec.heading, st.title);
    for (auto& s : sec.info) put(ws, r++, 0, s, st.info);
    ++r;
    const int head = r;
    for (size_t c = 0; c < sec.cols.size(); ++c) put(ws, r, (int)c, sec.cols[c].head, st.head);
    ++r;
    int n = 0;
    for (auto& l : *sec.lines) {
        ++n;
        const bool sh = sec.shade_shared && l.other_side_qty > 0 && !l.unknown;
        const uint32_t cs = l.unknown ? st.unknown : sh ? st.sh_cell : st.cell, cw = l.unknown ? st.unknown_wrap : sh ? st.sh_wrap : st.cell_wrap;
        const uint32_t cn = sh ? st.sh_num : st.cell_num;
        for (size_t c = 0; c < sec.cols.size(); ++c) {
            const Col& col = sec.cols[c];
            const std::string t = cell_text(col, l, n);
            double v = 0;
            switch (col.kind) {
            case Cell::Text: put(ws, r, (int)c, t, cs); break;
            case Cell::Wrap: put(ws, r, (int)c, t, cw); break;
            case Cell::Center: put(ws, r, (int)c, t, cn); break;
            case Cell::Tick: put(ws, r, (int)c, "\xE2\x98\x90", sh ? st.sh_tick : st.tick); break;   // U+2610 ballot box
            case Cell::Num:
                if (is_number(t, v)) put_num(ws, r, (int)c, v, cn);
                else put(ws, r, (int)c, t, cn);
                break;
            case Cell::OtherQty:
                if (is_number(t, v)) put_num(ws, r, (int)c, v, sh ? st.sh_mark : st.both_mark);
                else put(ws, r, (int)c, "", cn);
                break;
            }
        }
        ++r;
    }
    put(ws, r + 1, 0, sec.summary, st.info);
    for (size_t c = 0; c < sec.cols.size(); ++c) ws.col((int)c).width = sec.cols[c].xlsx_width;
    ws.freeze_rows = head + 1;
    if (!sec.lines->empty()) ws.autofilter.range = sheet::Range(head, 0, head + (int)sec.lines->size(), (int)sec.cols.size() - 1);
    ws.print_orientation = 2;
    ws.print_fit_width = true;
    ws.print_footer = footer;
    sheet::DefinedName pt;
    pt.name = "_xlnm.Print_Titles";
    pt.scope = si;
    pt.formula = "'" + ws.name + "'!$" + std::to_string(head + 1) + ":$" + std::to_string(head + 1);
    b.names.push_back(pt);
}

} // namespace

std::vector<uint8_t> side_bom_xlsx(const SideBom& sb, const std::string& generated_at) {
    Book b;
    const Styles st = make_styles(b);
    const std::string job = sb.job.empty() ? std::string("Job") : sb.job;
    const std::string foot = "&L" + job + " - &A&RPage &P of &N";
    for (const Section& s : sections(sb, generated_at)) list_sheet(b, st, s, foot);
    b.remove_sheet(0);   // the default empty "Sheet1"
    b.active_sheet = 0;
    return io::xlsx_write(b);
}

// ------------------------------------------------------------------- pdf --
std::vector<uint8_t> side_bom_pdf(const SideBom& sb, const std::string& generated_at) {
    using io::PdfWriter;
    const double W = 792, H = 612, M = 36;            // Letter landscape, half-inch margins
    const double fs = 8, lh = 9.6, pad = 3;           // table font, line height, cell padding
    const double footer_y = H - 20, bottom = H - 44;  // last usable y for table rows (footer rule at H - 30)
    const PdfWriter::Rgb ink = PdfWriter::rgb(0xFF202020), grey = PdfWriter::rgb(0xFF5A6270), rule = PdfWriter::rgb(0xFFB0B7C3);
    const PdfWriter::Rgb head_fill = PdfWriter::rgb(0xFF2F5597), white = PdfWriter::rgb(0xFFFFFFFF);
    const PdfWriter::Rgb unknown_fill = PdfWriter::rgb(0xFFFFF2CC), stripe = PdfWriter::rgb(0xFFF3F5F8), red = PdfWriter::rgb(0xFFC00000);
    const PdfWriter::Rgb shared_fill = PdfWriter::rgb(0xFFDDEBF7);
    const std::string job = sb.job.empty() ? std::string("Job") : sb.job;

    PdfWriter pdf;
    pdf.set_info(job + " Kit List by Side", "PCB Plotter");
    std::vector<std::string> page_section;   // footer label per page, filled in after layout

    for (const Section& sec : sections(sb, generated_at)) {
        std::vector<Col> cols;
        for (auto& c : sec.cols) if (c.pdf_width > 0) cols.push_back(c);
        double tw = 0;
        for (auto& c : cols) tw += c.pdf_width;
        const double scale = tw > W - 2 * M ? (W - 2 * M) / tw : 1.0;
        for (auto& c : cols) c.pdf_width *= scale;

        double y = 0;
        auto header_row = [&]() {
            double hh = 0;
            std::vector<std::vector<std::string>> hl;
            for (auto& c : cols) { hl.push_back(PdfWriter::wrap(c.head, c.pdf_width - 2 * pad, fs, true)); hh = std::max(hh, hl.back().size() * lh); }
            hh += 2 * pad;
            pdf.fill_rect(M, y, W - 2 * M, hh, head_fill);
            double x = M;
            for (size_t i = 0; i < cols.size(); ++i) {
                for (size_t k = 0; k < hl[i].size(); ++k) pdf.text(x + pad, y + pad + fs + k * lh, fs, true, hl[i][k], white);
                x += cols[i].pdf_width;
            }
            y += hh;
        };
        auto new_page = [&](bool first) {
            pdf.begin_page(W, H);
            page_section.push_back(sec.sheet);
            y = M;
            if (first) {
                pdf.text(M, y + 14, 16, true, sec.heading, ink);
                y += 22;
                for (auto& s : sec.info) {
                    for (auto& ln : PdfWriter::wrap(s, W - 2 * M, 9, false)) { pdf.text(M, y + 9, 9, false, ln, grey); y += 11.5; }
                }
                y += 6;
            } else {
                pdf.text(M, y + 10, 10, true, sec.heading + " (continued)", ink);
                y += 16;
            }
            header_row();
        };
        new_page(true);
        int n = 0;
        for (auto& l : *sec.lines) {
            ++n;
            std::vector<std::vector<std::string>> cl;
            size_t rows = 1;
            for (auto& c : cols) {
                const std::string t = cell_text(c, l, n);
                cl.push_back(c.kind == Cell::Tick ? std::vector<std::string>{""} : PdfWriter::wrap(t, c.pdf_width - 2 * pad, fs, c.kind == Cell::OtherQty));
                rows = std::max(rows, cl.back().size());
            }
            const double rh = rows * lh + 2 * pad;
            if (y + rh > bottom) new_page(false);
            if (l.unknown) pdf.fill_rect(M, y, W - 2 * M, rh, unknown_fill);
            else if (sec.shade_shared && l.other_side_qty > 0) pdf.fill_rect(M, y, W - 2 * M, rh, shared_fill);
            else if (n % 2 == 0) pdf.fill_rect(M, y, W - 2 * M, rh, stripe);
            double x = M;
            for (size_t i = 0; i < cols.size(); ++i) {
                const Col& c = cols[i];
                if (c.kind == Cell::Tick) {
                    const double b = 8;
                    pdf.stroke_rect(x + (c.pdf_width - b) / 2, y + pad + 1, b, b, 0.7, ink);
                } else {
                    for (size_t k = 0; k < cl[i].size(); ++k) {
                        const std::string& t = cl[i][k];
                        const bool centre = c.kind == Cell::Num || c.kind == Cell::Center || c.kind == Cell::OtherQty;
                        const bool bold = c.kind == Cell::OtherQty;
                        const double tx = centre ? x + (c.pdf_width - PdfWriter::text_width(t, fs, bold)) / 2 : x + pad;
                        pdf.text(tx, y + pad + fs + k * lh, fs, bold, t, bold ? red : ink);
                    }
                }
                x += c.pdf_width;
                pdf.line(x, y, x, y + rh, 0.4, rule);
            }
            pdf.line(M, y, M, y + rh, 0.4, rule);
            pdf.line(M, y + rh, W - M, y + rh, 0.4, rule);
            y += rh;
        }
        if (sec.lines->empty()) {
            pdf.text(M + pad, y + pad + fs, fs, false, "(none)", grey);
            y += lh + 2 * pad;
        }
        if (y + 14 > bottom) new_page(false);
        pdf.text(M, y + 12, 9, false, sec.summary, grey);
    }

    // footers now that the page count is known (same "Job - sheet ... Page n of N" as the workbook)
    const int total = pdf.page_count();
    for (int i = 0; i < total; ++i) {
        pdf.set_page(i);
        pdf.line(M, footer_y - 10, W - M, footer_y - 10, 0.4, rule);
        pdf.text(M, footer_y, 8, false, job + " - " + page_section[(size_t)i], grey);
        const std::string pg = "Page " + std::to_string(i + 1) + " of " + std::to_string(total);
        pdf.text(W - M - PdfWriter::text_width(pg, 8, false), footer_y, 8, false, pg, grey);
    }
    return pdf.finish();
}

std::string side_bom_csv(const SideBom& sb) {
    auto q = [](const std::string& x) {
        if (x.find_first_of(",\"\r\n") == std::string::npos) return x;
        std::string r = "\"";
        for (char c : x) { if (c == '"') r += '"'; r += c; }
        return r + "\"";
    };
    std::string o = "Side,Seq,Part number,Type,Description,Manufacturer,MPN,Package,Qty,References,Other side\r\n";
    for (auto& g : sb.sides)
        for (auto& l : g.lines)
            o += q(g.title()) + "," + q(l.seq) + "," + q(l.part) + "," + (l.through_hole ? "TH" : "SMT") + "," + q(l.description) + "," + q(l.manufacturer) + "," +
                 q(l.manf_pn) + "," + q(l.package) + "," + std::to_string(l.refs.size()) + "," + q(sheet::compress_refs(l.refs, " ")) + "," +
                 (l.other_side_qty ? std::to_string(l.other_side_qty) : "") + "\r\n";
    for (auto& l : sb.dnp)
        o += "DNP," + q(l.seq) + "," + q(l.part) + ",," + q(l.description) + ",,," + q(l.package) + "," + std::to_string(l.refs.size()) + "," +
             q(sheet::compress_refs(l.refs, " ")) + ",\r\n";
    for (auto& l : sb.unused)
        o += "Not placed," + q(l.seq) + "," + q(l.part) + ",," + q(l.description) + "," + q(l.manufacturer) + "," + q(l.manf_pn) + "," + q(l.package) + ",0,,\r\n";
    return o;
}

} // namespace pcbp
