#pragma once

#include <Windows.h>

// Fistweave helper: while enabled and auto-attacking, swaps the primary weapon out right after a
// mainhand swing (so the next swing lands with fists) and back in after the fist swing, driven off
// the real swing clock so no mainhand swing is ever lost. Owned by ZealService so it outlives the
// AutoMonk handler and can always finish returning the weapon when weaving is turned off.
class Weave {
 public:
  Weave(class ZealService *zeal);
  ~Weave();

  void enable();   // Begin weaving (AutoMonk::start when the "weave" arg is present).
  void disable();  // Stop weaving and request the primary be returned to its slot.

 private:
  static constexpr int kPrimarySlot = 13;  // Global slot ID of the primary weapon.
  static constexpr int kReequipLeadMs = 300;

  static constexpr BYTE kLastAttackNone = 0;
  static constexpr BYTE kLastAttackRanged = 11;

  enum class State { PrimaryOn, PrimaryOff };

  void tick();         // Registered on the main loop; runs the swap state machine.
  bool try_unequip();  // Stash the primary into an empty inventory slot.
  bool try_reequip();  // Return the stashed primary to the primary slot.
  void reset();        // UI reinit / zone / character select safety.

  bool enabled = false;
  State state = State::PrimaryOn;
  int stored_slot = -1;           // Where the primary was stashed (-1 = none).
  int stored_item_id = 0;         // ID of the stashed primary, for re-equip fallback.
  DWORD last_attack_timer = 0;    // Last seen ActorInfo->AttackTimer, for swing-edge detection.
  ULONGLONG reequip_deadline_tick = 0;  // GetTickCount64() at/after which the stowed primary goes back.
  ULONGLONG last_error_time = 0;  // Throttles the "no empty slot" failure message.
};
