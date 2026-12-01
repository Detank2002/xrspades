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

		/** One torn-off part of the boss ball as the Smoke wire says it,
		 * its angles already decoded: the outfit it was torn from
		 * (variant, in the wire's fixed order 0 ZombieGrunt1, 1
		 * ZombieGrunt2, 2 ZombieGrunt3, 3 ZombieBoomer, 4 ZombieLeaper,
		 * 5 ZombiePurple, 6 ZombieSpitter, 7 ZombieTank, 8
		 * ZombieYellow), which of the six parts it is (0 Torso, 1 Head,
		 * 2 Arm, 3 ArmRight, 4 Leg, 5 LegRight), whether it still hangs
		 * on, its place on the ball as theta (round the vertical from
		 * +Y toward +X) and phi (the latitude, positive up), and its own
		 * tilt orient (round its outward axis), so the parts lie on
		 * the ball at every angle. Parsed by the module's own
		 * HandleSmokeSub (below), applied whole by
		 * BossEntity::ApplyServerBosses. */
		struct ServerBossPiece {
			std::uint8_t variant = 0;
			std::uint8_t part = 0;
			bool alive = true;
			float theta = 0.0F;   // radians
			float phi = 0.0F;     // radians, positive up
			float orient = 0.0F;  // radians, round the outward axis
		};

		/** One boss ball whole: the centre, the bearing it rolls on, the
		 * roll's angular speed, whether it hunts a player, its health,
		 * and every piece hanging on it. */
		struct ServerBoss {
			std::uint8_t id = 0;  // the wire's own name for it, 1..255
			float x = 0.0F, y = 0.0F, z = 0.0F;  // the centre, world blocks
			float yaw = 0.0F;    // the bearing, radians, 0 = +Y
			float omega = 0.0F;  // the roll speed, rad/s
			bool chase = false;
			bool fury = false;  // bit 1 of the chase byte: the fury phase
			std::uint16_t hp = 0, hp_max = 0;
			std::vector<ServerBossPiece> pieces;
		};

		/** The same ball between the wholes: the light rolling state the
		 * server says at a tenth of a second a word. */
		struct ServerBossMove {
			std::uint8_t id = 0;
			float x = 0.0F, y = 0.0F, z = 0.0F;
			float yaw = 0.0F;
			float omega = 0.0F;
			bool chase = false;
			std::uint16_t hp = 0;
			bool fury = false;
		};

		// The module's own words on the Smoke channel: the client half of
		// the boss module's suitcase, the subs the server half (Training/
		// Boss.h) owns. Smoke.cpp knows only these names; the parsing is
		// the module's own, below.
		namespace boss {
			constexpr std::uint8_t kSubFull = 7;    // the whole set, pieces
			constexpr std::uint8_t kSubMove = 8;    // the light rolling state
			constexpr std::uint8_t kSubDamage = 9; // the shooter's own number

			/** The module's own three words, parsed in one place: the
			 * packet id and the sub byte are eaten by the Smoke
			 * dispatcher already, so what is read here is the body alone
			 * - the balls whole, the rolling state, the hurt said to the
			 * shooter alone. Defined in BossEntity.cpp. */
			void HandleSmokeSub(std::uint8_t sub, NetPacketReader &reader,
			                    Client &client);
		}

		/** The boss ball: an agglomerate of zombie parts the server
		 * rolls down the way in, drawn as one tumbling sphere of
		 * models. The server owns the ball - where it is, which way it
		 * rolls, what it is made of - and says it to the wire; this
		 * entity only draws what the wire says, the sentry gun's own
		 * discipline: the whole state (Boss) replaces the pieces, the
		 * light state (Boss Move) steers the ball between the wholes,
		 * and what the list does not name is not standing.
		 *
		 * The pieces are the game's own zombie outfits, no asset new:
		 * Models/Player/Custom/<outfit>/{Torso,Head,Arm,ArmRight,
		 * Leg,LegRight}.kv6, nine outfits in one exemplar of six parts
		 * each, 54 draws. Every registration is guarded, as the sentry
		 * gun's is: a missing file leaves that piece undrawn, never the
		 * game down.
		 *
		 * The roll is the client's own: the wire says the bearing and
		 * the angular speed, and the entity turns its whole frame by
		 * the speed about the axis the bearing names, so the ball the
		 * eye follows tumbles the way the server says it rolls. Purely
		 * cosmetic; the fork's client only. */
		class BossEntity : public ILocalEntity {
			Client &client;

			std::uint8_t wireId = 0;  // the wire's own name for it

			// the nine outfits' six parts: [variant][part], null when the
			// file was absent (that piece simply does not hang on)
			Handle<IModel> models[9][6];

			// the ball's centre, eased toward the wire's last word
			Vector3 position;
			Vector3 target;
			bool positioned = false;  // false until the first word snaps it

			// the roll: the wire's bearing and speed, the frame the
			// client turns by them (an accumulated rotation, so a turn
			// of the bearing never snaps the ball round)
			float moveYaw = 0.0F;
			float omega = 0.0F;
			Matrix4 orientation;

			// the seconds the ball has lived: the limbs' ragdoll
			// wobble keys its swing on it, each piece its own phase
			float age = 0.0F;

			// the blood trail's own change counter: whole drops out
			// of a fractional rate, so the pour never stutters
			float bloodCarry = 0.0F;
			// the ambient loops: boss1 while it walks, boss2 while the fury
			// burns; registered once, retrigged every sample its own
			// length - the audio device has no word for a loop, so the
			// clock says the sample again
			float ambientTimer = 0.0F;
			bool ambientTried = false;  // registered, or found absent
			Handle<IAudioChunk> calmLoop, furyLoop;

			bool chase = false;
			std::uint16_t hp = 0, hp_max = 0;
			bool fury = false;  // the wire says the fury, the loop hums it
			std::vector<ServerBossPiece> pieces;

			bool dead = false;  // the wire took it down: swept by Update

			// the console's own mercy, not a death: down without a
			// burst (cg_bossServer turned off)
			bool hushed = false;

			// all the server's live balls by wire id; entries remove
			// themselves in the destructor
			static std::vector<BossEntity *> s_serverBosses;

			// MUST match boss::kRadius on the server (Sources/Training/
			// Boss.h): the pieces are hung by it, and the roll speed the
			// wire carries is a speed over THIS radius.
			static constexpr float kBossRadius = 2.8F;
			// how fast the centre eases toward the wire's word, per second
			static constexpr float kFollow = 12.0F;

			public:
			BossEntity(Client &client, std::uint8_t wireId);
			~BossEntity();

			/** The whole set of the server's balls, as the Smoke wire
			 * says it: replaces everything - what the list does not
			 * name is not standing. Spawns the balls, seats their
			 * pieces, takes down the ones that died. */
			static void ApplyServerBosses(Client &client,
			                               std::vector<ServerBoss> list);
			/** The light rolling state of the standing balls: steers
			 * the centres, the bearings and the roll speeds. */
			static void ApplyServerBossMoves(Client &client,
			                                 std::vector<ServerBossMove> list);

			/** The ball's own hide, offered to anything that flies:
			 * whether the segment from `from` to `to` meets a
			 * standing ball, and where it first crosses its skin.
			 * When `outNormal` is given it carries the skin's own
			 * outward normal there, for a bounce to turn about.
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
			/** One drop of the trail: blood out of the ball's own
			 * centre, a jitted dark red sprite flung a random way,
			 * the game's own gore particle look. */
			void SpawnBlood(GameMap& map);
			/** The hurt its own gush: `drop` health lost in one word
			 *  of the wire, said at once in blood, the more the
			 *  harder the hit. */
			void SpawnHurtBlood(int drop);
			/** The ball its own voice, boss1 walking and boss2 in the
			 *  fury: retrigged from Update, for the audio device has
			 *  no word for a loop. */
			void UpdateAmbient(float dt);
			/** The whole of one ball: the pieces it hangs on, its
			 * health, and - the first word it ever gets - its seat. */
			void ApplyFull(const ServerBoss &b);
			/** The ball between the wholes: the eased-to centre, the
			 * bearing, the roll speed, the health. */
			void ApplyMove(const ServerBossMove &m);
			/** Find the live ball the wire knows by this id, null when
			 * none. */
			static BossEntity *FindById(std::uint8_t wireId);
			/** One piece's whole drawn frame: the model it wears, the
			 *  matrix it is drawn with on the ball (ragdoll swing
			 *  included) and its outward direction. @return false
			 *  when the piece draws nothing (absent, malformed or
			 *  modelless). The one place the ball's composition is
			 *  said, so the burst flies its pieces from where the
			 *  eye last saw them. */
			bool PieceFrame(const ServerBossPiece &p,
			                Handle<IModel> &outModel, Matrix4 &outMat,
			                Vector3 &outOutward) const;
			/** The ball's own death, said at once: every piece it
			 *  hung on blown the way it pointed out, and the chunks
			 *  of the mass between them (BossBurstEntity). */
			void Burst();
			/** Take an entity down through the world's entity list:
			 * marks it dead and lets the next Client update sweep it.
			 * `quiet` skips the death burst - the console's own
			 * mercy, not a death. */
			void MarkDead(bool quiet = false) {
				dead = true;
				hushed = quiet;
			}
		};
	} // namespace client
} // namespace spades
