#include "automonk.h"

#include "callbacks.h"
#include "chat.h"
#include "commands.h"
#include "game_addresses.h"
#include "game_functions.h"
#include "hook_wrapper.h"
#include "string_util.h"
#include "weave.h"
#include "zeal.h"

#include "chat_helper.h"

// Forward declaration from commands.cpp - executes a command bypassing the detour.
void ForwardCommand(std::string cmd);

void AutoMonk::enable() {

  bool buttons = find_hotbuttons();
  if (!buttons) {
    disable();
    return;
  }

  auto_monk = true;

  if (weave_enabled) {
    ZealService::get_instance()->weave->enable();
  }

  Zeal::Game::print_chat("Automonk habilitado: Weave: %s, Clickies: %s, Stop on Hit: %s", 
      weave_enabled ? "ON" : "OFF",
      clickies ? "ON" : "OFF",
      stop_on_hit ? "ON" : "OFF");
}

void AutoMonk::disable() {
  if (weave_enabled) ZealService::get_instance()->weave->disable();
  auto_monk = false;
  clickies = false;
  stop_on_hit = false;
  weave_enabled = false;
}



bool AutoMonk::find_hotbuttons() {
  if (!ButtonHelper::find_hotbuttons(buttons)) {
    Zeal::Game::print_chat("AutoMonk: Error, no se pudieron encontrar los hotbuttons.");
    return false;
  }

  if (!kick_button.button) {
    Zeal::Game::print_chat("AutoMonk: Error, hotbutton 'Flying Kick' no encontrado.");
    return false;
  }

  return true;
}

void AutoMonk::handle_chat(const char* message, int color_index) {
  return;  // Disabled for now, we will use the damage hook instead
  if (!auto_monk) return;
  if (!Zeal::Game::get_target() || !Zeal::Game::is_autoattacking()) return;

  auto enraged = ChatHelper::enrage_listener(message);
  if (enraged.empty()) return;

  auto target = Zeal::Game::get_target();

  Zeal::Game::print_chat("AutoMonk: Enraged message detected: %s", enraged.c_str());

  // Compare enraged with target name
  if (Zeal::String::compare_insensitive(target->Name, enraged)) {
    Zeal::Game::print_chat("AutoMonk: Your target %s enraged, carefull !", enraged.c_str());
    target_enraged = enraged;
  }
}

void AutoMonk::handle_damage(const Zeal::Packets::Damage_Struct* dmg) {
  // if (!auto_monk || !dmg || dmg->damage <= 0) return;  // Only landed hits count.
  if (!auto_monk || !dmg) return;  // Count missed hits too

  // Only react to melee swings, not spell/DoT/AE damage. Melee hits carry spellid == SPELL_UNKNOWN
  // (0xFFFF, i.e. -1 as INT16); any spell-sourced damage (including mob area spells) carries a real
  // spell id. This stops mob AE/DoT damage from falsely registering as an attacker.
  if (dmg->spellid != -1) return;

  auto* self = Zeal::Game::get_self();
  if (!self || dmg->target != self->SpawnId) return;  // Not us taking the hit.
  if (dmg->source == self->SpawnId) return;           // Ignore self-inflicted damage.

  // Only react to a mob (NPC) hitting us, not players or environmental damage.
  auto* source = Zeal::Game::get_entity_by_id(dmg->source);
  if (!source || source->Type != Zeal::GameEnums::NPC) return;

  attacking_mob = source;
}

void AutoMonk::tick() {
  if (!Zeal::Game::is_in_game()) return;

  if (!Zeal::Game::get_target() || !Zeal::Game::is_autoattacking()) {
    attacking_mob = nullptr;
    target_enraged.clear();

    return;
  }

  // Si el bicho nos pega , cancelar auto ataque
  if (stop_on_hit && attacking_mob) {
    auto* target = Zeal::Game::get_target();

    if (target && target->SpawnId == attacking_mob->SpawnId) {
      Zeal::Game::print_chat("AutoMonk: Tu target %s te esta pegando !", Zeal::Game::get_target()->Name);
      attacking_mob = nullptr;
      Zeal::Game::do_autoattack(false);

      return;
    }
  }

  // A mob hit us stop auto attacking && FD
  /* if (!target_enraged.empty() && hit_by_mob) {
    Zeal::Game::print_chat("AutoMonk: Tu target %s esta ENRAGED y te esta pegando !", target_enraged.c_str());

    hit_by_mob = false;
    target_enraged.clear();
    Zeal::Game::do_autoattack(false);

    if (fd_button.button && !fd_button.button->Checked) {
      ButtonHelper::click_button(fd_button);
    }

    return;
  }*/

  ULONGLONG now = GetTickCount64();

  // Flying Kick
  if (now - last_interval_time >= kCheckIntervalMs) {
    if (kick_button.button && !kick_button.button->Checked) {
      ButtonHelper::click_button(kick_button);
      return;
    }
  }

  // Epic Fists
  if (now - last_epic_time_time >= kUseEpicMs) {
    last_epic_time_time = now;
    int slot = Zeal::Game::find_use_item_by_name("Celestial Fists", true);
    // Use celestial fist hotbutton if available, otherwise try with useitem command.
    if (slot != -1) {
      Zeal::GameStructures::GAMEITEMINFO* out_item = nullptr;
      Zeal::Game::use_item(slot, false, &out_item);
    } else {
      ForwardCommand("/use Celestial Fists");
    }
  }

  if (clickies && now - last_use_item_time >= kUseItemRetryMs) {
    last_use_item_time = now;
    if (clickies_button.button) {
      ButtonHelper::click_button(clickies_button);
    } else {
      ForwardCommand("/use Ring of Dain Frostreaver IV");
    }
  }
}

AutoMonk::AutoMonk(ZealService* zeal) {
  // Disable on zone transitions and character select.
  zeal->callbacks->AddGeneric([this]() { disable(); }, callback_type::CharacterSelect);
  zeal->callbacks->AddGeneric([this]() { disable(); }, callback_type::EndMainLoop);
  zeal->callbacks->AddGeneric([this]() { disable(); }, callback_type::EnterZone);

  // Hook all printed chat lines to match for combat data
  zeal->chat_hook->add_print_chat_callback(
      [this](const char* msg, int color_index) { return handle_chat(msg, color_index); });

  // Poll on each main loop iteration (same pattern as autoability).
  zeal->callbacks->AddGeneric([this]() { tick(); });

  zeal->commands_hook->Add("/automonk", {"/monk"}, "Autokick and epic haste recast",
        [this](std::vector<std::string>& args) {
            int args_size = args.size();
            clickies = false;
            stop_on_hit = false;
            weave_enabled = false;

            if (args_size > 1) {
                if (Zeal::String::compare_insensitive(args[1], "off")) {
                    Zeal::Game::print_chat("AutoMonk disabled.");
                    disable();
                    return true;
                }

                for (int i = 1; i < args_size; ++i) {
                    if (Zeal::String::compare_insensitive(args[i], "clickies")) {
                        clickies = true;
                    } else if (Zeal::String::compare_insensitive(args[i], "weave")) {
                      weave_enabled = true;
                    } else if (Zeal::String::compare_insensitive(args[i], "hit")) {
                      stop_on_hit = true;
                    }
                }
            }

            enable();
            return true;
        });
}

AutoMonk::~AutoMonk() {
  if (weave_enabled) ZealService::get_instance()->weave->disable();
}