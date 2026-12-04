#pragma once
// ============================================================================
// placement_verify.h — Verify Placements: check every placement against the
// pads of the Gerber artwork (portable, no UI).
//
// The Gerber is the reference; placements (CAD / XY / machine program / hand
// built) say what each part is and roughly where to look.
//
//   1. vote_alignment()   plot -> Gerber transform by majority vote: every
//                         placement votes for the offsets that put it on a pad
//                         or between two pads; moved parts are outliers and do
//                         not bias the result (0/90/180/270, optional mirror).
//   2. verify_placements() for every placement instance with package pads,
//                         search the package pad pattern near its expected
//                         position (0/90/180/270 about the centroid). Pads may
//                         be shared: alternate / overlapping footprints (an
//                         SOT-23 inside a DPAK land) are both found.
//   3. results: OK, Shifted, Rotated, Partial, NotFound, NoPackage; plus
//      alternate-footprint groups, double-fitted groups and unclaimed pad
//      groups (artwork with no placement: added in this revision?).
//   4. snap_to_gerber() moves a placement onto its located pads (plot coords;
//      Component::cad_pos keeps the source position).
//
// Coordinates: plot = project coordinates; Gerber world = layer transforms
// applied. T maps plot -> Gerber world (identity once the Gerbers are moved
// onto the plot).
// ============================================================================
#include "project.h"
#include <string>
#include <vector>

namespace pcbp {

struct VoteAlignment {
    bool ok = false;
    Xform T;                    // plot -> Gerber world
    double rot = 0;             // 0/90/180/270
    bool mirror = false;
    Vec2 offset;                // translation part (mm)
    int votes = 0;              // placements agreeing (within 0.15 mm)
    int voters = 0;             // placements that voted
    std::string describe() const;
};
// pads: Gerber pads in world coordinates (both sides). try_mirror: also mirrored plots.
VoteAlignment vote_alignment(const Project& prj, const std::vector<Pad>& pads, bool try_mirror = false);

enum class VerifyStatus : uint8_t { OK, Shifted, Rotated, Partial, NotFound, NoPackage };
const char* verify_status_name(VerifyStatus s);

struct VerifyOptions {
    double search = 3.0;        // mm, how far from the expected position a part is looked for
    double ok_tol = 0.10;       // mm, offset still counted as OK
    double pad_tol = 0.15;      // mm minimum pad-centre tolerance (else 30% of the pad's short side)
    double size_tol = 0.20;     // relative pad size tolerance (plus 0.1 mm)
    bool check_size = true;
    double alt_overlap = 0.25;  // alternate footprints: pad-extent overlap >= this fraction of the smaller
};

struct VerifyResult {
    int comp = -1, image = 0;
    VerifyStatus status = VerifyStatus::NotFound;
    Vec2 expected;              // expected centroid (Gerber world)
    Vec2 found;                 // located centroid (Gerber world) = expected + offset rotated pattern
    Vec2 offset;                // found - expected (world)
    double drot = 0;            // 0/90/180/270: located pattern turned this much (CCW) from the expected
    int matched = 0, total = 0; // package pads found / package pads
    double rms = 0;             // mm, pad residual after the offset
    std::vector<int> pads;      // matched Gerber pad indices (into the pads given)
    int alt_group = -1;         // index into VerifyReport::alt_groups (-1 none)
    bool snapped = false;       // set by the UI after snap_to_gerber
    bool bottom = false;        // bottom-side placement: pads index the bottom pad list
    double dist() const { return std::hypot(offset.x, offset.y); }
};

struct UnclaimedGroup {
    std::vector<int> pads;      // Gerber pad indices
    BBox box;                   // world
    Vec2 centre;
    std::string near_ref;       // nearest placement not found / partial within 10 mm ("" none)
    bool bottom = false;        // pads index the bottom pad list
};

struct AltGroup {
    std::vector<int> comps;     // comp indices sharing one land (same side)
    int fitted = 0;             // comps with a part number and not DNP
    bool double_fitted() const { return fitted > 1; }
};

struct VerifyReport {
    std::vector<VerifyResult> results;          // one per placement instance (fiducials excluded)
    std::vector<UnclaimedGroup> unclaimed;
    std::vector<AltGroup> alt_groups;
    int n[6] = {0, 0, 0, 0, 0, 0};             // count per VerifyStatus
    int verifiable = 0;                         // results with package pads
    double match_pct() const { return verifiable ? 100.0 * n[0] / verifiable : 0; }      // OK
    double located_pct() const { return verifiable ? 100.0 * (n[0] + n[1] + n[2]) / verifiable : 0; }
    std::string summary() const;
};

// Alternate / overlapping footprints from package geometry (no Gerber needed): placements of one side
// whose pad extents overlap by >= overlap of the smaller one. Used by Verify and by the Validation check.
std::vector<AltGroup> find_alternate_footprints(const Project& prj, double overlap = 0.25);

// Top placements are searched in top_pads, bottom placements in bottom_pads (both Gerber world, top view).
VerifyReport verify_placements(const Project& prj, const std::vector<Pad>& top_pads, const std::vector<Pad>& bottom_pads,
                               const Xform& T, const VerifyOptions& opt = {});

// Moves the placement of r onto its located pads: position (and rotation by r.drot). T as in verify.
// Panel instances: the root placement moves so that instance r.image lands on the pads.
bool snap_to_gerber(Project& prj, const VerifyResult& r, const Xform& T);
// Moves comp so that its instance `image` centroid is at world point w (rotation unchanged).
bool move_instance_to(Project& prj, int comp, int image, Vec2 w, const Xform& T);

// CSV report (one row per result, unclaimed groups and alternate groups after it).
std::string verify_report_csv(const Project& prj, const VerifyReport& r, const std::string& header_note);

} // namespace pcbp
