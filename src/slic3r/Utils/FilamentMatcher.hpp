#ifndef __FILAMENT_MATCHER_HPP__
#define __FILAMENT_MATCHER_HPP__

#include <string>

namespace Slic3r {

class PresetCollection;

// Shared filament-to-preset matching for all printer agents.
//
// Each agent populates a FilamentMatchInput with whatever data the printer
// provides, then calls FilamentMatcher::resolve().  The matcher works from three
// pieces of information -- and does not care whether a given printer reports a
// name or a numeric code or a base type for each:
//
//   V  vendor info    : vendor_name and/or vendor_type
//   F  filament info  : filament_name and/or filament_idx and/or tray_type
//   C  color          : color
//   P  prefix         : optional agent+model tag, tried as both "P_..." and "..."
//
// A printer that fills more than one form of V or F (QIDI reports a vendor name
// *and* a numeric id, a filament name *and* an index *and* a base type) produces
// a V[]/F[] list, and every id match tries each V x F combination.
//
// Cascade (most specific -> least specific; C-hat = closest color, exact wins
// at distance 0 so no separate exact-color level is needed). Each level has an
// id-string match and a config-field match; the "a" variants add the prefix:
//
//   Level 1  V + F + Chat   1a id  [P_]V_F_<hex>, nearest       e.g. QD_3_Acme_Inc_PLA_Plus_F0F0F0
//                           1b id  V_F_<hex>, nearest
//                           1c cfg filament_vendor=V & filament_type=F, nearest default_filament_colour
//   Level 2  V + F          2a id  [P_]V_F                       e.g. QD_3_Acme_Inc_PLA_Plus  /  QD_3_7_52
//                           2b id  V_F
//                           2c cfg filament_vendor=V & filament_type=F (any color)
//   Level 3  F + Chat       3a/3b id [P_]F_<hex>, nearest
//                           3c cfg filament_type=F, nearest color
//   Level 4  F              4a/4b id [P_]F
//                           4c cfg filament_type=F   (== filament_id_by_type)
//   Level 5  generic        map_type_to_generic_id(tray_type)   e.g. "PLA" -> "OGFL99"
//
// Two rules keep the coarse base type from masquerading as a specific filament:
//  - tray_type is excluded from the vendor-bearing levels (1 & 2) whenever a
//    filament_name is present, so "Acme PLA Plus" never lands on an "Acme PLA"
//    profile.  It still drives the vendor-less levels 3/4 and the generic 5.
//  - config-field matching only ever keys F on filament_type (profiles carry no
//    "name" field), uses only the string forms of V/F, and carries no prefix.
//    It therefore never fires for a printer that reports a distinct name.
//
// Examples: QIDI X-Max 4 -> prefix "QD_3", V=[Acme_Inc, 7], F=[PLA_Plus, 52];
//           Snapmaker    -> no prefix, V=[eSUN], F=[PLA-CF] (its config match at
//                           level 1c is the vendor+type closest-color path);
//           Moonraker    -> F=[PLA] only -> config 4c / generic 5.

struct FilamentMatchInput {
    std::string prefix;            // P: agent+model prefix, e.g. "QD_3" (optional)

    // V: vendor info (either or both forms).
    std::string vendor_name;       // Sanitized vendor name, e.g. "Acme_Inc"
    int         vendor_type = -1;  // Numeric vendor id (>= 0 when provided)

    // F: filament info (any subset).
    std::string filament_name;     // Sanitized filament name, e.g. "PLA_Plus"
    int         filament_idx = -1; // Numeric filament index (> 0 when provided)
    std::string tray_type;         // Base material type, e.g. "PLA" / "PLA-CF"

    // C: reported color as RRGGBB or RRGGBBAA hex (optional leading '#').
    std::string color;             // e.g. "FAFAFA" or "1A2B3CFF"
};

namespace FilamentMatcher {

// Resolve the best matching filament preset ID for the given input, walking the
// cascade above from most to least specific and skipping any level whose inputs
// are missing.
//
// `filaments` is the collection to match against (the caller passes the GUI
// preset bundle's filament collection, or nullptr when none is loaded yet).
// Taking it as a parameter -- rather than reaching for the GUI singleton -- keeps
// the matcher free of GUI state and lets it be unit tested against a synthetic
// collection.
std::string resolve(const PresetCollection* filaments, const FilamentMatchInput& input);

// Sanitize a filament vendor or filament name for use in preset IDs.
// Non-alphanumeric characters become underscores; consecutive underscores
// are collapsed and trailing underscores are stripped.
//   "Acme Inc"     -> "Acme_Inc"      (filament vendor name)
//   "PLA Plus"     -> "PLA_Plus"      (filament name)
//   "PLA-AERO"     -> "PLA_AERO"      (filament name)
//   "TPU-AERO 64D" -> "TPU_AERO_64D"  (filament name)
std::string sanitize_for_id(const std::string& name);

// Check whether any visible, compatible preset has the given filament_id.
// Matches both system base presets and user presets with custom filament_id.
// Uses case-insensitive comparison so profile authors don't need to match
// exact casing from the printer's filament config.
bool has_visible_preset(const PresetCollection& filaments, const std::string& filament_id);

// Map a filament type string (e.g. "PLA", "ABS") to an OrcaFilamentLibrary
// generic preset ID (e.g. "OGFL99").  Used as the last-resort fallback when
// no preset bundle is available.
std::string map_type_to_generic_id(const std::string& filament_type);

} // namespace FilamentMatcher
} // namespace Slic3r

#endif
