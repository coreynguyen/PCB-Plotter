// ============================================================================
// juki_import_plugin.cpp — "juki.hlc" importer: JUKI machine program
// (H8H/H7H/H5H/H4H, E41..E46, E51, ISS XML) -> new Project (io/juki_import).
// ============================================================================
#include "plugin.h"
#include "../core/fileio.h"
#include "../io/juki_import.h"
#include "../io/juki_pair.h"

#include <algorithm>

namespace pcbp {

namespace {

class JukiImporter final : public Importer {
public:
    JukiImporter() {
        inf_.id = "juki.hlc";
        inf_.name = "Pick-and-place program (HLC / ISS)";
        inf_.vendor = "PCB Plotter";
        inf_.kind = PluginKind::Importer;
        inf_.extensions = {"h8h", "h7h", "h5h", "h4h", "e41", "e42", "e43", "e44", "e45", "e46", "e51", "iss"};
        inf_.default_ext = "h8h";
        inf_.import_mode = ImportMode::Project;
        inf_.category = "Machine";
        inf_.builtin = true;
        OptionDef p; p.key = "point"; p.label = "Model point name"; p.def = kSmdSide1;
        OptionDef k; k.key = "packages"; k.label = "Reconstruct packages from component records";
        k.type = OptionDef::Type::Bool; k.def = "1";
        OptionDef pr; pr.key = "pair"; pr.label = "Load the other side too ([Side 1]/[Side 2], Top/Bottom) when it is next to this file";
        pr.type = OptionDef::Type::Bool; pr.def = "1";
        inf_.options = {p, k, pr};
    }
    const PluginInfo& info() const override { return inf_; }
    int sniff(const std::string& path, const std::string& head) const override {
        const int s = juki::sniff_juki(std::vector<uint8_t>(head.begin(), head.end()));
        const int e = Importer::sniff(path, head);
        return std::max(s, e);
    }
    bool run(const std::string& path, const Options& o, Project& prj, ImportReport& rep, std::string& err) override {
        int side = 0;
        const std::string partner = opt_bool(o, "pair", true) ? juki::find_side_partner(path, &side) : std::string();
        if (!partner.empty()) {   // R28: two-sided job -> one project, two linked layers
            const std::string s1 = side == 1 ? path : partner, s2 = side == 1 ? partner : path;
            juki::PairResult pr;
            if (!juki::import_program_pair(s1, s2, prj, pr, err)) return false;
            auto base = [](const std::string& f) { const size_t sl = f.find_last_of("\\/"); return sl == std::string::npos ? f : f.substr(sl + 1); };
            rep.components_added = pr.side1_placements + pr.side2_placements;
            rep.parts_added = (int)prj.parts.size();
            rep.packages_added = (int)prj.packages.size();
            rep.messages.push_back("Two-sided job: Side 1 = " + base(s1) + " (" + std::to_string(pr.side1_placements) + " placements), Side 2 = " +
                                   base(s2) + " (" + std::to_string(pr.side2_placements) + " placements)");
            for (auto& w : pr.warnings) rep.messages.push_back(w);
            return true;
        }
        std::vector<uint8_t> data;
        if (!read_file(path, data, err)) return false;
        juki::ImportOptions io;
        io.point_name = opt(o, "point", kSmdSide1);
        if (io.point_name.empty()) io.point_name = kSmdSide1;
        io.reconstruct_packages = opt_bool(o, "packages", true);
        juki::ImportResult r;
        if (!juki::import_juki(data, prj, io, r, err)) return false;
        prj.info.original_filename = path;
        rep.components_added = r.placements + r.fiducials;
        rep.parts_added = r.parts;
        rep.packages_added = r.packages;
        rep.messages.push_back(r.format + " program -> machine '" + r.exporter_id + "', " + std::to_string(r.images) +
                               " image(s)" + (r.step_repeat ? " (step & repeat)" : ""));
        for (auto& w : r.warnings) rep.messages.push_back(w);
        return true;
    }
private:
    PluginInfo inf_;
};

} // namespace

void register_juki_import(PluginRegistry& r) { r.add(std::make_unique<JukiImporter>()); }

} // namespace pcbp
