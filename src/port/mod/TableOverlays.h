#pragma once

#include <cstdint>
#include <string>

namespace TableOverlays {

// Captures pristine copies of vanilla gItemTable and gMoveTable on startup.
void Init();

// Applies table overlays declared in the active campaign's mod.json.
void ApplyFromActiveCampaign();

// Restores vanilla gItemTable / gMoveTable and clears campaign-owned actor blueprint layer.
void ResetAll();

// Individual JSON loaders (also usable directly for testing or tooling).
bool ApplyItemsJson(const std::string& jsonText, std::string* error);
bool ApplyMovesJson(const std::string& jsonText, std::string* error);

bool HasCampaignActorBlueprints();
int32_t CountOverriddenItems();
int32_t CountOverriddenMoves();

} // namespace TableOverlays
