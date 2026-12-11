-- Clean-room PaperBoat Lua 5.4 Logic Pack for Paper Mario: Master Quest (1.5.1.x)
-- Zero Nintendo or Star Rod binary assets — uses only PaperBoat's public `paperboat` Lua API.
--
-- Disassembled & verified PMMQ 1.5.1.1 hook summary (46 core hooks + 17 world refs):
--   • 23 hooks: Star Rod N64 heap/DMA/ModFlags/EVT-sentinel boilerplate (handled natively by PaperBoat).
--   • 17 world refs -> 2 helpers (0x8040be90 / 0x8040bef0): equipped-badge scanner (ported below).
--   • 0x8040b090: Double Pain (badge 301 / 0x12D) + Last Stand (badge 273 / 0x111) damage formula (ported below).
--   • 0x8040bd20 / 0x8040bd80: 75% integer damage scaling `(dmg * 3) >> 2`.
--   • 0x8040b2d0 (9 menu hooks): MQ challenge-mode BP check (`byte == 16`).

paperboat.log("Loaded clean-room PMMQ 1.5.1.x Lua Logic Pack (campaign=" .. paperboat.get_campaign_id() .. ")")

local BADGE_LAST_STAND = 273  -- 0x111 ITEM_LAST_STAND
local BADGE_DOUBLE_PAIN = 301 -- 0x12D ITEM_DOUBLE_PAIN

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
        paperboat.log(
            "PMMQ: Entering Pit of 100 Trials floor "
                .. tostring(floor_num)
                .. " (best="
                .. tostring(math.max(best, floor_num))
                .. ")"
        )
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

-- Verified port of PMMQ helper 0x8040bef0 (if invoked directly from EVT):
paperboat.evt.register_api("sub_8040bef0", function(is_initial)
    local badge_id = paperboat.evt.get_arg(0)
    local equipped = paperboat.player.has_badge(badge_id) and 1 or 0
    paperboat.evt.set_var(0, equipped)
    return paperboat.evt.DONE2
end)

-- Verified port of PMMQ 0x8040b090 incoming player damage formula:
--   1. If Double Pain (badge 301) is equipped, double incoming damage.
--   2. If Mario is in Danger/Peril (HP < 6) and Last Stand (badge 273) is equipped,
--      halve incoming damage rounded up: (damage + 1) // 2.
paperboat.on("on_player_damage_received", function(damage)
    if damage <= 0 then
        return damage
    end
    local dmg = damage
    if paperboat.player.has_badge(BADGE_DOUBLE_PAIN) then
        dmg = dmg * 2
    end
    if paperboat.player.get_hp() < 6 and paperboat.player.has_badge(BADGE_LAST_STAND) then
        dmg = math.floor((dmg + 1) / 2)
    end
    return dmg
end)

paperboat.on("on_enemy_attack_damage", function(actor_type, damage)
    return damage
end)

paperboat.on("on_partner_attack_damage", function(partner_type, target_type, damage)
    return damage
end)

paperboat.on("on_actor_defense_check", function(actor_type, element_flags, defense)
    return defense
end)
