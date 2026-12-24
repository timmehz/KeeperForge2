# Creatures sliding (ice)

`IModGame::SlideCreature`, CreatureSlide.cpp, for the Christmas mod's ice (2026-12-02). Tested in game 2026-12-03.

## What the game has [verified in the assembly]
- Every thing that moves has a speed (+ 0x104, + 0x108, z + 0x10C) kept from turn to turn and one for this turn only (+ 0x110).
  Its turn (0x4B2030) moves it by a 16th of their sum, in steps, and stops at solid tiles and closed doors (the speed is then
  0); then the kept speed loses its friction (+ 0x11E, a share of 0x1000; a creature's is its type's data + 0x690).
- It also tells the creature's path walker where it now is (+ 0x1A8, 16 times the position), so it walks on from there.
- A creature's turn (0x488930) does that at 0x48A204, and walks along its path after it unless 0x4739C0 is not 0.
- A look's animation goes on in 0x4B3AD0 (thing + 0x44): the last frame at + 0x30, the present one at + 0x34.

## What SlideCreature does
- It sets the kept speed for the coming turn, 0x4739C0 answers 1 for that creature (no walking), and 0x4B3AD0 is left out for it
  (the same frame twice, so nothing is blended). Nothing is moved by hand.
- A creature not asked for again the next turn has its speed set to 0 and walks on.
- Its state machine goes on as ever: it only walks and moves its limbs again after the glide. Glides are short, so it does not
  matter that a fight or a job waits a moment.
- Nothing of it is saved: a game saved during a glide goes on without the rest of it, the same on every machine.

## The Christmas mod's ice
- A block of ice is a Rock tile (terrain 2) drawn with other meshes (IModMeshes::ReplaceTile, "ROCK WALL" and "ROCK TOP"); which
  ones are ice is worked out from their place. Fog, rock smoothing and digging marks work as for any rock.
- It is never reinforced (`IModEvents::OnReinforce`) [tested in game]. An Imp looks for walls with 0x453E90 and goes
  on, works and finishes by 0x453DC0, both thiscall (tile, player tag): solid, not impenetrable, nobody's, no gold in it (terrain
  data + 0x185), beside the player's claimed floor [verified in the assembly]. Both are hooked and also ask the mod.
- A dug block leaves an object on the floor (mod-objects.md), which the game saves; that marks the tile as slippery.
- On it a walking creature glides the way it was going for 3 to 6 turns, less each turn, then keeps its footing for 2 to 5.
  Never into water or lava, and not creatures in the air or in a hand.

## Holding a creature (IModGame::HoldCreature) [tested in game]
For the Tycoon mod's queues and rides (2026-12-05), in CreatureSlide.cpp beside the glides, as both keep a creature from walking.
- [verified in the assembly] A creature's turn calls its think (0x476FC0, fastcall (state block)) at 0x48A030 unless it is possessed
  (+ 0x3E6 bit 0x80). The think starts with a suspend counter (state block + 0x44, the game's "SuspendTime"): not 0, it counts it
  down and returns 1, doing nothing else. Every state change (0x476D30) sets that counter to 0, and while it is not 0 the creature's
  animation is frozen too (0x48BF88), so it is not used: a held creature would come free at the first state change and stand
  like a statue.
- Instead the think is hooked: for a held creature it returns 1 at once, as a suspended one. 0x4739C0 (CreatureSkipsWalking,
  already hooked for glides) answers 1 for it, so nothing walks it along an old path. Its animation goes on.
- Holding first sets state 1 (idle) through 0x476D30 and clears its kept speed. A possessed creature is never held (it is let go if
  it becomes possessed); one gone is let go before the next turn. WalkCreatureTo lets a held creature go once its walk has started.
- Kept by tag and creature, not saved: after loading a game nothing is held, the same on every machine.
