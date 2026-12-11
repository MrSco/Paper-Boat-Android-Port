-- Clean-room PaperBoat Lua 5.4 Logic Pack for Paper Mario: Master Quest (1.5.1.x)
-- Zero Nintendo or Star Rod binary assets — uses only PaperBoat's public `paperboat` Lua API.
--
-- Hook inventory from `sr2paperboat audit --hooks PMMQ_1.5.1.1.mod`:
--   • boot_dma_boilerplate (3 hooks): N64 8MB RAM / DMA loader — not needed natively.
--   • core_engine / world_and_tables (5 hooks): save/status & overworld helpers.
--   • menus_and_hud (15 hooks): badge/pause/item UI & cost tweaks.
--   • battle_menus_and_commands (9 hooks): battle action commands & submenu hooks.
--   • battle_damage_and_calc (6 hooks): damage/defense scaling & custom badge formulas.
--   • battle_moves_and_badges (7 hooks): custom badge & partner move effects.
--   • world_areas (17 refs -> 2 helpers: sub_8040be90, sub_8040bef0):
--       Verified via disassembly: 0x8040bef0 scans gPlayerData.equippedBadges[0..59] for a badge ID,
--       and 0x8040be90 is its EVT API_CALLABLE wrapper (arg0 = badgeID, arg1 = outVar).

paperboat.log("Loaded clean-room PMMQ 1.5.1.x Lua Logic Pack (campaign=" .. paperboat.get_campaign_id() .. ")")

local state = {
    current_map = "",
}

paperboat.on("on_map_load", function(map_name)
    state.current_map = map_name
    local floor = string.match(map_name, "^pit_(%d+)$")
    if floor then
        local floor_num = tonumber(floor) or 0
        local best = paperboat.save.get("pmmq_pit_best_floor", 0)
        paperboat.save.set("pmmq_pit_current_floor", floor_num)
        if floor_num > best then
            paperboat.save.set("pmmq_pit_best_floor", floor_num)
        end
        paperboat.log("PMMQ: Entering Pit of 100 Trials floor " .. tostring(floor_num) .. " (best=" .. tostring(math.max(best, floor_num)) .. ")")
    end
end)

-- Verified port of PMMQ world EVT helper 0x8040be90:
--   Call(sub_8040be90, badgeItemID, outVar) -> sets outVar = 1 if badge is equipped, else 0.
paperboat.evt.register_api("sub_8040be90", function(is_initial)
    local badge_id = paperboat.evt.get_arg(0)
    local equipped = paperboat.player.has_badge(badge_id) and 1 or 0
    paperboat.evt.set_arg(1, equipped)
    return paperboat.evt.DONE2
end)

-- Verified port of PMMQ helper 0x8040bef0 (same check if invoked directly from EVT):
paperboat.evt.register_api("sub_8040bef0", function(is_initial)
    local badge_id = paperboat.evt.get_arg(0)
    local equipped = paperboat.player.has_badge(badge_id) and 1 or 0
    paperboat.evt.set_var(0, equipped)
    return paperboat.evt.DONE2
end)

-- Battle damage / defense hooks ready for per-badge Master Quest formulas.
paperboat.on("on_enemy_attack_damage", function(actor_type, damage)
    return damage
end)

paperboat.on("on_partner_attack_damage", function(partner_type, target_type, damage)
    return damage
end)

paperboat.on("on_actor_defense_check", function(actor_type, element_flags, defense)
    return defense
end)
