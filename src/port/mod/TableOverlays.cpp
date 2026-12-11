#include "TableOverlays.h"
#include "ModManager.h"

#include "port/enhancements/gameplay/ActorBlueprints.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <array>
#include <cstring>
#include <string>

#include "common.h"
#include "item_enum.h"
#include "move_enum.h"
#include "variables.h"

using nlohmann::json;

namespace TableOverlays {

static bool sInitialized = false;
static std::array<ItemData, NUM_ITEMS> sVanillaItems;
static std::array<MoveData, NUM_MOVES> sVanillaMoves;

static bool sHasCampaignActorBlueprints = false;
static int32_t sOverriddenItems = 0;
static int32_t sOverriddenMoves = 0;

void Init() {
    if (sInitialized) {
        return;
    }
    std::memcpy(sVanillaItems.data(), gItemTable, sizeof(ItemData) * NUM_ITEMS);
    std::memcpy(sVanillaMoves.data(), gMoveTable, sizeof(MoveData) * NUM_MOVES);
    sInitialized = true;
}

void ResetAll() {
    if (!sInitialized) {
        return;
    }
    std::memcpy(gItemTable, sVanillaItems.data(), sizeof(ItemData) * NUM_ITEMS);
    std::memcpy(gMoveTable, sVanillaMoves.data(), sizeof(MoveData) * NUM_MOVES);
    sOverriddenItems = 0;
    sOverriddenMoves = 0;

    if (sHasCampaignActorBlueprints) {
        ActorBlueprints::ClearBaseLayer();
        sHasCampaignActorBlueprints = false;
    }
}

bool ApplyItemsJson(const std::string& jsonText, std::string* error) {
    Init();
    json root;
    try {
        root = json::parse(jsonText);
    } catch (const std::exception& ex) {
        if (error) {
            *error = std::string("Invalid items JSON: ") + ex.what();
        }
        return false;
    }

    if (!root.is_object() || root.value("format", "") != "paperboat-item-table") {
        if (error) {
            *error = "Missing or invalid format (expected 'paperboat-item-table')";
        }
        return false;
    }
    if (!root.contains("items") || !root["items"].is_object()) {
        if (error) {
            *error = "Missing 'items' object";
        }
        return false;
    }

    std::memcpy(gItemTable, sVanillaItems.data(), sizeof(ItemData) * NUM_ITEMS);
    int32_t count = 0;

    for (const auto& [key, val] : root["items"].items()) {
        if (!val.is_object()) {
            continue;
        }
        int id = -1;
        try {
            id = std::stoi(key, nullptr, 0);
        } catch (...) {
            continue;
        }
        if (id < 0 || id >= NUM_ITEMS) {
            SPDLOG_WARN("TableOverlays: skipping out-of-range item ID {}", id);
            continue;
        }

        ItemData& item = gItemTable[id];
        if (val.contains("nameMsg") && val["nameMsg"].is_number_integer()) {
            item.nameMsg = val["nameMsg"].get<s32>();
        }
        if (val.contains("hudElemID") && val["hudElemID"].is_number_integer()) {
            item.hudElemID = val["hudElemID"].get<s16>();
        }
        if (val.contains("sortValue") && val["sortValue"].is_number_integer()) {
            item.sortValue = val["sortValue"].get<s16>();
        }
        if (val.contains("targetFlags") && val["targetFlags"].is_number_integer()) {
            item.targetFlags = val["targetFlags"].get<s32>();
        }
        if (val.contains("sellValue") && val["sellValue"].is_number_integer()) {
            item.sellValue = val["sellValue"].get<s16>();
        }
        if (val.contains("fullDescMsg") && val["fullDescMsg"].is_number_integer()) {
            item.fullDescMsg = val["fullDescMsg"].get<s32>();
        }
        if (val.contains("shortDescMsg") && val["shortDescMsg"].is_number_integer()) {
            item.shortDescMsg = val["shortDescMsg"].get<s32>();
        }
        if (val.contains("typeFlags") && val["typeFlags"].is_number_integer()) {
            item.typeFlags = val["typeFlags"].get<s16>();
        }
        if (val.contains("moveID") && val["moveID"].is_number_integer()) {
            item.moveID = val["moveID"].get<u8>();
        }
        if (val.contains("potencyA") && val["potencyA"].is_number_integer()) {
            item.potencyA = val["potencyA"].get<s8>();
        }
        if (val.contains("potencyB") && val["potencyB"].is_number_integer()) {
            item.potencyB = val["potencyB"].get<s8>();
        }
        ++count;
    }

    sOverriddenItems = count;
    SPDLOG_INFO("TableOverlays: applied {} item table overrides", count);
    return true;
}

bool ApplyMovesJson(const std::string& jsonText, std::string* error) {
    Init();
    json root;
    try {
        root = json::parse(jsonText);
    } catch (const std::exception& ex) {
        if (error) {
            *error = std::string("Invalid moves JSON: ") + ex.what();
        }
        return false;
    }

    if (!root.is_object() || root.value("format", "") != "paperboat-move-table") {
        if (error) {
            *error = "Missing or invalid format (expected 'paperboat-move-table')";
        }
        return false;
    }
    if (!root.contains("moves") || !root["moves"].is_object()) {
        if (error) {
            *error = "Missing 'moves' object";
        }
        return false;
    }

    std::memcpy(gMoveTable, sVanillaMoves.data(), sizeof(MoveData) * NUM_MOVES);
    int32_t count = 0;

    for (const auto& [key, val] : root["moves"].items()) {
        if (!val.is_object()) {
            continue;
        }
        int id = -1;
        try {
            id = std::stoi(key, nullptr, 0);
        } catch (...) {
            continue;
        }
        if (id < 0 || id >= NUM_MOVES) {
            SPDLOG_WARN("TableOverlays: skipping out-of-range move ID {}", id);
            continue;
        }

        MoveData& move = gMoveTable[id];
        if (val.contains("nameMsg") && val["nameMsg"].is_number_integer()) {
            move.nameMsg = val["nameMsg"].get<s32>();
        }
        if (val.contains("flags") && val["flags"].is_number_integer()) {
            move.flags = val["flags"].get<s32>();
        }
        if (val.contains("shortDescMsg") && val["shortDescMsg"].is_number_integer()) {
            move.shortDescMsg = val["shortDescMsg"].get<s32>();
        }
        if (val.contains("fullDescMsg") && val["fullDescMsg"].is_number_integer()) {
            move.fullDescMsg = val["fullDescMsg"].get<s32>();
        }
        if (val.contains("category") && val["category"].is_number_integer()) {
            move.category = val["category"].get<s8>();
        }
        if (val.contains("costFP") && val["costFP"].is_number_integer()) {
            move.costFP = val["costFP"].get<s8>();
        }
        if (val.contains("costBP") && val["costBP"].is_number_integer()) {
            move.costBP = val["costBP"].get<s8>();
        }
        if (val.contains("actionTip") && val["actionTip"].is_number_integer()) {
            move.actionTip = val["actionTip"].get<u8>();
        }
        ++count;
    }

    sOverriddenMoves = count;
    SPDLOG_INFO("TableOverlays: applied {} move table overrides", count);
    return true;
}

void ApplyFromActiveCampaign() {
    Init();
    ResetAll();

    const ModManager::ModManifest* campaign = ModManager::GetActiveCampaign();
    if (campaign == nullptr) {
        return;
    }

    std::string text;
    std::string error;

    if (!campaign->itemsTable.empty()) {
        if (ModManager::ReadActiveCampaignFile(campaign->itemsTable, &text)) {
            if (!ApplyItemsJson(text, &error)) {
                SPDLOG_WARN("TableOverlays: failed to apply {}: {}", campaign->itemsTable, error);
            }
        } else {
            SPDLOG_WARN("TableOverlays: campaign {} missing {}", campaign->id, campaign->itemsTable);
        }
    }

    if (!campaign->movesTable.empty()) {
        if (ModManager::ReadActiveCampaignFile(campaign->movesTable, &text)) {
            if (!ApplyMovesJson(text, &error)) {
                SPDLOG_WARN("TableOverlays: failed to apply {}: {}", campaign->movesTable, error);
            }
        } else {
            SPDLOG_WARN("TableOverlays: campaign {} missing {}", campaign->id, campaign->movesTable);
        }
    }

    if (!campaign->actorBlueprintsTable.empty()) {
        if (ModManager::ReadActiveCampaignFile(campaign->actorBlueprintsTable, &text)) {
            if (ActorBlueprints::LoadBaseLayerFromJson(text, &error)) {
                sHasCampaignActorBlueprints = true;
                SPDLOG_INFO("TableOverlays: applied {} campaign actor blueprints",
                            ActorBlueprints::CountBaseLayerActors());
            } else {
                SPDLOG_WARN("TableOverlays: failed to apply {}: {}", campaign->actorBlueprintsTable, error);
            }
        } else {
            SPDLOG_WARN("TableOverlays: campaign {} missing {}", campaign->id, campaign->actorBlueprintsTable);
        }
    }
}

bool HasCampaignActorBlueprints() {
    return sHasCampaignActorBlueprints;
}

int32_t CountOverriddenItems() {
    return sOverriddenItems;
}

int32_t CountOverriddenMoves() {
    return sOverriddenMoves;
}

} // namespace TableOverlays
