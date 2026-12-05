/*
 Copyright (c) 2026 ZeroSpades developers.

 This file is part of ZeroSpades, a fork of OpenSpades.

 ZeroSpades is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.

 ZeroSpades is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with ZeroSpades.  If not, see <http://www.gnu.org/licenses/>.
 */

#pragma once

#include <cstdint>
#include <vector>

#include "ILocalEntity.h"
#include <Core/Math.h>
#include <Core/RefCountedObject.h>

namespace spades {

	namespace client {
		class Client;
		class GameMap;
		class IAudioChunk;
		class IModel;
		class NetPacketReader;

		/** One piece of the boss ball as the Smoke wire sends it, its
		 * angles already decoded: the outfit it was taken from
		 * (variant, in the wire's fixed order 0 ZombieGrunt1, 1
		 * ZombieGrunt2, 2 ZombieGrunt3, 3 ZombieBoomer, 4 ZombieLeaper,
		 * 5 ZombiePurple, 6 ZombieSpitter, 7 ZombieTank, 8
		 * ZombieYellow), which of the six parts it is (0 Torso, 1 Head,
		 * 2 Arm, 3 ArmRight, 4 Leg, 5 LegRight), whether it is still
		 * attached, its place on the ball as theta (round the vertical
		 * from +Y toward +X) and phi (the latitude, positive up), and
		 * its own tilt orient (round its outward axis). Parsed by the
		 * module's HandleSmokeSub (below), applied by
		 * BossEntity::ApplyServerBosses. */
		struct ServerBossPiece {
			std::uint8_t variant = 0;
			std::uint8_t part = 0;
			bool alive = true;
			float theta = 0.0F;   // radians
			float phi = 0.0F;     // radians, positive up
			float orient = 0.0F;  // radians, round the outward axis
		};

		/** One boss ball complete: the centre, the bearing it rolls on,
		 * the roll's angular speed, whether it hunts a player, its
		 * health, and every piece attached to it. */
		struct ServerBoss {
			std::uint8_t id = 0;  // wire id, 1..255
			float x = 0.0F, y = 0.0F, z = 0.0F;  // the centre, world blocks
			float yaw = 0.0F;    // the bearing, radians, 0 = +Y
			float omega = 0.0F;  // the roll speed, rad/s
			bool chase = false;
			bool fury = false;  // bit 1 of the chase byte: the fury phase
			std::uint16_t hp = 0, hp_max = 0;
			std::vector<ServerBossPiece> pieces;
		};

		/** The same ball between full updates: the light rolling state
		 * the server sends at a tenth of a second. */
		struct ServerBossMove {
			std::uint8_t id = 0;
			float x = 0.0F, y = 0.0F, z = 0.0F;
			float yaw = 0.0F;
			float omega = 0.0F;
			bool chase = false;
			std::uint16_t hp = 0;
			bool fury = false;
		};

		// The module's subs on the Smoke channel: the client half of the
		// boss module's protocol, owned by the server half (Training/
		// Boss.h). Smoke.cpp knows only these names; the parsing is the
		// module's own, below.
		namespace boss {
			constexpr std::uint8_t kSubFull = 7;    // full state, pieces included
			constexpr std::uint8_t kSubMove = 8;    // the light rolling state
			constexpr std::uint8_t kSubDamage = 9; // damage, sent to the shooter

			/** The module's three subs, parsed in one place: the packet
			 * id and the sub byte are already eaten by the Smoke
			 * dispatcher, so what is read here is the body alone - the
			 * full boss list, the rolling state, the damage sent to the
			 * shooter alone. Defined in BossEntity.cpp. */
			void HandleSmokeSub(std::uint8_t sub, NetPacketReader &reader,
			                    Client &client);
		}

		/** The boss ball: an agglomerate of zombie parts the server
		 * rolls at the players, drawn as one tumbling sphere of
		 * models. The server owns the ball - where it is, which way it
		 * rolls, what it is made of - and sends it on the wire; this
		 * entity only draws what the wire says, the sentry gun's own
		 * discipline: the full state (Boss) replaces the pieces, the
		 * light state (Boss Move) steers the ball between the wholes,
		 * and what the list does not name is not standing.
		 *
		 * The pieces are the game's own zombie outfits, no new asset:
		 * Models/Player/Custom/<outfit>/{Torso,Head,Arm,ArmRight,
		 * Leg,LegRight}.kv6, nine outfits in one exemplar of six parts
		 * each, 54 draws. Every registration is guarded, as the sentry
		 * gun's is: a missing file leaves that piece undrawn, never the
		 * game down.
		 *
		 * The roll is the client's own: the wire sends the bearing and
		 * the angular speed, and the entity turns its whole frame by
		 * the speed about the axis the bearing names, so the ball
		 * tumbles the way the server says it rolls. Purely cosmetic;
		 * the fork's client only. */
		class BossEntity : public ILocalEntity {
			Client &client;

			std::uint8_t wireId = 0;  // wire id of this ball

			// the nine outfits' six parts: [variant][part], null when
			// the file was absent (that piece is simply not drawn)
			Handle<IModel> models[9][6];

			// the ball's centre, eased toward the wire's last position
			Vector3 position;
			Vector3 target;
			bool positioned = false;  // false until the first packet snaps it

			// the roll: the wire's bearing and speed, the frame the
			// client turns by them (an accumulated rotation, so a turn
			// of the bearing never snaps the ball round)
			float moveYaw = 0.0F;
			float omega = 0.0F;
			Matrix4 orientation;

			// seconds since the ball spawned: the limb ragdoll wobble
			// keys its swing on it, each piece its own phase
			float age = 0.0F;

			// blood trail accumulator: whole drops out of a fractional
			// rate, so the pour never stutters
			float bloodCarry = 0.0F;
			// ambient loops: boss1 while it walks, boss2 during the
			// fury; registered once, retrigged every sample its own
			// length - the audio device has no loop primitive, so the
			// clock plays the sample again
			float ambientTimer = 0.0F;
			bool ambientTried = false;  // registered, or found absent
			Handle<IAudioChunk> calmLoop, furyLoop;

			bool chase = false;
			std::uint16_t hp = 0, hp_max = 0;
			bool fury = false;  // the wire says the fury, the loop plays it
			std::vector<ServerBossPiece> pieces;
			// the tentacles: the strands riding the limbs' own
			// bearings. The client alone owns them: the wire never
			// carries them, for they touch nothing and decide
			// nothing - and seeded off the wire, every client
			// grows the same set
			Handle<IModel> tentacleModel;

			// the seeker tentacles' envelope: 1 while the player stands
			// within the trigger range, easing to 0 once they leave
			// it; the pulse inside it is clocked by age
			float seekGrowth = 0.0F;

			bool dead = false;  // the wire took it down: swept by Update

			// removed without a burst (cg_bossServer turned off):
			// a console setting, not a death
			bool hushed = false;

			// all the server's live balls by wire id; entries remove
			// themselves in the destructor
			static std::vector<BossEntity *> s_serverBosses;

			// MUST match boss::kRadius on the server (Sources/Training/
			// Boss.h): the pieces are placed by it, and the roll speed
			// the wire carries is a speed over THIS radius.
			static constexpr float kBossRadius = 2.8F;
			// how fast the centre eases toward the wire position, per second
			static constexpr float kFollow = 12.0F;

			// the seeker tentacles' pace, growth per second: full
			// extension in about 0.6 s, twice the seeded tentacles'
			// own (their extension runs about 1.2 s)
			static constexpr float kSeekGrowRate = 1.7F;

			// the seekers' pulse period: one quick extension and one
			// quick retraction a cycle, at twice the seeded tentacles'
			// pace
			static constexpr float kSeekPulse = 1.2F;

			public:
			BossEntity(Client &client, std::uint8_t wireId);
			~BossEntity();

			/** The whole set of the server's balls, as the Smoke wire
			 * sends it: replaces everything - what the list does not
			 * name is not standing. Spawns the balls, places their
			 * pieces, takes down the ones that died. */
			static void ApplyServerBosses(Client &client,
			                               std::vector<ServerBoss> list);
			/** The light rolling state of the standing balls: steers
			 * the centres, the bearings and the roll speeds. */
			static void ApplyServerBossMoves(Client &client,
			                                 std::vector<ServerBossMove> list);

			/** The ball's hide, offered to anything that flies:
			 * whether the segment from `from` to `to` meets a standing
			 * ball, and where it first crosses its skin. When
			 * `outNormal` is given it carries the skin's outward
			 * normal there, for a bounce to turn about.
			 * @return false when no ball stands in the way. */
			static bool SegmentMeetsBoss(const Vector3& from,
			                             const Vector3& to,
			                             Vector3& outAt,
			                             Vector3* outNormal = nullptr);

			/** @return false when the entity should be removed. */
			bool Update(float dt) override;
			void Render3D() override;

			private:
			/** The game's own zombie outfits, guarded one by one: a
			 * missing file leaves the piece undrawn. */
			void LoadModels();
			/** The tentacles drawn: one strand per fourth limb piece, along
			 * the limb's own bearing, curling at its free end,
			 * born in the ball's heart, reaching out to its
			 * full extension and pulling back into the heart
			 * on its own pulse - quick out and quick
			 * back, a long quiet between shows, three times as
			 * fast in the fury. The
			 * segment kv6 drawn again along each strand, its
			 * neutral voxels recoloured - red at rest, the
			 * Boomer head blink in the fury; nothing here
			 * reads or writes the wire.
			 *
			 * Two more tentacles aim at the local player while they
			 * stand within cg_bossSeekRange blocks of the boss: five
			 * eighths of the length of the rest, pulsing in and out
			 * at twice their pace, each offset to its own side of
			 * the aim and curling at its free end, the curl redrawn
			 * every pulse. */
			void RenderTentacles();
			/** One drop of the trail: blood out of the ball's centre,
			 * a jittered dark red sprite flung a random way, the
			 * game's own gore particle look. */
			void SpawnBlood(GameMap& map);
			/** Damage gush: `drop` health lost in one wire packet,
			 * sent at once in blood, the more the harder the hit. */
			void SpawnHurtBlood(int drop);
			/** The ball's voice: boss1 while walking and boss2 during
			 * the fury: retrigged from Update, because the audio
			 * device has no loop primitive. */
			void UpdateAmbient(float dt);
			/** One ball's full state: the pieces it carries, its
			 * health, and - the first packet it ever gets - its
			 * seat. */
			void ApplyFull(const ServerBoss &b);
			/** The ball between full updates: the eased-to centre, the
			 * bearing, the roll speed, the health. */
			void ApplyMove(const ServerBossMove &m);
			/** Find the live ball the wire knows by this id, null when
			 * none. */
			static BossEntity *FindById(std::uint8_t wireId);
			/** One piece's drawn frame: the model it wears, the matrix
			 * it is drawn with on the ball (ragdoll swing included)
			 * and its outward direction. @return false when the piece
			 * draws nothing (absent, malformed or modelless). The one
			 * place the ball's composition is read, so the burst flies
			 * its pieces from where the eye last saw them. */
			bool PieceFrame(const ServerBossPiece &p,
			                Handle<IModel> &outModel, Matrix4 &outMat,
			                Vector3 &outOutward) const;
			/** The ball's death, sent at once: every attached piece
			 * blown the way it pointed out, and the chunks of the
			 * mass between them (BossBurstEntity). */
			void Burst();
			/** Take an entity down through the world's entity list:
			 * marks it dead and lets the next Client update sweep it.
			 * `quiet` skips the death burst - a console setting, not
			 * a death. */
			void MarkDead(bool quiet = false) {
				dead = true;
				hushed = quiet;
			}
		};
	} // namespace client
} // namespace spades
