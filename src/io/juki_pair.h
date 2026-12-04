// ============================================================================
// juki_pair.h — R28: two-sided machine-program pairs ("<job> [Side 1].h8h" + "<job> [Side 2].h8h",
// "[SIDE1]"/"[SIDE2]", "Side 1"/"Side 2", "Top"/"Bottom"...) loaded as ONE project: Side 1 program on
// layer "SMD Side 1", Side 2 on "SMD Side 2", the two layers linked. The program's component names are
// the part numbers, so the kit list by side (core/side_bom) works without CAD or BOM.
// ============================================================================
#pragma once
#include "core/project.h"
#include <string>

namespace pcbp::juki {

// The other side's program next to `path` (same folder, same extension, side token swapped,
// case-insensitive). "" when none. *this_side = 1 or 2 (which side `path` is) when found.
std::string find_side_partner(const std::string& path, int* this_side = nullptr);

struct PairResult {
    int side1_placements = 0, side2_placements = 0;
    std::vector<std::string> warnings;
};

// Imports `side1` and `side2` (machine programs) into a new project `out`.
bool import_program_pair(const std::string& side1, const std::string& side2, Project& out, PairResult& res, std::string& err);

} // namespace pcbp::juki
