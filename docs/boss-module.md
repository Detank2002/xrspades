# The boss ball, client module

The boss ball: an agglomerate of zombie parts, torn from every outfit the
server dresses, rolled into one sphere that walks in on its own limbs,
tumbles as it rolls and blows apart into its pieces when it dies. This
module draws what the server says - the server owns the ball, where it
is, which way it rolls, what it is made of - and draws nothing the wire
did not say. It is a suitcase: it asks nothing of any other client file
beyond the hooks listed at the bottom, so it travels into any client of
this fork family as is.

## The files

- `Sources/Client/BossEntity.h` / `BossEntity.cpp` - the drawn ball:
  the pieces seated on the sphere, the tumble, the blood it sheds as it
  rolls, the hurt number said to the shooter, and the module's own
  parsing of its three wire words (`boss::HandleSmokeSub`).
- `Sources/Client/BossBurstEntity.h` / `BossBurstEntity.cpp` - the
  death burst: every piece blown the way it pointed out, a handful of
  chunks of the mass between them, blood at the impacts, a low boom.
- `docs/boss-module.md` - this file.

New files are picked up on their own: `Sources/CMakeLists.txt` GLOBs
`Client/*.cpp` and `Client/*.h`.

## The wire

The Smoke extension's channel: packet id 127 (extension id 0x3F), sent
only to connections that claimed the extension, as every smoke word is.

Subs 7, 8 and 9 are the boss module's own. A client that knows them not
drops them on arrival, as any unknown sub - so a server may stand
bosses in before every client that will face them carries this module,
and a client that carries it simply sees nothing until one stands.

- **sub 7, the whole** (`kSubFull`): count(1), then each ball whole -
  id(1) x(2) y(2) z(1) yaw(1) roll(1) chase(1) hp(2) hp_max(2)
  piece-count(1), then every piece as 4 bytes: variant, part and life
  packed in one, then the three angles of its place and tilt on the
  ball. The whole set replaces everything sent before: a count of 0 is
  a whole truth too - none stand. Send it at once when a ball stands
  or falls, and whole again every five seconds, so a client that
  finishes loading mid-game is never left staring at a ball it cannot
  see.
- **sub 8, the roll** (`kSubMove`): count(1), then each ball's light
  state - id(1) x(2) y(2) z(1) yaw(1) roll(1) chase(1) hp(2). The
  place, the bearing and the roll speed while it rolls, at a tenth of a
  second a word; the client owns the tumble between the words.
- **sub 9, the hurt** (`kSubDamage`): id(1) damage(2) x(2) y(2) z(1) -
  said to the shooter alone, the number the server itself applied, at
  the place the shot met the ball. The damage numbers' own source: the
  client owes no prediction of its own on a ball whose hide only the
  server reads. One number a ball: the shots of a burst pile onto it.

Places: x and y in eighths of a block, z in quarters (z down, as
everywhere here). The bearing: 128 steps round from +Y, positive toward
+X (`round((atan2(dx, dy) degrees + 180) * 128 / 360)` and 127). The
roll speed: 32ths of a radian a second. The pieces: variant 0..8 =
ZombieGrunt1, ZombieGrunt2, ZombieGrunt3, ZombieBoomer, ZombieLeaper,
ZombiePurple, ZombieSpitter, ZombieTank, ZombieYellow; part 0..5 =
Torso, Head, Arm, ArmRight, Leg, LegRight; alive in the packed byte's
bit 0; theta 256 steps round the vertical from +Y toward +X; phi 255
steps from -90 (south pole) to +90 (north pole), positive up; orient
256 steps of the piece's own tilt round its outward axis.

The ball's radius must be the same number on both sides (the pieces are
hung by it, and the roll speed the wire carries is a speed over this
radius): 2.8 blocks in the reference server.

## The settings

The module's own: `cg_bossScale` (the pieces' render scale, "0.1"),
`cg_bossServer` ("1"; 0 = draw none, the console's mercy),
`cg_bossRagdoll` ("1"; the limbs wobble like rags), `cg_bossRagAmp`,
`cg_bossRagFreq`, `cg_bossBlood` ("1"; blood pours as it rolls),
`cg_bossBloodRate`, `cg_bossXray` ("1"; the silhouette shows through
walls, drawn black), `cg_bodyBurstGore` ("1"; the death burst, defined
by the module here).

Shared with the rest of the game: `cg_particles`, `cg_blood`,
`cg_headshotGoreVolume`, `cg_damageIndicators`.

## The models

No asset new: the pieces are the game's own zombie outfits,
`Resources/Models/Player/Custom/<outfit>/{Torso,Head,Arm,ArmRight,
Leg,LegRight}.kv6`, nine outfits in one exemplar of six parts each,
54 draws. Every registration is guarded: a missing file leaves that
piece undrawn, never the game down.

## The hooks (all this PR touches besides the new files)

- `Smoke.cpp`: three thin cases in the Smoke dispatcher that hand the
  body to `boss::HandleSmokeSub`, and the include. The dispatcher knows
  no word of the ball beyond the names of its subs.
- `Client.h`: `Client::ApplyBossDamage(uint8_t bossId, int damage,
  const Vector3& position)`, the hurt number's landing in the game's
  own damage indicators - the one method the module asks of the
  Client, for the number rides the damage markers the fork already
  draws for players.

## The reference server

The server half - the brain, the walk, the phases, the whole choreography
of the war the ball wages - lives in the Seriuspadesx fork:
`SeriusOrg/Seriuspadesx`, branch `tower-defense`, `Sources/Training/
Boss.h` / `Boss.cpp`. It is the same suitcase server-side: two small
interfaces (the words it asks of its host, and the navigation field it
walks), everything else its own. A server that wants the ball can
either port it the same way or simply speak the three words above.
