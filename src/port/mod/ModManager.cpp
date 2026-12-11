#include "ModManager.h"
#include "DynamicRegistry.h"
#include "LuaRuntime.h"
#include "TableOverlays.h"

#include "port/ui/cvar_prefixes.h"

#include <libultraship/bridge/consolevariablebridge.h>
#include <nlohmann/json.hpp>
#include <ship/Context.h>
#include <ship/resource/ResourceManager.h>
#include <ship/resource/archive/Archive.h>
#include <ship/resource/archive/ArchiveManager.h>
#include <ship/resource/archive/O2rArchive.h>
#include <ship/utils/StringHelper.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace fs = std::filesystem;
using nlohmann::json;

namespace ModManager {

#define CVAR_ACTIVE_CAMPAIGN CVAR_SETTING("ActiveCampaign")

static const std::unordered_set<std::string> sSupportedFeatures = {
    "tables",
    "evt",
    "maps",
    "lua",
};

static std::vector<ModManifest> sCampaigns;
static std::unordered_set<std::string> sCampaignFileNames;
static bool sHasActiveCampaign = false;
static ModManifest sActiveCampaign;
static std::shared_ptr<Ship::Archive> sActiveArchive;

std::string SanitizeNamespace(const std::string& raw) {
    std::string out;
    out.reserve(std::min<size_t>(raw.size(), 48));
    for (unsigned char c : raw) {
        if (out.size() >= 48) {
            break;
        }
        if (std::isalnum(c)) {
            out.push_back(static_cast<char>(std::tolower(c)));
        } else if (c == '_' || c == '-') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ' || c == '.') {
            out.push_back('_');
        }
    }
    return out;
}

static bool IsZipLikeExtension(const std::string& ext) {
    return StringHelper::IEquals(ext, ".o2r") || StringHelper::IEquals(ext, ".zip");
}

static bool ReadManifestTextFromPath(const fs::path& path, std::string* outText) {
    if (fs::is_directory(path)) {
        const fs::path manifestFile = path / "mod.json";
        if (!fs::is_regular_file(manifestFile)) {
            return false;
        }
        std::ifstream in(manifestFile, std::ios::binary);
        if (!in.is_open()) {
            return false;
        }
        std::ostringstream ss;
        ss << in.rdbuf();
        *outText = ss.str();
        return true;
    }

    if (!fs::is_regular_file(path) || !IsZipLikeExtension(path.extension().string())) {
        return false;
    }

    // Open a short-lived O2rArchive to inspect mod.json without mounting it globally.
    auto archive = std::make_shared<Ship::O2rArchive>(fs::absolute(path).generic_string());
    if (!archive->Open()) {
        return false;
    }
    auto file = archive->LoadFile("mod.json");
    archive->Close();

    if (file == nullptr || file->Buffer == nullptr || file->Buffer->empty()) {
        return false;
    }
    outText->assign(file->Buffer->data(), file->Buffer->size());
    return true;
}

static bool ParseManifest(const std::string& text, const fs::path& path, ModManifest* out) {
    try {
        json j = json::parse(text);
        if (!j.is_object() || j.value("format", "") != "paperboat-mod") {
            return false;
        }

        const int schemaVersion = j.value("schemaVersion", 0);
        if (schemaVersion != 1) {
            SPDLOG_WARN("ModManager: unsupported mod.json schemaVersion {} in {}", schemaVersion,
                        path.generic_string());
            return false;
        }

        ModManifest m;
        m.id = j.value("id", "");
        m.name = j.value("name", m.id);
        m.version = j.value("version", "0.0.0");
        m.author = j.value("author", "");
        m.baseRom = j.value("baseRom", "us");
        m.archivePath = path;
        m.fileName = path.filename().generic_string();

        if (m.id.empty()) {
            SPDLOG_WARN("ModManager: mod.json in {} is missing required 'id'", path.generic_string());
            return false;
        }

        const std::string typeStr = j.value("type", "addon");
        m.type = (typeStr == "campaign") ? ModType::Campaign : ModType::Addon;

        const std::string rawNs = j.value("saveNamespace", m.id);
        m.saveNamespace = SanitizeNamespace(rawNs);
        if (m.saveNamespace.empty()) {
            m.saveNamespace = SanitizeNamespace(m.id);
        }

        if (j.contains("requires") && j["requires"].is_object()) {
            const auto& req = j["requires"];
            m.minPlatformApi = req.value("minPlatformApi", 1u);
            if (req.contains("features") && req["features"].is_array()) {
                for (const auto& f : req["features"]) {
                    if (f.is_string()) {
                        m.requiredFeatures.push_back(f.get<std::string>());
                    }
                }
            }
        }

        if (j.contains("tables") && j["tables"].is_object()) {
            const auto& t = j["tables"];
            if (t.contains("actorBlueprints") && t["actorBlueprints"].is_string()) {
                m.actorBlueprintsTable = t["actorBlueprints"].get<std::string>();
            }
            if (t.contains("items") && t["items"].is_string()) {
                m.itemsTable = t["items"].get<std::string>();
            }
            if (t.contains("moves") && t["moves"].is_string()) {
                m.movesTable = t["moves"].get<std::string>();
            }
        }

        if (j.contains("scripts") && j["scripts"].is_object()) {
            const auto& s = j["scripts"];
            if (s.contains("entry") && s["entry"].is_string()) {
                m.scriptEntry = s["entry"].get<std::string>();
            }
        }

        if (m.minPlatformApi > kPlatformApiVersion) {
            m.compatible = false;
            m.incompatibilityReason = "Requires Mod Platform API v" + std::to_string(m.minPlatformApi) +
                                      " (this build supports v" + std::to_string(kPlatformApiVersion) + ")";
        } else {
            for (const auto& feat : m.requiredFeatures) {
                if (sSupportedFeatures.find(feat) == sSupportedFeatures.end()) {
                    m.compatible = false;
                    m.incompatibilityReason = "Requires unsupported mod feature: '" + feat + "'";
                    break;
                }
            }
        }

        *out = std::move(m);
        return true;
    } catch (const std::exception& ex) {
        SPDLOG_WARN("ModManager: invalid mod.json in {}: {}", path.generic_string(), ex.what());
        return false;
    }
}

void Rescan() {
    sCampaigns.clear();
    sCampaignFileNames.clear();

    const std::string modsPath = Ship::Context::GetPathRelativeToAppDirectory("mods");
    std::error_code ec;
    if (modsPath.empty() || !fs::is_directory(modsPath, ec) || ec) {
        if (ec) {
            SPDLOG_WARN("ModManager: cannot access mods directory '{}': {}", modsPath, ec.message());
        }
        return;
    }

    fs::directory_iterator it(modsPath, ec);
    if (ec) {
        SPDLOG_WARN("ModManager: cannot list mods directory '{}': {}", modsPath, ec.message());
        return;
    }

    for (; it != fs::directory_iterator(); it.increment(ec)) {
        if (ec) {
            SPDLOG_WARN("ModManager: error iterating mods directory: {}", ec.message());
            break;
        }
        std::string text;
        if (!ReadManifestTextFromPath(it->path(), &text)) {
            continue;
        }
        ModManifest manifest;
        if (!ParseManifest(text, it->path(), &manifest)) {
            continue;
        }
        if (manifest.type == ModType::Campaign) {
            sCampaignFileNames.insert(manifest.fileName);
            sCampaigns.push_back(std::move(manifest));
        }
    }

    std::sort(sCampaigns.begin(), sCampaigns.end(), [](const ModManifest& a, const ModManifest& b) {
        return a.name < b.name;
    });
}

void Init() {
    TableOverlays::Init();
    Rescan();

    const std::string wantedId = CVarGetString(CVAR_ACTIVE_CAMPAIGN, "");
    if (wantedId.empty()) {
        SPDLOG_INFO("ModManager: Vanilla PM64 campaign active");
        return;
    }

    for (const auto& campaign : sCampaigns) {
        if (campaign.id != wantedId) {
            continue;
        }
        if (!campaign.compatible) {
            SPDLOG_WARN("ModManager: Campaign '{}' ({}) is incompatible: {}", campaign.name, campaign.id,
                        campaign.incompatibilityReason);
            return;
        }

        auto archiveManager = Ship::Context::GetRawInstance()->GetResourceManager()->GetArchiveManager();
        const std::string absPath = fs::absolute(campaign.archivePath).generic_string();
        sActiveArchive = archiveManager->AddArchive(absPath);
        if (sActiveArchive == nullptr) {
            SPDLOG_ERROR("ModManager: Failed to mount campaign archive: {}", absPath);
            return;
        }

        // Pin mounted campaign for the lifetime of this session so Rescan() cannot
        // alter the active save namespace or campaign metadata mid-session.
        sActiveCampaign = campaign;
        sHasActiveCampaign = true;
        SPDLOG_INFO("ModManager: Mounted campaign '{}' v{} (id={}, saves={})", sActiveCampaign.name,
                    sActiveCampaign.version, sActiveCampaign.id, GetSaveDirectory());
        TableOverlays::ApplyFromActiveCampaign();
        LuaRuntime::LoadFromActiveCampaign();
        DynamicRegistry::LoadFromActiveCampaign();
        return;
    }

    SPDLOG_WARN("ModManager: Configured campaign '{}' was not found in mods/, falling back to Vanilla", wantedId);
}

const std::vector<ModManifest>& GetCampaigns() {
    return sCampaigns;
}

const ModManifest* GetActiveCampaign() {
    return sHasActiveCampaign ? &sActiveCampaign : nullptr;
}

std::string GetActiveCampaignId() {
    const ModManifest* c = GetActiveCampaign();
    return c != nullptr ? c->id : "";
}

bool HasActiveCampaign() {
    return GetActiveCampaign() != nullptr;
}

bool IsCampaignArchive(const std::string& fileName) {
    return sCampaignFileNames.find(fileName) != sCampaignFileNames.end();
}

std::string GetSaveDirectory() {
    const ModManifest* c = GetActiveCampaign();
    if (c == nullptr || c->saveNamespace.empty()) {
        return "saves/";
    }
    return "saves/" + c->saveNamespace + "/";
}

bool ReadActiveCampaignFile(const std::string& innerPath, std::string* outText) {
    if (sActiveArchive == nullptr || innerPath.empty() || outText == nullptr) {
        return false;
    }
    auto file = sActiveArchive->LoadFile(innerPath);
    if (file == nullptr || file->Buffer == nullptr) {
        return false;
    }
    outText->assign(file->Buffer->data(), file->Buffer->size());
    return true;
}

} // namespace ModManager
