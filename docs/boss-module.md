# The boss module, and how to port it

The boss ball is a suitcase: it asks nothing of any other file of the mode
it stands in, so a mode that was never touched by the tower defense
commits can stand a boss in by carrying six files and answering two small
interfaces. Nothing else of the mode needs to know the ball exists.

## The pak, the suitcase's own

The ball's assets ride a pak of their own, pak007-Boss.pak, packed from
the repo's Resources/Boss folder. It carries every file the module's
client asks for by name:

- the two ambient loops, `Sounds/Boss/Boss1.opus` and `Boss2.opus`
- the nine outfits' six pieces each, under
  `Models/Player/Custom/<outfit>/` (the zombie role skins' own files,
  mirrored: the base paks keep their copies for the modes that wear
  them as player skins)
- the burst's seven chunks, `Models/Effects/HeadBurst/Chunk1-7.kv6`, and
  its four sounds, `Sounds/Effects/HeadBurst/HeadBurst1-4.opus`

A mode that stands a boss in ships this pak beside its own; the module
owes nothing to the paks around it, and every registration is guarded,
so a file the pak lacks silences or hides that one piece without
touching the game.

## The files

Server side (Training/):
- `Boss.h` / `Boss.cpp` - the brain, the composition and the walk, plus
  the wire it owns: the Smoke channel's subs 7, 8 and 9 (`kSubFull`,
  `kSubMove`, `kSubDamage`) and their writers (`boss::write_full`,
  `boss::write_move`, `boss::write_damage`). `Protocol.h` knows none of
  them.

Client side (Client/):
- `BossEntity.h` / `BossEntity.cpp` - the drawn ball and the parsing of
  the module's three wire words (`boss::HandleSmokeSub`), so Smoke.cpp
  holds nothing of the ball but the names of its subs.
- `BossBurstEntity.h` / `BossBurstEntity.cpp` - the death burst: the
  pieces blown out and the chunks of the mass between them.

The client's CMake GLOBs with CONFIGURE_DEPENDS, so the new files are
picked up on their own.

## The host contract, two interfaces

`boss::Host` (Boss.h), the wire and the kitchen - the host mode speaks:
- `boss_spit(from, aim)` - one acid bolt on the spitter's arc
- `boss_head(from, aim)` - a boomer's head on the same arc, its wick the
  client's own show
- `boss_crush(at, radius)` - the melee's hurt, no one's hand on the ledger
- `boss_dig(x, y, z_from, z_to)` - the breaker's stroke on one column
- `boss_smoke(style, at, ...)` - every tell's smoke word

`boss::Nav` (Boss.h), the field it walks:
- `next_step(x, y, z, tx, ty, tz)` - where a walker at that column steps
  next. The tower defense mode answers with the horde's field; any
  navigation the host mode already owns will do.

## The hook points in the host mode

In the training server all of it is one feature,
`Sources/Training/Bosses.h` / `Bosses.cpp` (`feature::Bosses`): it is the
`boss::Host` and `boss::Nav`, owns the `BossWorld`, answers `/boss`, ticks
after the horde and the guns, and reads the players' gun rays. The other
features reach it through `World::bosses` (null in a mode without it): the
turrets fire on a ball when no walker is in range (Turrets.cpp), the waves
stand the tranches (Waves.cpp), and the server's grenade code asks it for
the hides and the blast (`balls()`, `blast()`, `head_burst()`). A mode
adds it with `features.add<feature::Bosses>(*this)`.

- Spawn and clear: `BossWorld::spawn` at the mode's own boss moments
  (the tower defense: `/boss`, and every 10th wave past 20 a slice of
  balls), `clear()` when the mode resets.
- The tick: `BossWorld::tick(nav, solid_map, people, host, now, dt)` once
  a server tick, `hurt(id, amount, now)` whenever the mode's own damage
  lands on a ball (guns' raycast, blasts, turrets).
- The wire: send `boss::write_full` to every connection that claimed the
  Smoke extension at once when a ball stands or falls and whole again
  every five seconds; `boss::write_move` at a tenth of a second a word
  while they roll; `boss::write_damage` to the shooter alone, the tick
  its damage lands. A connection still loading is owed the whole held
  with its state.
- The hides (optional): grenades bounce and rockets burst on the ball's
  skin when the mode's own projectile code asks it
  (`BossEntity::SegmentMeetsBoss` client side, the server's own raycast
  against `kRadius` server side).

## The client surface

- Three thin cases in Smoke.cpp's dispatcher that hand the body to
  `boss::HandleSmokeSub` - the only edit to an existing client file.
- `Client::ApplyBossDamage` (Client.h) - one method on the client, for
  the module's hurt word rides the fork's Damage Markers.
- Settings the whole fork shares: `cg_particles`, `cg_blood`,
  `cg_bodyBurstGore`, `cg_damageIndicators`; the module's own:
  `cg_bossScale`, `cg_bossServer`, `cg_bossRagdoll`.
- Models: no asset new - the game's own zombie outfits,
  `Models/Player/Custom/<outfit>/`, nine outfits, 54 pieces.

## The wire

Smoke channel (`PacketId::Smoke`), subs owned by the module:
- sub 7 `kSubFull`: count(1) then each ball whole - id(1) x(2) y(2) z(1)
  yaw(1) roll(1) chase(1) hp(2) hp_max(2) piece-count(1) and every piece
  as 4 bytes (variant/part/life packed in one, then three angles). The
  whole set, replacing everything before; count 0 says none stand.
- sub 8 `kSubMove`: count(1) then each ball's light state - id(1) x(2)
  y(2) z(1) yaw(1) roll(1) chase(1) hp(2). A tenth of a second a word.
- sub 9 `kSubDamage`: id(1) damage(2) x(2) y(2) z(1) - said to the
  shooter alone, the number the server itself applied.

Places: x and y in eighths of a block, z in quarters. Bearings: 128
steps round from +Y. A client that knows a sub not drops it, as any
unknown sub - so a server may stand bosses in before every client that
will face them has the module.
