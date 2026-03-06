#include "FilamentMatcher.hpp"
#include "libslic3r/Preset.hpp"

#include <boost/algorithm/string.hpp>
#include <boost/log/trivial.hpp>
#include <algorithm>
#include <cctype>
#include <limits>
#include <vector>

namespace Slic3r {
namespace FilamentMatcher {

// Sanitize filament vendor or filament name for use in preset IDs.
// "Acme Inc" -> "Acme_Inc", "PLA Plus" -> "PLA_Plus", "PLA-AERO" -> "PLA_AERO"
std::string sanitize_for_id(const std::string& name)
{
    std::string result;
    result.reserve(name.size());
    for (char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)))
            result.push_back(c);
        else if (!result.empty() && result.back() != '_')
            result.push_back('_');
    }
    if (!result.empty() && result.back() == '_')
        result.pop_back();
    return result;
}

bool has_visible_preset(const PresetCollection& filaments, const std::string& filament_id)
{
    for (const auto& p : filaments.get_presets()) {
        if (p.is_visible && p.is_compatible
            && boost::iequals(p.filament_id, filament_id))
            return true;
    }
    return false;
}

static std::string trim_and_upper(const std::string& input)
{
    std::string result = input;
    boost::trim(result);
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return result;
}

std::string map_type_to_generic_id(const std::string& filament_type)
{
    const std::string upper = trim_and_upper(filament_type);

    // PLA variants
    if (upper == "PLA")           return "OGFL99";
    if (upper == "PLA-CF")        return "OGFL98";
    if (upper == "PLA SILK" || upper == "PLA-SILK") return "OGFL96";
    if (upper == "PLA HIGH SPEED" || upper == "PLA-HS" || upper == "PLA HS") return "OGFL95";

    // ABS/ASA variants
    if (upper == "ABS")           return "OGFB99";
    if (upper == "ASA")           return "OGFB98";

    // PETG/PET variants
    if (upper == "PETG" || upper == "PET") return "OGFG99";
    if (upper == "PCTG")          return "OGFG97";

    // PA/Nylon variants
    if (upper == "PA" || upper == "NYLON") return "OGFN99";
    if (upper == "PA-CF")         return "OGFN98";
    if (upper == "PPA" || upper == "PPA-CF") return "OGFN97";
    if (upper == "PPA-GF")        return "OGFN96";

    // PC variants
    if (upper == "PC")            return "OGFC99";

    // PP/PE variants
    if (upper == "PE")            return "OGFP99";
    if (upper == "PP")            return "OGFP97";

    // Support materials
    if (upper == "PVA")           return "OGFS99";
    if (upper == "HIPS")          return "OGFS98";
    if (upper == "BVOH")          return "OGFS97";

    // TPU variants
    if (upper == "TPU")           return "OGFU99";

    // Other materials
    if (upper == "EVA")           return "OGFR99";
    if (upper == "PHA")           return "OGFR98";
    if (upper == "COPE")          return "OGFLC99";
    if (upper == "SBS")           return "OFLSBS99";

    return UNKNOWN_FILAMENT_ID;
}

// Parse an "RRGGBB" or "RRGGBBAA" hex color (optional leading '#') into a
// 24-bit 0xRRGGBB value, ignoring any trailing alpha.  Returns false when the
// string does not start with at least six hex digits.
static bool parse_rgb_hex(const std::string& color, unsigned int& rgb_out)
{
    const size_t start = (!color.empty() && color.front() == '#') ? 1 : 0;
    if (color.size() < start + 6)
        return false;
    const std::string rgb = color.substr(start, 6);
    if (rgb.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
        return false;
    rgb_out = static_cast<unsigned int>(std::stoul(rgb, nullptr, 16));
    return true;
}

// Squared Euclidean distance between two 0xRRGGBB colors.
static unsigned int rgb_distance(unsigned int a, unsigned int b)
{
    const int dr = static_cast<int>(a & 0xff)         - static_cast<int>(b & 0xff);
    const int dg = static_cast<int>((a >> 8) & 0xff)  - static_cast<int>((b >> 8) & 0xff);
    const int db = static_cast<int>((a >> 16) & 0xff) - static_cast<int>((b >> 16) & 0xff);
    return static_cast<unsigned int>(dr * dr + dg * dg + db * db);
}

// id closest-color match: among visible, compatible presets whose filament_id is
// `group` + "_" + a 6-digit hex color, return the id nearest (RGB) to target_rgb.
// The bare `group` (no color suffix) belongs to the exact-id matches, not here.
//
// The strict 6-hex suffix is what makes this name-safe: group "..._PLA_Plus"
// matches "..._PLA_Plus_FF0000" but never "..._PLA_Plus_Matte_FF0000" or a bare
// "..._PLA".  There is deliberately no distance floor -- the vendor+filament
// group is the scope limit and color only breaks ties, so a single authored
// color still applies to every color of that vendor+filament.
static std::string id_closest_color(const PresetCollection& filaments,
                                    const std::string&      group,
                                    unsigned int            target_rgb)
{
    std::string  best_id;
    unsigned int best_distance = std::numeric_limits<unsigned int>::max();

    for (const auto& p : filaments.get_presets()) {
        if (!(p.is_visible && p.is_compatible))
            continue;
        const std::string& id = p.filament_id;
        if (id.size() != group.size() + 7 || id[group.size()] != '_'
            || !boost::iequals(id.substr(0, group.size()), group))
            continue;
        unsigned int cand_rgb = 0;
        if (!parse_rgb_hex(id.substr(group.size() + 1), cand_rgb)) // 6-char suffix
            continue;
        const unsigned int distance = rgb_distance(target_rgb, cand_rgb);
        if (distance < best_distance) {
            best_distance = distance;
            best_id       = id;
        }
    }
    return best_id;
}

// config-field match: among visible, compatible base presets whose config
// filament_type equals `type` (and, when vendor_norm is non-empty, whose
// normalized filament_vendor equals it case-insensitively), return a filament_id.
// When have_color, the nearest default_filament_colour to target_rgb wins;
// otherwise the first match is returned.  Empty vendor_norm means "any vendor".
//
// The vendor is normalized with sanitize_for_id() on both sides so casing and
// punctuation differences ("eSUN" vs "e-Sun") still match.
static std::string config_match(const PresetCollection& filaments,
                                const std::string&      vendor_norm,
                                const std::string&      type,
                                bool                    have_color,
                                unsigned int            target_rgb)
{
    std::string  best_id;
    unsigned int best_distance = std::numeric_limits<unsigned int>::max();

    for (const auto& p : filaments.get_presets()) {
        if (!(p.is_visible && p.is_compatible && filaments.get_preset_base(p) == &p))
            continue;
        if (p.config.opt_string("filament_type", 0u) != type)
            continue;
        if (!vendor_norm.empty()
            && !boost::iequals(sanitize_for_id(p.config.opt_string("filament_vendor", 0u)), vendor_norm))
            continue;
        if (!have_color)
            return p.filament_id; // first match

        // Presets store color as "#RRGGBB"; a colorless preset defaults to black
        // so that any colored profile is preferred over it.
        unsigned int p_rgb = 0;
        const std::string p_color = p.config.opt_string("default_filament_colour", 0u);
        if (!p_color.empty())
            parse_rgb_hex(p_color, p_rgb);
        const unsigned int distance = rgb_distance(target_rgb, p_rgb);
        if (distance < best_distance) {
            best_distance = distance;
            best_id       = p.filament_id;
        }
    }
    return best_id;
}

// Resolve the best filament_id for `input` by walking the V/F/C/P cascade
// documented in FilamentMatcher.hpp, from most to least specific.
std::string resolve(const PresetCollection* filaments, const FilamentMatchInput& input)
{
    const bool have_prefix = !input.prefix.empty();
    const bool have_name   = !input.filament_name.empty();

    // C: parse the reported color once (used by every closest-color match).
    unsigned int target_rgb = 0;
    const bool   have_color = parse_rgb_hex(input.color, target_rgb);

    BOOST_LOG_TRIVIAL(info) << "FilamentMatcher::resolve: prefix=\"" << input.prefix
                            << "\" vendor=\"" << input.vendor_name << "\" name=\""
                            << input.filament_name << "\" type=\"" << input.tray_type
                            << "\" color=\"" << input.color << "\"";

    // V[]: vendor identities, most specific first.
    std::vector<std::string> vendors;
    if (!input.vendor_name.empty()) vendors.push_back(input.vendor_name);
    if (input.vendor_type >= 0)     vendors.push_back(std::to_string(input.vendor_type));

    // F[] for the vendor-bearing levels (1 & 2).  Per the name-safety rule, the
    // coarse base type is excluded here whenever a specific filament name exists,
    // so e.g. "PLA Plus" never collapses onto a bare "PLA" profile.
    std::vector<std::string> fil_vf;
    if (have_name)               fil_vf.push_back(input.filament_name);
    if (input.filament_idx > 0)  fil_vf.push_back(std::to_string(input.filament_idx));
    if (!have_name && !input.tray_type.empty()) fil_vf.push_back(input.tray_type);

    // F[] for the vendor-less levels (3 & 4): all filament identities, base type
    // included.
    std::vector<std::string> fil_f = fil_vf;
    if (have_name && !input.tray_type.empty()) fil_f.push_back(input.tray_type);

    // Config-field matching (per decision A) uses only the string forms and
    // never a prefix.  The vendor+type variant is skipped when a filament_name
    // exists, because it can only key F on the coarse type and would otherwise
    // re-open the very name/type conflation the id matches avoid.
    const bool cfg_vf = filaments && !have_name && !input.vendor_name.empty() && !input.tray_type.empty();
    const bool cfg_f  = filaments && !input.tray_type.empty();

    auto matched = [](const std::string& id, const char* label) {
        BOOST_LOG_TRIVIAL(info) << "  -> matched at " << label << ": \"" << id << "\"";
        return id;
    };

    if (filaments) {
        // ---- Level 1: V + F + closest color ----
        if (have_color) {
            for (const auto& v : vendors)
                for (const auto& f : fil_vf) {
                    if (have_prefix) {
                        std::string id = id_closest_color(*filaments, input.prefix + "_" + v + "_" + f, target_rgb);
                        if (!id.empty()) return matched(id, "1a id");
                    }
                    std::string id = id_closest_color(*filaments, v + "_" + f, target_rgb);
                    if (!id.empty()) return matched(id, "1b id");
                }
        }
        if (cfg_vf && have_color) {
            std::string id = config_match(*filaments, input.vendor_name, input.tray_type, true, target_rgb);
            if (!id.empty()) return matched(id, "1c cfg");
        }

        // ---- Level 2: V + F ----
        for (const auto& v : vendors)
            for (const auto& f : fil_vf) {
                if (have_prefix) {
                    std::string id = input.prefix + "_" + v + "_" + f;
                    if (has_visible_preset(*filaments, id)) return matched(id, "2a id");
                }
                std::string id = v + "_" + f;
                if (has_visible_preset(*filaments, id)) return matched(id, "2b id");
            }
        if (cfg_vf) {
            std::string id = config_match(*filaments, input.vendor_name, input.tray_type, false, 0);
            if (!id.empty()) return matched(id, "2c cfg");
        }

        // ---- Level 3: F + closest color ----
        if (have_color) {
            for (const auto& f : fil_f) {
                if (have_prefix) {
                    std::string id = id_closest_color(*filaments, input.prefix + "_" + f, target_rgb);
                    if (!id.empty()) return matched(id, "3a id");
                }
                std::string id = id_closest_color(*filaments, f, target_rgb);
                if (!id.empty()) return matched(id, "3b id");
            }
        }
        if (cfg_f && have_color) {
            std::string id = config_match(*filaments, "", input.tray_type, true, target_rgb);
            if (!id.empty()) return matched(id, "3c cfg");
        }

        // ---- Level 4: F ----
        for (const auto& f : fil_f) {
            if (have_prefix) {
                std::string id = input.prefix + "_" + f;
                if (has_visible_preset(*filaments, id)) return matched(id, "4a id");
            }
            if (has_visible_preset(*filaments, f)) return matched(f, "4b id");
        }
        if (cfg_f) {
            std::string id = filaments->filament_id_by_type(input.tray_type);
            if (!id.empty() && id != UNKNOWN_FILAMENT_ID) return matched(id, "4c cfg");
        }
    }
    // No preset bundle (early init): fall back to the constructed numeric id when
    // the printer supplied numeric indices, preserving the previous offline path.
    else if (have_prefix && input.vendor_type >= 0 && input.filament_idx > 0) {
        return matched(input.prefix + "_" + std::to_string(input.vendor_type) + "_"
                       + std::to_string(input.filament_idx), "no-bundle numeric");
    }

    // ---- Level 5: static generic ID mapping (built-in codes) ----
    if (!input.tray_type.empty()) {
        std::string id = map_type_to_generic_id(input.tray_type);
        BOOST_LOG_TRIVIAL(info) << "  Level 5: map_type_to_generic_id(\"" << input.tray_type
                                << "\") -> \"" << id << "\"";
        return id;
    }

    BOOST_LOG_TRIVIAL(info) << "  -> no match, returning UNKNOWN";
    return UNKNOWN_FILAMENT_ID;
}

} // namespace FilamentMatcher
} // namespace Slic3r
