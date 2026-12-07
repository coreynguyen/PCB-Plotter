#pragma once
// ============================================================================
// package_resolve.h — R16b centroid -> package pipeline (REVIEW_V15 §1, §2).
//
// A centroid-only import gives placements that name a package but carry no
// graphics. Every package name used by a placement gets an entry in
// Project::packages (an empty placeholder when nothing is known) so it shows
// in the Packages tab as "Unresolved / no graphics". It is resolved by the
// user: exact library match (case-insensitive), a template, a library
// package, or pads selected on the Gerbers (wizard). Suggestions from known
// families are suggestions only; nothing is generated without the user.
// Graphics are stored once per package, so an assignment applies to every
// placement that uses the package name.
// ============================================================================
#include "project.h"
#include <map>
#include <string>
#include <vector>

namespace pcbp {

// true when the package has graphics (pads or body artwork). Used by export validation.
bool package_resolved(const Package& p);
// Placement-level: false when the component names no package, the name has no entry, or it is unresolved.
// Fiducials / non-components are always resolved.
bool placement_package_resolved(const Project& prj, const Component& c);

// Unique package names referenced by component placements (natural order).
std::vector<std::string> referenced_packages(const Project& prj);
// Adds an empty placeholder package for every referenced name that has no entry. Returns the count added.
int ensure_package_entries(Project& prj);
// Referenced packages that are missing or unresolved (natural order).
std::vector<std::string> unresolved_packages(const Project& prj);
int placements_using(const Project& prj, const std::string& pkg);

// Case-insensitive exact name match (trimmed). nullptr = none.
const Package* library_exact_match(const std::map<std::string, Package>& lib, const std::string& name);

// Suggestion for an unresolved name. Never applied automatically.
struct PkgSuggestion {
    enum Kind { Library, Template } kind = Template;
    std::string name;       // Library: library package name
    std::string tpl;        // Template: template id (chip, melf, sod, sot23, sot223, sot89, soic, qfp, qfn, bga, plcc, dip, header, radial, axial, xtal4)
    std::string preset;     // Template: preset label of that template ("" = defaults)
    std::map<std::string, double> params;   // Template: parameters guessed from the name (e.g. pin count)
    std::string why;
    int score = 0;          // higher = better
};
// Library entries with the same package_key() (package_name.h) or the exact name, and template families
// recognised from the name. Sorted best first.
std::vector<PkgSuggestion> suggest_packages(const std::string& name, const std::map<std::string, Package>* lib);

// Replaces the graphics of package `name` with `src` (pads, body, flags, polarity marker), keeping the name,
// the tape orientation and the description when src has none. Creates the entry if missing. The polarity
// default is applied once (specs/POLARITY.md). Returns the number of placements using the package.
int assign_package_geometry(Project& prj, const std::string& name, const Package& src, const std::string& how);

// Builds a package from pads given in board coordinates (Pad::pos board mm, w/h along board X/Y, Pad::rot board deg)
// relative to the placement centroid and rotation: local = comp_xform(c)^-1 * board (de-rotated, bottom side
// un-mirrored). Pins are numbered counter-clockwise from pin 1 (left-most pad, then lowest; 2 pads: left).
Package package_from_board_pads(const std::vector<Pad>& board, const Component& c);

// ---- R17a (REVIEW_V16 §2): automatic resolution + report ----
// Built-in templates applied without asking (standard land patterns, verify in the Packages tab):
// chip resistors / capacitors 0201..2512 (package_key, e.g. "R_0603", "C0805", "RESC1608X55N") and
// SOT-23 (3 leads). Pad sizes are IPC-7351 nominal-density values; package 0 deg = pin 1 left.
bool builtin_template_package(const std::string& name, Package& out, std::string* why = nullptr);
struct PkgResolveEntry {
    std::string name;
    std::string how;            // "library", "project:<other package>", "template:chip", "template:sot23", "gerber", "" = unresolved
    std::string detail;         // human text
    int placements = 0;
    bool resolved = false;
    bool changed = false;       // resolved by this call
};
struct PkgResolveReport {
    std::vector<PkgResolveEntry> entries;   // every referenced package, natural order
    int resolved = 0, unresolved = 0, changed = 0;
    std::string summary() const;            // "6 of 7 packages resolved (3 now: ...); unresolved: SOIC-8 (2 placements)"
};
// Fills every unresolved referenced package, in this order: library entry with the same name; a resolved
// project package with an equivalent name (package_key); a library package with an equivalent name;
// a built-in template (when `templates`). Creates placeholder entries first. Never overwrites graphics.
PkgResolveReport auto_resolve_packages(Project& prj, const std::map<std::string, Package>* lib, bool templates = true);
PkgResolveReport package_report(const Project& prj);   // status only, nothing changes
// Pad bounding-box centre of a package (package coords): 0,0 when the placement centroid is the pad centre.
Vec2 package_pad_centre(const Package& p);

// ---- Packages from Gerber pads at every centroid (centroid-only imports: Quad .100, plain XY) ----
// Every pad of a side's paste / copper layer is given to the nearest placement centroid of that side
// (all placements claim pads, so neighbours split them). A group is accepted when its pad bounding-box
// centre is on the centroid (<= max(centre_tol, centre_frac * group size)); otherwise pads without a
// point-symmetric partner are released to the next-nearest placement and the groups are re-checked.
// Targets: placements with no package name, and (include_unresolved) placements of unresolved packages.
// Packages are built relative to each placement's centroid and rotation (package_from_board_pads) and
// equal patterns share one package. Empty names get "GBR_<n>P_<W>x<H>[_k]"; an unresolved name keeps its
// name when one pattern covers >= 80% of its built placements (the rest get GBR names), else every
// placement of it gets a GBR name. Never touches resolved packages. Pads in board mm (see above).
struct CentroidPadOptions {
    double reach = 15.0;            // mm, a pad farther than this from every centroid is ignored
    double centre_tol = 0.25;       // mm
    double centre_frac = 0.2;       // of max(group width, height)
    bool include_unresolved = true;
};
struct CentroidPadReport {
    int targets = 0, built = 0, packages = 0, renamed = 0;
    std::vector<std::string> no_pads;       // refs with no pad on their side's layer (through-hole on paste ...)
    std::vector<std::string> off_centre;    // refs whose pads are not centred on the centroid (box them by hand)
    std::vector<std::string> created;       // package names created / filled
    std::string summary() const;
};
int centroid_pad_targets(const Project& prj, bool include_unresolved = true);   // placements the build would try
CentroidPadReport build_packages_at_centroids(Project& prj, const std::vector<Pad>& top_pads,
                                              const std::vector<Pad>& bottom_pads, const CentroidPadOptions& opt = {});

// (R31: duplicate shapes are found / merged with pkg_similar / pkg_merge, core/package_edit.h:
// origin-normalised, tolerance-aware, the placements keep their pads where they are.)

// Shape metrics for the Shapes tab (QA §7): pads in package coordinates.
struct ShapeMetrics {
    int pads = 0;
    double w = 0, h = 0;          // overall pad extent
    Vec2 pad_centre;              // pad-group centre in package coords (= origin offset of the centroid)
    double pitch = 0;             // smallest pad centre distance (0 with < 2 pads)
    std::vector<std::pair<double, double>> sizes;   // distinct pad sizes (w, h)
    int uses = 0;
    std::vector<std::string> refs;
};
ShapeMetrics shape_metrics(const Project& prj, const std::string& name);

// ---- R31: Teach Shapes item list (QA §5): every shape a placement names, with its state, in work order:
// to do, auto-detected (lowest confidence first), skipped, taught, ready (library / CAD / template).
enum class TeachState : uint8_t { ToDo, Auto, Skipped, Taught, Ready };
const char* teach_state_name(TeachState s);
struct TeachItem { std::string pkg; TeachState st = TeachState::ToDo; int uses = 0; double conf = 0; };
std::vector<TeachItem> teach_items(const Project& prj);
bool teach_open(TeachState s);   // still needs the operator: to do, auto (not reviewed), skipped
int unnamed_placements(const Project& prj);   // placements with no shape name (need Auto from pads first)
// Every placement without a shape name gets its own placeholder "GBR_<ref>" (teach them one by one).
int name_by_reference(Project& prj);

// ---- R32: per-placement teaching (wave 2): Suggest -> Review -> Confirm -> Match -> Continue ----
// Unresolved: no shape. Suggested: a shape from the old automatic build (not yet confirmed). Confirmed: the
// operator taught / accepted this placement. Matched: uses a confirmed shape (same name, or geometry match).
// Ready: a shape from CAD / library / template. Suggestions themselves are never stored in the project.
enum class PlaceState : uint8_t { Unresolved, Suggested, Confirmed, Matched, Ready };
PlaceState placement_teach_state(const Project& prj, const Component& c);
inline bool place_resolved(PlaceState s) { return s == PlaceState::Confirmed || s == PlaceState::Matched || s == PlaceState::Ready; }
struct TeachCounts { int total = 0, resolved = 0, remaining = 0, confirmed_shapes = 0; };
TeachCounts teach_counts(const Project& prj);
// Candidate pads per placement (comp index -> board pads), nothing committed. Only centred groups of a
// placement that does not share its spot with another one. Pads in board mm per side.
std::map<int, std::vector<Pad>> suggest_pad_groups(const Project& prj, const std::vector<Pad>& top_pads, const std::vector<Pad>& bottom_pads,
                                                   const CentroidPadOptions& opt = {});
// Does shape `pk` sit on the board pads at c's centroid and rotation? (every pad within tol, size within
// 0.1 mm + 15 %). hit: the board pads found.
bool shape_fits_at(const Project& prj, const Component& c, const Package& pk, const std::vector<Pad>& side_pads,
                   std::vector<Pad>* hit = nullptr, double tol = 0.12);
// Confirm placement comp with these board pads. A placement with a shape name teaches that name (all its
// placements follow). Without a name: an equal confirmed shape is reused (origin-normalised), else a new one
// is named "<SMD|TH>_<n>P_<W>x<H>". mount: 0 SMT, 1 through-hole, 2 other. Returns the shape name.
std::string teach_confirm(Project& prj, int comp, const std::vector<Pad>& board_pads, int mount, bool* reused = nullptr);
// Assign shape `name` to every unresolved placement without a shape name whose board pads match it at its own
// centroid and rotation (0/90/180/270 board orientations come from each placement's rotation). Returns count.
int teach_match(Project& prj, const std::string& name, const std::vector<Pad>& top_pads, const std::vector<Pad>& bottom_pads);

// ---- R33 (wave 3 §8 / §10): shape normalisation and splitting ----
// Pads taller than wide (extent h > 1.05 w): the shape is turned -90 deg so it lies horizontally, every
// placement's rotation compensated (board unchanged). Origin and pin numbers kept. Returns true when turned.
bool normalize_shape_orientation(Project& prj, const std::string& name);
// Copy shape `name` for the placements `refs` (they move to the copy); returns the new name ("" none).
std::string split_shape(Project& prj, const std::string& name, const std::vector<std::string>& refs, const std::string& new_name = "");
// Placements of `name` grouped by part number: the largest group keeps the shape, every other part number
// gets its own copy "<name>_<part>" (geometry identical, polarity / pin one / rotation independent).
// Returns the number of new shapes.
int split_shape_by_part(Project& prj, const std::string& name);
// Shapes shared by different part numbers where polarity can matter (references D, LED, Q, U, IC, CP, ZD,
// VR, or a polarised / marked shape). Plain resistors / capacitors keep sharing.
std::vector<std::string> split_candidates(const Project& prj);

// ---- wizard (Project::pkg_wizard) ----
// Queue = unresolved packages not skipped, then skipped ones (revisit). Packages resolved meanwhile drop out.
std::vector<std::string> wizard_queue(const Project& prj);
struct WizardProgress { int total = 0, done = 0, skipped = 0, remaining = 0; };
WizardProgress wizard_progress(const Project& prj);
// Starts / resumes: keeps `current` when it is still unresolved, else the first of the queue. Returns it ("" = none left).
std::string wizard_resume(Project& prj);
void wizard_skip(Project& prj, const std::string& pkg);          // moves on; pkg goes to the end (revisit)
void wizard_mark_done(Project& prj, const std::string& pkg);     // after assign; advances `current`
std::string wizard_advance(Project& prj);                        // next in queue after current
// Index into prj.comps of the n-th (mod count) placement using pkg, -1 = none.
int wizard_placement(const Project& prj, const std::string& pkg, int n);

} // namespace pcbp
