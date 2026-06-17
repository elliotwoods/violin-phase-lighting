#include "vpcore/Manifest.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <stdexcept>

namespace vpcore {
namespace {

ViolinRole roleFromString(const std::string& s) {
    if (s == "solo_live" || s == "live" || s == "solo")
        return ViolinRole::SoloLive;
    return ViolinRole::Loop;
}

std::string dirOf(const std::string& path) {
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? std::string(".") : path.substr(0, slash);
}

} // namespace

std::string Manifest::resolve(const std::string& relativePath) const {
    if (relativePath.empty())
        return relativePath;
    // Absolute paths (drive-letter or leading slash) are returned untouched.
    if (relativePath.size() > 1 && relativePath[1] == ':')
        return relativePath;
    if (relativePath.front() == '/' || relativePath.front() == '\\')
        return relativePath;
    std::string root = corpusRoot.empty() ? std::string(".") : corpusRoot;
    if (root.back() == '/' || root.back() == '\\')
        return root + relativePath;
    return root + "/" + relativePath;
}

Manifest Manifest::parseJson(const std::string& jsonText, const std::string& baseDir) {
    const nlohmann::json j = nlohmann::json::parse(jsonText);

    Manifest m;
    // corpusRoot in the file is interpreted relative to the manifest's directory.
    std::string root = j.value("corpusRoot", std::string("."));
    if (root.empty() || root == ".")
        m.corpusRoot = baseDir;
    else if ((root.size() > 1 && root[1] == ':') || root.front() == '/' || root.front() == '\\')
        m.corpusRoot = root; // absolute
    else
        m.corpusRoot = baseDir + "/" + root;

    m.sampleRate           = j.value("sampleRate", 48000.0);
    m.ticksPerQuarter      = j.value("ticksPerQuarter", 96);
    m.cueAssocToleranceSec = j.value("cueAssocToleranceSec", 0.015);

    if (!j.contains("violins") || !j["violins"].is_array())
        throw std::runtime_error("manifest: missing 'violins' array");

    for (const auto& v : j["violins"]) {
        ViolinEntry e;
        e.violinId      = v.value("violinId", 0);
        e.label         = v.value("label", std::string());
        e.role          = roleFromString(v.value("role", std::string("loop")));
        e.audioFile     = v.value("audioFile", std::string());
        e.noteMidiFile  = v.value("noteMidiFile", std::string());
        e.lightMidiFile = v.value("lightMidiFile", std::string());
        e.lightIdMin    = v.value("lightIdMin", -1);
        e.lightIdMax    = v.value("lightIdMax", -1);
        m.violins.push_back(std::move(e));
    }
    return m;
}

Manifest Manifest::loadFromJson(const std::string& path) {
    std::ifstream f(path);
    if (!f)
        throw std::runtime_error("manifest: cannot open file: " + path);
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return parseJson(text, dirOf(path));
}

} // namespace vpcore
