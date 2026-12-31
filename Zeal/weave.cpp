#include "weave.h"

#include "callbacks.h"
#include "game_functions.h"
#include "game_structures.h"
#include "zeal.h"

Weave::Weave(ZealService *zeal) {
  zeal->callbacks->AddGeneric([this]() { tick(); });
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
  auto self = Zeal::Game::get_self();
  last_attack_timer = (self && self->ActorInfo) ? self->ActorInfo->AttackTimer : 0;
}

void Weave::disable() { enabled = false; }

void Weave::reset() {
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

  if (!Zeal::Game::get_target() || !Zeal::Game::is_autoattacking()) {
    // Keep the baseline current while idle so resuming combat doesn't look like a fresh swing edge.
    last_attack_timer = actor_info->AttackTimer;
    if (state == State::PrimaryOff) try_reequip();
    return;
  }

  // Detect a primary swing firing: ActorInfo->AttackTimer advances each time a swing lands.
  DWORD attack_timer = actor_info->AttackTimer;
  bool swing_fired = (attack_timer != last_attack_timer);
  last_attack_timer = attack_timer;

  // Confirm the edge was really a melee blow with the weapon in hand, not a ranged shot or a
  // non-swing timer bump: ActorInfo->LastAttack reports the last swing type. Because we only reach
  // this in PrimaryOn (weapon equipped), a confirmed melee edge is a landed primary-weapon hit.
  BYTE last_attack = actor_info->LastAttack;
  bool primary_hit_landed = swing_fired && last_attack != kLastAttackNone && last_attack != kLastAttackRanged;

  //Zeal::Game::print_chat("Weave: attack_timer=%d, swing_fired=%d, last_attack=%d, state=%d, until_reequip=%lld",
  //                       attack_timer, swing_fired, last_attack, (int)state,
  //                       state == State::PrimaryOff ? (long long)(reequip_deadline_tick - GetTickCount64()) : 0);

  if (state == State::PrimaryOn) {
    // Unequip right after the primary blow lands (max headroom), opening the window for the fists to
    // land extra fast swings before the weapon comes back for its next blow.
    if (primary_hit_landed) {
      try_unequip();
    }
  } else {
    // Re-equip once the wall-clock deadline (set at stow time) is reached. This is immune to the
    // server-driven fist swings that reset ActorInfo->AttackTimer, which is why we don't poll the
    // live swing-time-left here.
    if (GetTickCount64() >= reequip_deadline_tick) {
      try_reequip();
    }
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

  // Schedule the re-equip to land kReequipLeadMs before the next (fist) swing would, matching the
  // old fist-timer intent but off a wall clock so server fist swings can't starve it. With the slot
  // now empty, get_primary_swing_delay_ms() returns the fist delay. Clamp to avoid the past.
  int fist_delay = Zeal::Game::get_primary_swing_delay_ms();
  int dwell = fist_delay > kReequipLeadMs ? fist_delay - kReequipLeadMs : 0;
  reequip_deadline_tick = GetTickCount64() + dwell;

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

  return true;
}
