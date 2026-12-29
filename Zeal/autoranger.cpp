#include "autoranger.h"

#include <format>
#include <regex>

#include "callbacks.h"
#include "chat.h"
#include "commands.h"
#include "game_addresses.h"
#include "game_functions.h"
#include "hook_wrapper.h"
#include "string_util.h"
#include "zeal.h"

#include "autofire.h"

void ForwardCommand(std::string cmd);

void AutoRanger::enable() {
  auto_ranger = true; 
  state = Idle;

  spell_helper.search_spells(spellset);
  if (spell_helper.missing_spell(spellset)) {
    Zeal::Game::print_chat("AutoRanger: Missing \"Esnare\", \"Eagle Eye\" or \"Nature's Precision\".");

    if (cast_snare && snare.gem == -1) {
      disable();
      return;
    }
    if (cast_buffs && (eagle.gem == -1 || precision.gem == -1)) {
      disable();
      return;
    }
  }

  Zeal::Game::print_chat("AutoRanger habilitado: Snare: %s, Buffs: %s", 
      cast_snare ? "ON" : "OFF",                         
      cast_buffs ? "ON" : "OFF");
}

void AutoRanger::disable() {
  state = Idle;
  auto_ranger = false;
  cast_snare = false;
  cast_buffs = false;
  current_target = kResetTarget;
  spell_helper.reset_spells(spellset);
  rebuff_avatar = false;
  primal_bow_slot = -1;
}

void AutoRanger::handle_chat(const char *message, int color_index) {
  if (!auto_ranger || !message) return;
  if (state == Buff) return;

  auto target = ChatHelper::assist_listener(message);
  if (!target.empty()) {
    Zeal::Game::print_chat(std::format("AutoRanger: Assisting on {}", target));
    Zeal::Game::set_target(nullptr);
    current_target = kResetTarget;
    ForwardCommand(std::format("/assist {}", target));
    last_interval_time = GetTickCount64();
    state = Face;
  }

  if (ChatHelper::stop_assist_listener(message)) {
    Zeal::Game::print_chat("AutoRanger: Stopping assist.");

    ZealService::get_instance()->autofire->SetAutoFire(false, true);
    state = Idle;
  }
}

void AutoRanger::tick() {
  if (!auto_ranger) return;

  auto now = GetTickCount64();
  if (now - last_interval_time < kCheckIntervalMs) return;
  last_interval_time = now;

  // Check buffs fading if idle
  if (cast_buffs && state != Buff) {
    check_buffs();
  }

  // Check if bow's avatar is on
  if (cast_buffs && state != Buff) {
    check_avatar();
  }

  switch (state) {
    case Face:
      tick_face();
      break;
    case Snare:
      tick_snare();
      break;
    case Fire:
      tick_auto_fire();
      break;
    case Buff:
      tick_buff();
      break;
    case Idle:
    default:
      return;
  }
}

void AutoRanger::tick_face() { 

  auto target = Zeal::Game::get_target();
  if (!target) {
    Zeal::Game::print_chat("AutoRanger: Assist failed!");
    state = Idle;
    return;
  }

  current_target.entity = target;

  auto_face.face_target();
  if (cast_snare) {
    state = Snare;    
  } else {
    state = Fire;
  }
}

void AutoRanger::tick_snare() {
  if (spell_helper.cast_spell(snare)) {
    Zeal::Game::print_chat("AutoRanger: Esnared!");
    current_target.snared = true;
    state = Fire;
  }
}

void AutoRanger::tick_auto_fire() {
  ZealService::get_instance()->autofire->SetAutoFire(true, true);
  state = Idle;
}

void AutoRanger::tick_attack() { 

  auto target = Zeal::Game::get_target();
  if (!target) {
    state = Idle;
    return;
  }

  // If mob is below 75% health, try to snare it
  if (!current_target.snared && target && target->HpCurrent > (target->HpMax * 0.75)) {
    state = Snare;
    return;
  }

  // If mob is within 30 units, melee otherwise keep ranging
  Vec3 targer_position = target->Position;
  Vec3 player_position = Zeal::Game::get_self()->Position;

  float distance = player_position.Dist2D(targer_position);
  if (distance <= 30) {
    Zeal::Game::print_chat("AutoRager: Target cerca, autoattack on");
    Zeal::Game::do_autoattack(true);
  } else {
    Zeal::Game::print_chat("AutoRager: Target lejos, autoattack off");
    Zeal::Game::do_autoattack(false);
  }
}

void AutoRanger::tick_buff() {
  if (spell_helper.cast_spell(buff)) {
    state = Idle;
  }
}

void AutoRanger::check_buffs() {
  auto spell = SpellHelper::get_missing_or_fading_buffs({eagle, precision});
  if (spell.spell_id != -1) {
    Zeal::Game::print_chat("AutoRanger: Rebuffing...");
    buff = spell;
    state = Buff;

    return;
  }
}

void AutoRanger::check_avatar() {

  // Check if primal bow is equipped
  int slot = Zeal::Game::find_item_in_inventory(kPrimalBowId, true);
  auto is_primal_equipped = slot == Zeal::GameEnums::EquipSlot::Range + GAME_EQUIPMENT_SLOTS_START;

  // Primal is equipped and we are not rebuffing, do nothing 
  if (is_primal_equipped && !rebuff_avatar) {
    return;  
  }
  
  bool is_avatar_missing = SpellHelper::is_buff_missing_or_fading(avatar);

  // Primal is not equipped and avatar is missing, switch to primal bow
  if (!is_primal_equipped && is_avatar_missing) {

    Zeal::Game::print_chat("AutoRanger: Swapping to Primal bow");

    Zeal::Game::swap_inventory_slot_items_through_cursor(Zeal::GameEnums::EquipSlot::Range + GAME_EQUIPMENT_SLOTS_START, slot, false);

    primal_bow_slot = slot;
    rebuff_avatar = true;
    return;
  }

  // Avatar is buffed and primal is equipped, switch back to normal bow
  if (is_primal_equipped && !is_avatar_missing) {

    Zeal::Game::print_chat("AutoRanger: Swapping to regular bow");

    Zeal::Game::swap_inventory_slot_items_through_cursor(Zeal::GameEnums::EquipSlot::Range + GAME_EQUIPMENT_SLOTS_START, primal_bow_slot, false);

    primal_bow_slot = -1;
    rebuff_avatar = false;
    return;
  }
}

AutoRanger::AutoRanger(ZealService *zeal) {
  // Disable on zone transitions and character select.
  zeal->callbacks->AddGeneric([this]() { disable(); }, callback_type::CharacterSelect);
  zeal->callbacks->AddGeneric([this]() { disable(); }, callback_type::EndMainLoop);
  zeal->callbacks->AddGeneric([this]() { disable(); }, callback_type::EnterZone);

  // Hook all printed chat lines to match for combat data
  zeal->chat_hook->add_print_chat_callback(
      [this](const char *msg, int color_index) { return handle_chat(msg, color_index); });

  // Poll on each main loop iteration (same pattern as autoability).
  zeal->callbacks->AddGeneric([this]() { tick(); });

  zeal->commands_hook->Add("/autoranger", {"/ranger"}, "Assist, autofire and snare",
    [this](std::vector<std::string> &args) {
        int args_size = args.size();
        cast_snare = false;
        cast_buffs = false;

        if (args_size > 1) {
            if (Zeal::String::compare_insensitive(args[1], "off")) {
                Zeal::Game::print_chat("AutoRanger disabled.");
                disable();
                return true;
            }

            for (int i = 1; i < args_size; ++i) {
                if (Zeal::String::compare_insensitive(args[i], "snare")) {
                    cast_snare = true;
                } else if (Zeal::String::compare_insensitive(args[i], "buffs")) {
                    cast_buffs = true;
                }
            }
        }

        enable();
        return true;
    });
}

AutoRanger::~AutoRanger() {}
