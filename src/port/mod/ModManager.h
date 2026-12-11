#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace Ship {
class Archive;
}

namespace ModManager {

static constexpr uint32_t kPlatformApiVersion = 1;

enum class ModType {
    Addon,
    Campaign,
};

struct ModManifest {
    std::string id;
    std::string name;
    std::string version;
    std::string author;
    ModType type = ModType::Addon;
    std::string baseRom = "us";
    std::string saveNamespace;
    uint32_t minPlatformApi = 1;
    std::vector<std::string> requiredFeatures;

    std::string actorBlueprintsTable;
    std::string itemsTable;
    std::string movesTable;
    std::string scriptEntry;

    std::filesystem::path archivePath;
    std::string fileName;

    bool compatible = true;
    std::string incompatibilityReason;
};

// Scans mods/ for mod.json manifests, mounts the selected active campaign
// (from CVar gSettings.ActiveCampaign), and applies its Phase 1 table overlays.
void Init();

// Re-scans mods/ without mounting archives (used by the Mod Menu UI).
void Rescan();

const std::vector<ModManifest>& GetCampaigns();
const ModManifest* GetActiveCampaign();
std::string GetActiveCampaignId();
bool HasActiveCampaign();

// True if `fileName` (entry inside mods/) is a campaign archive managed by
// ModManager rather than a stackable addon archive.
bool IsCampaignArchive(const std::string& fileName);

// Returns "saves/" for vanilla or "saves/<saveNamespace>/" for an active campaign.
std::string GetSaveDirectory();

// Reads a UTF-8 text file from inside the currently mounted campaign archive.
bool ReadActiveCampaignFile(const std::string& innerPath, std::string* outText);

// Sanitizes a save namespace to [a-z0-9_-]{1,48}.
std::string SanitizeNamespace(const std::string& raw);

} // namespace ModManager
