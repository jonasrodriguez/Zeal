#include "weave.h"

#include "callbacks.h"
#include "game_functions.h"
#include "game_structures.h"
#include "zeal.h"

Weave::Weave(ZealService *zeal) {
  zeal->callbacks->AddGeneric([this]() { tick(); });  // Default callback_type::MainLoop (every tick).
  zeal->callbacks->AddGeneric([this]() { reset(); }, callback_type::InitUI);
  zeal->callbacks->AddGeneric([this]() { reset(); }, callback_type::EnterZone);
  zeal->callbacks->AddGeneric([this]() { reset(); }, callback_type::CharacterSelect);
}

Weave::~Weave() {}

void Weave::enable() {
  enabled = true;
  state = State::PrimaryOn;
  stored_slot = -1;
  stored_item_id = 0;
  reequip_requested = false;
  auto self = Zeal::Game::get_self();
  last_attack_timer = (self && self->ActorInfo) ? self->ActorInfo->AttackTimer : 0;
}

void Weave::disable() {
  enabled = false;
  // Leave state/stored_* intact: while disabled, tick()'s safety path keeps returning the
  // primary to its slot until it succeeds, so the weapon is never left stowed.
  reequip_requested = (state == State::PrimaryOff);
}

void Weave::reset() {
  // UI reinit / zone / character select: stop weaving but keep any stashed-item tracking so the
  // safety re-equip still fires once transactions are allowed again.
  disable();
  last_attack_timer = 0;
}

void Weave::tick() {
  if (!enabled) {
    if (state == State::PrimaryOff) try_reequip();  // Finish returning the weapon after disable().
    return;
  }

  if (!Zeal::Game::is_in_game()) return;

  auto self = Zeal::Game::get_self();
  auto actor_info = self ? self->ActorInfo : nullptr;
  auto char_info = Zeal::Game::get_char_info();
  if (!self || !actor_info || !char_info) return;

  // Only weave while actively auto-attacking a target; otherwise keep the weapon equipped.
  if (!Zeal::Game::get_target() || !Zeal::Game::is_autoattacking()) {
    if (state == State::PrimaryOff) try_reequip();
    return;
  }

  // Finish a pending re-equip as fast as possible (retry every tick until it succeeds).
  if (reequip_requested) {
    if (try_reequip()) reequip_requested = false;
    return;
  }

  // Act only at a swing boundary: AttackTimer changes when a swing fires. Swapping right after a
  // swing leaves a full weapon/fist delay of headroom, so the swap never straddles a trigger.
  DWORD at = actor_info->AttackTimer;
  bool swing_fired = (at != last_attack_timer);
  last_attack_timer = at;
  if (!swing_fired) return;

  if (state == State::PrimaryOn) {
    try_unequip();  // Primary just swung -> go to fists for the next swing.
  } else {
    reequip_requested = true;  // Fist just swung -> return the primary (next tick).
  }
}

bool Weave::try_unequip() {
  auto item = Zeal::Game::get_inventory_item_from_global_slot_id(kPrimarySlot);
  if (!item) return false;  // Nothing equipped; don't weave.

  auto char_info = Zeal::Game::get_char_info();
  if (!char_info) return false;

  int empty_slot = Zeal::Game::find_empty_inventory_slot(char_info, item);
  if (empty_slot == -1) {
    ULONGLONG now = GetTickCount64();
    if (now - last_error_time >= 5000) {  // Throttle so a full inventory doesn't spam chat.
      last_error_time = now;
      Zeal::Game::print_chat("Weave: no empty inventory slot to stow %s; weaving paused.", item->Name);
    }
    return false;
  }

  const char *error = Zeal::Game::swap_inventory_slot_items_through_cursor(kPrimarySlot, empty_slot, false);
  if (error) return false;  // Busy / not ok to transact; retry at the next boundary.

  stored_slot = empty_slot;
  stored_item_id = item->ID;
  state = State::PrimaryOff;
  auto self = Zeal::Game::get_self();
  if (self && self->ActorInfo) last_attack_timer = self->ActorInfo->AttackTimer;
  return true;
}

bool Weave::try_reequip() {
  if (state == State::PrimaryOn) return true;  // Nothing stashed.

  int source = stored_slot;
  if (source <= 0 && stored_item_id) source = Zeal::Game::find_item_in_inventory(stored_item_id, false);
  if (source <= 0) {
    // Lost track of the stashed weapon; stop tracking so we don't spin forever.
    state = State::PrimaryOn;
    stored_slot = -1;
    stored_item_id = 0;
    return true;
  }

  const char *error = Zeal::Game::swap_inventory_slot_items_through_cursor(source, kPrimarySlot, false);
  if (error) return false;  // Busy / not ok to transact; retry next tick.

  state = State::PrimaryOn;
  stored_slot = -1;
  stored_item_id = 0;
  auto self = Zeal::Game::get_self();
  if (self && self->ActorInfo) last_attack_timer = self->ActorInfo->AttackTimer;
  return true;
}
