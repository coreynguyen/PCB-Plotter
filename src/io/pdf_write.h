// ============================================================================
// pdf_write.h — R35: minimal PDF writer for printable reports (deps-free).
//
// PDF 1.4, standard Type 1 fonts Helvetica / Helvetica-Bold (WinAnsiEncoding, not embedded: every
// PDF reader has them), text, lines and filled / stroked rectangles. Coordinates are points
// (1/72 inch) from the TOP-LEFT of the page; y grows downward. Text y is the baseline.
// UTF-8 input is mapped to WinAnsi (Latin-1 plus the cp1252 punctuation); anything else prints as
// '?', except Greek capital omega, which prints as "Ohm".
// ============================================================================
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace pcbp::io {

struct PdfRgb { float r = 0, g = 0, b = 0; };

class PdfWriter {
public:
    using Rgb = PdfRgb;
    static Rgb rgb(uint32_t argb) { return {((argb >> 16) & 255) / 255.f, ((argb >> 8) & 255) / 255.f, (argb & 255) / 255.f}; }

    void set_info(const std::string& title, const std::string& creator) { title_ = title; creator_ = creator; }
    void begin_page(double width_pt, double height_pt);   // Letter landscape = 792 x 612
    void set_page(int index);                             // draw on an earlier page again (footers once the count is known)
    void text(double x, double baseline, double size, bool bold, const std::string& utf8, Rgb c = {});
    void line(double x1, double y1, double x2, double y2, double width, Rgb c = {});
    void fill_rect(double x, double y, double w, double h, Rgb c);
    void stroke_rect(double x, double y, double w, double h, double width, Rgb c = {});
    std::vector<uint8_t> finish();                         // the whole file
    int page_count() const { return (int)pages_.size(); }

    static double text_width(const std::string& utf8, double size, bool bold);
    // Greedy word wrap to `width` (breaks at spaces, after commas, and inside a word that does not fit).
    static std::vector<std::string> wrap(const std::string& utf8, double width, double size, bool bold);
    static std::string to_winansi(const std::string& utf8);

private:
    struct Page { double w = 0, h = 0; std::string content; };
    std::vector<Page> pages_;
    std::string title_, creator_;
    int cur_ = -1;
    Page& cur();
};

} // namespace pcbp::io
