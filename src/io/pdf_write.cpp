// ============================================================================
// pdf_write.cpp — R35: minimal PDF writer (see pdf_write.h).
// ============================================================================
#include "pdf_write.h"
#include <cstdio>

namespace pcbp::io {

namespace {

// Advance widths (1/1000 em) of the standard Helvetica / Helvetica-Bold metrics for WinAnsi codes 32..255.
static const uint16_t kReg[224] = {
    278,278,355,556,556,889,667,191,333,333,389,584,278,333,278,278,
    556,556,556,556,556,556,556,556,556,556,278,278,584,584,584,556,
    1015,667,667,722,722,667,611,778,722,278,500,667,556,833,722,778,
    667,778,722,667,611,722,667,944,667,667,611,278,278,278,469,556,
    333,556,556,500,556,556,278,556,556,222,222,500,222,833,556,556,
    556,556,333,500,278,556,500,722,500,500,500,334,260,334,584,761,
    556,0,222,556,333,1000,556,556,333,1000,667,333,1000,0,611,0,
    0,222,222,333,333,350,556,1000,333,1000,500,333,944,0,500,667,
    278,333,556,556,556,556,260,556,333,737,370,556,584,333,737,333,
    400,584,333,333,333,556,537,278,333,333,365,556,834,834,834,611,
    667,667,667,667,667,667,1000,722,667,667,667,667,278,278,278,278,
    722,722,778,778,778,778,778,584,778,722,722,722,722,667,667,611,
    556,556,556,556,556,556,889,500,556,556,556,556,278,278,278,278,
    556,556,556,556,556,556,556,584,611,556,556,556,556,500,556,500,
};
static const uint16_t kBold[224] = {
    278,333,474,556,556,889,722,238,333,333,389,584,278,333,278,278,
    556,556,556,556,556,556,556,556,556,556,333,333,584,584,584,611,
    975,722,722,722,722,667,611,778,722,278,556,722,611,833,722,778,
    667,778,722,667,611,722,667,944,667,667,611,333,278,333,584,556,
    333,556,611,556,611,556,333,611,611,278,278,556,278,889,611,611,
    611,611,389,556,333,611,556,778,556,556,500,389,280,389,584,761,
    556,0,278,556,500,1000,556,556,333,1000,667,333,1000,0,611,0,
    0,278,278,500,500,350,556,1000,333,1000,556,333,944,0,500,667,
    278,333,556,556,556,556,280,556,333,737,370,556,584,333,737,333,
    400,584,333,333,333,611,556,278,333,333,365,556,834,834,834,611,
    722,722,722,722,722,722,1000,722,667,667,667,667,278,278,278,278,
    722,722,778,778,778,778,778,584,778,722,722,722,722,667,667,611,
    556,556,556,556,556,556,889,556,556,556,556,556,278,278,278,278,
    611,611,611,611,611,611,611,584,611,611,611,611,611,556,611,556,
};

uint32_t next_cp(const std::string& s, size_t& i) {
    const unsigned char c = (unsigned char)s[i++];
    if (c < 0x80) return c;
    int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    uint32_t cp = n == 3 ? c & 7 : n == 2 ? c & 15 : n == 1 ? c & 31 : '?';
    for (; n > 0 && i < s.size() && ((unsigned char)s[i] & 0xC0) == 0x80; --n) cp = (cp << 6) | ((unsigned char)s[i++] & 63);
    return n ? (uint32_t)'?' : cp;
}

std::string num(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.2f", v);
    std::string s = b;
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s == "-0" ? "0" : s;
}

std::string color(const PdfWriter::Rgb& c, bool stroke) {
    return num(c.r) + " " + num(c.g) + " " + num(c.b) + (stroke ? " RG\n" : " rg\n");
}

std::string pdf_string(const std::string& winansi) {
    std::string o = "(";
    for (unsigned char c : winansi) {
        if (c == '(' || c == ')' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 32) o += ' ';
        else o += (char)c;
    }
    return o + ")";
}

} // namespace

std::string PdfWriter::to_winansi(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size();) {
        const uint32_t cp = next_cp(s, i);
        if (cp < 0x80) { o += (char)cp; continue; }
        if (cp >= 0xA0 && cp <= 0xFF) { o += (char)cp; continue; }
        switch (cp) {
        case 0x20AC: o += '\x80'; break;
        case 0x2026: o += '\x85'; break;
        case 0x2018: o += '\x91'; break;
        case 0x2019: o += '\x92'; break;
        case 0x201C: o += '\x93'; break;
        case 0x201D: o += '\x94'; break;
        case 0x2022: o += '\x95'; break;
        case 0x2013: o += '\x96'; break;
        case 0x2014: o += '\x97'; break;
        case 0x2122: o += '\x99'; break;
        case 0x03A9: case 0x2126: o += "Ohm"; break;
        case 0x03BC: o += '\xB5'; break;   // micro
        default: o += '?';
        }
    }
    return o;
}

double PdfWriter::text_width(const std::string& utf8, double size, bool bold) {
    const std::string w = to_winansi(utf8);
    const uint16_t* t = bold ? kBold : kReg;
    double sum = 0;
    for (unsigned char c : w) sum += c >= 32 ? (t[c - 32] ? t[c - 32] : 556) : 278;
    return sum * size / 1000.0;
}

std::vector<std::string> PdfWriter::wrap(const std::string& s, double width, double size, bool bold) {
    std::vector<std::string> out;
    // tokens: words with their trailing break character (space dropped at a line end, comma kept)
    std::vector<std::string> tok;
    std::string cur;
    for (char ch : s) {
        if (ch == '\n') { tok.push_back(cur); tok.push_back("\n"); cur.clear(); continue; }
        cur += ch;
        if (ch == ' ' || ch == ',') { tok.push_back(cur); cur.clear(); }
    }
    if (!cur.empty()) tok.push_back(cur);
    std::string line;
    auto flush = [&]() {
        while (!line.empty() && line.back() == ' ') line.pop_back();
        out.push_back(line);
        line.clear();
    };
    auto hard_break = [&](const std::string& t) {   // a word wider than the column: break inside it, return the rest
        std::string piece;
        for (size_t i = 0; i < t.size();) {
            size_t j = i;
            next_cp(t, j);
            const std::string ch = t.substr(i, j - i);
            if (!piece.empty() && text_width(piece + ch, size, bold) > width) { out.push_back(piece); piece.clear(); }
            piece += ch;
            i = j;
        }
        return piece;
    };
    for (const std::string& t : tok) {
        if (t == "\n") { flush(); continue; }
        if (text_width(line + t, size, bold) <= width || line.empty()) {
            if (line.empty() && text_width(t, size, bold) > width) {
                line = hard_break(t);
            } else {
                line += t;
            }
        } else {
            flush();
            if (text_width(t, size, bold) > width) {
                line = hard_break(t);
            } else {
                line = t;
            }
        }
    }
    if (!line.empty() || out.empty()) flush();
    return out;
}

PdfWriter::Page& PdfWriter::cur() {
    if (pages_.empty()) begin_page(792, 612);
    return pages_[(size_t)cur_];
}

void PdfWriter::begin_page(double w, double h) {
    Page p;
    p.w = w;
    p.h = h;
    pages_.push_back(p);
    cur_ = (int)pages_.size() - 1;
}

void PdfWriter::set_page(int index) {
    if (index >= 0 && index < (int)pages_.size()) cur_ = index;
}

void PdfWriter::text(double x, double baseline, double size, bool bold, const std::string& utf8, Rgb c) {
    Page& p = cur();
    p.content += color(c, false) + "BT /" + std::string(bold ? "F2 " : "F1 ") + num(size) + " Tf " + num(x) + " " + num(p.h - baseline) + " Td " +
                 pdf_string(to_winansi(utf8)) + " Tj ET\n";
}

void PdfWriter::line(double x1, double y1, double x2, double y2, double width, Rgb c) {
    Page& p = cur();
    p.content += color(c, true) + num(width) + " w " + num(x1) + " " + num(p.h - y1) + " m " + num(x2) + " " + num(p.h - y2) + " l S\n";
}

void PdfWriter::fill_rect(double x, double y, double w, double h, Rgb c) {
    Page& p = cur();
    p.content += color(c, false) + num(x) + " " + num(p.h - y - h) + " " + num(w) + " " + num(h) + " re f\n";
}

void PdfWriter::stroke_rect(double x, double y, double w, double h, double width, Rgb c) {
    Page& p = cur();
    p.content += color(c, true) + num(width) + " w " + num(x) + " " + num(p.h - y - h) + " " + num(w) + " " + num(h) + " re S\n";
}

std::vector<uint8_t> PdfWriter::finish() {
    if (pages_.empty()) begin_page(792, 612);
    // objects: 1 catalog, 2 pages, 3 F1, 4 F2, 5 info, then per page: page, content
    std::vector<std::string> obj;
    std::string kids;
    const int first = 6;
    for (size_t i = 0; i < pages_.size(); ++i) kids += std::to_string(first + 2 * (int)i) + " 0 R ";
    obj.push_back("<< /Type /Catalog /Pages 2 0 R >>");
    obj.push_back("<< /Type /Pages /Kids [" + kids + "] /Count " + std::to_string(pages_.size()) + " >>");
    obj.push_back("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>");
    obj.push_back("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold /Encoding /WinAnsiEncoding >>");
    obj.push_back("<< /Title " + pdf_string(to_winansi(title_)) + " /Creator " + pdf_string(to_winansi(creator_)) + " /Producer (PCB Plotter) >>");
    for (size_t i = 0; i < pages_.size(); ++i) {
        const Page& p = pages_[i];
        obj.push_back("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " + num(p.w) + " " + num(p.h) + "] /Resources << /Font << /F1 3 0 R /F2 4 0 R >> >> /Contents " +
                      std::to_string(first + 2 * (int)i + 1) + " 0 R >>");
        obj.push_back("<< /Length " + std::to_string(p.content.size()) + " >>\nstream\n" + p.content + "endstream");
    }
    std::string f = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n";
    std::vector<size_t> off;
    for (size_t i = 0; i < obj.size(); ++i) {
        off.push_back(f.size());
        f += std::to_string(i + 1) + " 0 obj\n" + obj[i] + "\nendobj\n";
    }
    const size_t xref = f.size();
    f += "xref\n0 " + std::to_string(obj.size() + 1) + "\n0000000000 65535 f \n";
    for (size_t o : off) {
        char b[24];
        std::snprintf(b, sizeof b, "%010zu 00000 n \n", o);
        f += b;
    }
    f += "trailer\n<< /Size " + std::to_string(obj.size() + 1) + " /Root 1 0 R /Info 5 0 R >>\nstartxref\n" + std::to_string(xref) + "\n%%EOF\n";
    return std::vector<uint8_t>(f.begin(), f.end());
}

} // namespace pcbp::io
