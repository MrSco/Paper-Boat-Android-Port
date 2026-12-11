#pragma once

#include <filesystem>
#include <string>

namespace StarRodConverter {

struct ConvertResult {
    bool ok = false;
    std::string error;
    std::string campaignId;
    std::string campaignName;
    int itemOverrides = 0;
    int moveOverrides = 0;
    int actorOverrides = 0;
    int messagesAdded = 0;
    int messagesModified = 0;
    int titleAssets = 0;
    int backgrounds = 0;
    int collisions = 0;
    int spritesAdded = 0;
    int spritesModified = 0;
    int addedMaps = 0;
};

// Converts a Star Rod (.mod) patch + vanilla Paper Mario (USA) .z64/.v64/.n64 ROM
// directly on-device into a PaperBoat native campaign .o2r archive.
ConvertResult ConvertModFile(
    const std::filesystem::path& vanillaRomPath,
    const std::filesystem::path& modPath,
    const std::filesystem::path& outO2rPath,
    const std::string& displayNameOverride = ""
);

} // namespace StarRodConverter
