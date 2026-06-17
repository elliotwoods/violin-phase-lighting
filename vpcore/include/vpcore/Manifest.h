// Manifest: a JSON description mapping corpus files to violins and roles, so no
// filename is ever hardcoded in source (spec §4.1). Loaded once, then handed to
// Score::build per violin.
#pragma once

#include "vpcore/Types.h"

#include <string>
#include <vector>

namespace vpcore {

struct ViolinEntry {
    int         violinId = 0;
    std::string label;
    ViolinRole  role = ViolinRole::Loop;
    // Paths are relative to Manifest::corpusRoot.
    std::string audioFile;
    std::string noteMidiFile;
    std::string lightMidiFile;
    // Expected inclusive light-id range; validated against the lighting MIDI on
    // load as a guard against a wrong file pairing. Use {-1,-1} to skip the check.
    int lightIdMin = -1;
    int lightIdMax = -1;
};

struct Manifest {
    std::string corpusRoot = ".";
    double      sampleRate  = 48000.0;
    int         ticksPerQuarter = 96;
    double      cueAssocToleranceSec = 0.015;
    std::vector<ViolinEntry> violins;

    // Resolves a per-entry path against corpusRoot.
    std::string resolve(const std::string& relativePath) const;

    static Manifest loadFromJson(const std::string& path);
    static Manifest parseJson(const std::string& jsonText, const std::string& baseDir = ".");
};

} // namespace vpcore
