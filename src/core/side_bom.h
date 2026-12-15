// ============================================================================
// side_bom.h — R28: kitting BOM split by manufacturing side.
//
// Kitting wants "parts for Side 1" and "parts for Side 2" in two bins before the machine programs
// exist. As soon as a CAD file (ODB++ / IPC / Allegro...) is imported the placements land on their
// side's layer (Project::assign_by_side) and, after the BOM import, carry part numbers; this builds
// the per-side part list from that, with no program generation involved.
//
// Side order: a linked layer pair (Side 1 = run first), else the first two placement layers in model
// order, else the physical side (Top = Side 1). Placements on any other / no layer follow their
// physical side. Fiducials and holes are not parts. Every part of a side is on its sheet, SMT and
// through-hole alike (Type column: SMT / TH). BOM DNP references go to their own list;
// placements with no part number are listed as "???" lines (one per package) so nothing is lost.
//
// R35: the BOM sequence (Line Item: M1 jmmJobMaterialID) is shown as "Seq" and every list is sorted by
// it, because kits are bagged in BOM order; lines without one follow by part number. "Not placed" lists
// the BOM part numbers that no placement uses (PCB, hardware, lines whose references are not on the
// board): what can go back from the kit. PDF output as well as .xlsx / .csv.
// ============================================================================
#pragma once
#include "project.h"
#include <cstdint>
#include <string>
#include <vector>

namespace pcbp {

struct SideBomLine {
    std::string part;              // part number, "???" (no part number) or "DNP"
    std::string seq;               // BOM sequence / line item ("" = none)
    std::string bin;               // stock bin from the BOM
    std::string description, manufacturer, manf_pn, package;
    std::vector<std::string> refs; // natural order
    int other_side_qty = 0;        // same part on the other side (0 = this side only)
    bool unknown = false;          // no part number
    bool through_hole = false;     // drilled package (shown as Type "TH"; kitting separates by hand)
};

struct SideBomGroup {
    int seq = 1;                   // 1 = Side 1
    Side physical = Side::Top;
    std::string layer;             // export layer name ("" = by physical side)
    std::vector<SideBomLine> lines;
    int placements = 0;
    std::string title() const;     // "Side 1 (Top)"
};

struct SideBom {
    std::string job;               // Project name / assembly number / PCB id
    std::vector<SideBomGroup> sides;   // always 2: Side 1, Side 2
    std::vector<SideBomLine> dnp;      // per part, refs from both sides (other_side_qty unused)
    std::vector<SideBomLine> both;     // parts that are on both sides (qty = Side 1 + Side 2 refs)
    std::vector<SideBomLine> unused;   // BOM part numbers no placement uses (refs empty)
    bool has_seq = false;              // some line carries a BOM sequence
    int mech_skipped = 0;              // drilled placements with no part number (mounting holes...): not listed
    int pads_skipped = 0;              // R36: one-pad placements with no part number (test points, fiducials): not listed
    std::string basis;             // how the sides were decided (shown on the sheets)
    int unknown_refs = 0;          // placements without a part number
};

SideBom build_side_bom(const Project& p);

// Formatted workbook: "Side 1 (..)", "Side 2 (..)", "Both sides", "DNP" sheets; header block, borders,
// frozen header, filter, "Kitted" tick column, landscape fit-to-width print setup and page footer.
std::vector<uint8_t> side_bom_xlsx(const SideBom& b, const std::string& generated_at);

// Printable PDF (Letter landscape): one section per sheet of the workbook, header row repeated on every
// page, a box to tick per line, "Job - section  Page n of N" footer.
std::vector<uint8_t> side_bom_pdf(const SideBom& b, const std::string& generated_at);

// Plain CSV of both sides (Side, Seq, Part, Description, Manufacturer, MPN, Package, Qty, References, Other side),
// then the DNP and Not placed lines.
std::string side_bom_csv(const SideBom& b);

} // namespace pcbp
