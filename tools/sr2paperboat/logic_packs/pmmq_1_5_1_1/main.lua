-- Clean-room PaperBoat Lua 5.4 Logic Pack scaffold for Paper Mario: Master Quest (1.5.1.x)
-- Zero Nintendo or Star Rod binary assets — uses only PaperBoat's public `paperboat` Lua API.
--
-- Hook inventory from `sr2paperboat audit --hooks PMMQ_1.5.1.1.mod`:
--   • boot_dma_boilerplate (3 hooks): N64 8MB RAM / DMA loader — not needed natively.
--   • core_engine / world_and_tables (5 hooks): save/status & overworld helpers.
--   • menus_and_hud (15 hooks): badge/pause/item UI & cost tweaks.
--   • battle_menus_and_commands (9 hooks): battle action commands & submenu hooks.
--   • battle_damage_and_calc (6 hooks): damage/defense scaling & custom badge formulas.
--   • battle_moves_and_badges (7 hooks): custom badge & partner move effects.
--   • world_areas (17 refs -> 2 helpers: sub_8040be90, sub_8040bef0): shared world EVT helpers.

paperboat.log("Loaded clean-room PMMQ 1.5.1.x Lua Logic Pack (campaign=" .. paperboat.get_campaign_id() .. ")")

-- Track current map and Pit of 100 Trials floor state (in-memory for v1).
local state = {
    current_map = "",
    pit_floor = 0,
}

paperboat.on("on_map_load", function(map_name)
    state.current_map = map_name
    local floor = string.match(map_name, "^pit_(%d+)$")
    if floor then
        state.pit_floor = tonumber(floor) or 0
        paperboat.log("PMMQ: Entering Pit of 100 Trials floor " .. tostring(state.pit_floor))
    end
end)

-- Register shared world EVT helper stubs discovered in PMMQ 1.5.1.1 (0x8040be90 / 0x8040bef0)
-- so lifted world EVT bundles bind cleanly without hitting __unresolved__.
paperboat.evt.register_api("sub_8040be90", function(is_initial)
    return paperboat.evt.DONE2
end)

paperboat.evt.register_api("sub_8040bef0", function(is_initial)
    return paperboat.evt.DONE2
end)

-- Battle damage / defense hooks: placeholder passthroughs ready for per-badge rules.
paperboat.on("on_enemy_attack_damage", function(actor_type, damage)
    return damage
end)

paperboat.on("on_partner_attack_damage", function(partner_type, target_type, damage)
    return damage
end)

paperboat.on("on_actor_defense_check", function(actor_type, element_flags, defense)
    return defense
end)
