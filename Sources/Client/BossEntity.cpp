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

// The boss ball, client side: renders the Smoke extension's boss packets.
// The server owns the ball - its walk, its roll, what it is made of - and
// sends it on the wire; this file only draws what the wire says.

#include "BossEntity.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "BossBurstEntity.h"
#include "Client.h"
#include "GameConstants.h"
#include "GameMap.h"
#include "IAudioDevice.h"
#include "IModel.h"
#include "IRenderer.h"
#include "NetProtocol.h"
#include "ParticleSpriteEntity.h"
#include "World.h"
#include <Core/Debug.h>
#include <Core/Math.h>
#include <Core/Settings.h>
#include <Core/TMPUtils.h>

// ============================ BOSS CONFIG =================================
// Live-tunable in the in-game console: change the value, test, then freeze
// the winning value here. Defined ONLY in this file.
DEFINE_SPADES_SETTING(cg_bossScale, "0.1"); // the pieces' model render scale
DEFINE_SPADES_SETTING(cg_bossGroundSink, "1.0"); // blocks the drawn ball rides
                                                 // down toward its standing plane
DEFINE_SPADES_SETTING(cg_bossServer, "1"); // 1 = draw the server's balls
DEFINE_SPADES_SETTING(cg_bossRagdoll, "1"); // 1 = the limbs wobble like rags
DEFINE_SPADES_SETTING(cg_bossRagAmp, "0.55"); // the wobble's swing, radians
DEFINE_SPADES_SETTING(cg_bossRagFreq, "2.6"); // the wobble's pace, rad/s
DEFINE_SPADES_SETTING(cg_bossBlood, "1"); // 1 = blood pours out as it rolls
DEFINE_SPADES_SETTING(cg_bossTentacles, "1"); // 1 = the ball grows its tentacles
DEFINE_SPADES_SETTING(cg_bossBloodRate, "80"); // drops per second it rolls
DEFINE_SPADES_SETTING(cg_bossHurtBlood, "1"); // 1 = the hits gush at the ball
DEFINE_SPADES_SETTING(cg_bossHurtBloodPerHp, "0.25"); // drops per damage point
DEFINE_SPADES_SETTING(cg_bossAmbient, "1"); // 1 = the ball plays its own loops
DEFINE_SPADES_SETTING(cg_bossAmbientVolume, "24"); // loop loudness - gunfire is
                                                 // loud, and the ball plays over it
DEFINE_SPADES_SETTING(cg_bossXray, "1"); // 1 = the silhouette shows through walls
DEFINE_SPADES_SETTING(cg_bossKnockPerHp, "0.1"); // blocks of recoil per damage
                                                   // point, played and kept
DEFINE_SPADES_SETTING(cg_bossKnockSpend, "0.25"); // s the shove spends itself over
DEFINE_SPADES_SETTING(cg_bossKnockMaxSpeed, "24"); // blocks/s the standing shove caps at
DEFINE_SPADES_SETTING(cg_bossChaseLeapEvery, "3"); // s between chase leap attempts
DEFINE_SPADES_SETTING(cg_bossChaseLeapChance, "0.5"); // probability each attempt leaps
SPADES_SETTING(cg_particles); // the game's particle gate, shared
SPADES_SETTING(cg_bodyBurstGore); // the gore gate the players' deaths wear
SPADES_SETTING(cg_damageIndicators); // the damage numbers, shared with players
// ==========================================================================

// The training server's brain keeps no console of its own (its tests do
// not link Core), so this half hands the console values across once a
// frame while a boss stands. The name is the global boss namespace, hence
// the spelled-out ::boss:: at the call below.
namespace boss {
void set_shove_tunables(float per_hp, float spend, float cap,
                        float leap_every, float leap_chance);
} // namespace boss

namespace spades {

	// the ambient loops and the hurt gush, internal to this file
	namespace {
		// the two loops' lengths, per the sample files: boss1 walks at
		// 0.96 s, boss2 plays at 1.05 s, fades included - but the next
		// trigger comes at HALF the length: the loop rides two deep,
		// the pass still swelling under the one just begun, and the
		// ball speaks twice as often
		constexpr float kAmbientCalm = 0.48F;
		constexpr float kAmbientFury = 0.525F;
		// audible at a distance: farther than the game's own one
		// block, nearer than the fog
		constexpr float kAmbientRefDist = 12.0F;
		// a rocket's full hit still fits in one gush
		constexpr int kHurtBloodMax = 48;
		// the loops are retriggered slightly BEFORE they end: the
		// frame clock only rounds late, and a late trigger is a gap
		// the ear hears; an early one is a crossfade instead
		constexpr float kAmbientOverlap = 0.03F;
		// the loops' files, guarded: absent means silence, never a
		// crash - the burst sounds' own discipline
		const char* const kCalmLoopFile = "Sounds/Boss/Boss1.opus";
		const char* const kFuryLoopFile = "Sounds/Boss/Boss2.opus";
	}

	namespace client {

		std::vector<BossEntity *> BossEntity::s_serverBosses;

		BossEntity::BossEntity(Client &client, std::uint8_t wireId)
		    : client(client), wireId(wireId),
		      orientation(Matrix4::Identity()) {
			LoadModels();
			SeedTentacles();
			// the silhouette needs the frame to run the renderer's x-ray
			// pass, which no revealed player opens on its own: the ball
			// holds one request for its whole life, so the gate is
			// already open by the time the scene is built
			client.AddWorldXRayRequest();
			s_serverBosses.push_back(this);
		}

		BossEntity::~BossEntity() {
			client.RemoveWorldXRayRequest();
			auto it = std::find(s_serverBosses.begin(), s_serverBosses.end(),
			                    this);
			if (it != s_serverBosses.end())
				s_serverBosses.erase(it);
		}

		// the wire's outfit order, shared with the server's
		// Sources/Training/Boss.h: the variant a piece names is the
		// folder the model comes from
		static const char *kBossOutfits[9] = {
		  "ZombieGrunt1", "ZombieGrunt2", "ZombieGrunt3", "ZombieBoomer",
		  "ZombieLeaper", "ZombiePurple", "ZombieSpitter", "ZombieTank",
		  "ZombieYellow"};
		static const char *kBossParts[6] = {"Torso", "Head", "Arm",
		                                    "ArmRight", "Leg", "LegRight"};

		void BossEntity::LoadModels() {
			// models: RegisterModel throws when the file is missing, so
			// each registration is guarded: a missing file leaves that
			// piece undrawn, never the game down.
			auto *r = &client.GetRenderer();
			char path[96];
			for (int v = 0; v < 9; ++v) {
				for (int p = 0; p < 6; ++p) {
					std::snprintf(path, sizeof(path),
					              "Models/Player/Custom/%s/%s.kv6",
					              kBossOutfits[v], kBossParts[p]);
					try {
						models[v][p] = r->RegisterModel(path);
					} catch (...) {
					}
				}
			}

			// the tentacle segment, the one piece of the ball the wire
			// never names: the client grows it and pulls it back on
			// its own. Absent, the ball has no tentacles - never the
			// game down, the discipline the pieces follow
			try {
				tentacleModel =
				  r->RegisterModel("Models/Boss/Tentacle.kv6");
			} catch (...) {
			}
		}

		BossEntity *BossEntity::FindById(std::uint8_t wireId) {
			for (BossEntity *b : s_serverBosses)
				if (b->wireId == wireId) return b;
			return nullptr;
		}

		// the ball's hide, offered to anything that flies: the first
		// skin the segment crosses, the same way the server's rocket
		// code reads it (the same radius, the same centre the eye
		// follows, eased toward the wire's last position). A segment
		// that begins inside a ball meets it where it begins.
		bool BossEntity::SegmentMeetsBoss(const Vector3& from,
		                                  const Vector3& to,
		                                  Vector3& outAt,
		                                  Vector3* outNormal) {
			const Vector3 step = to - from;
			const float len = step.GetLength();
			if (len < 0.001F)
				return false;
			const Vector3 dir = step / len;

			float best = -1.0F;  // the nearest skin, along the segment
			bool met = false;
			BossEntity *metBall = nullptr;
			for (BossEntity *b : s_serverBosses) {
				const Vector3 oc = b->position - from;
				const float proj = oc.x * dir.x + oc.y * dir.y +
				                   oc.z * dir.z;
				float t;
				if (proj <= 0.0F) {
					// the centre behind the start: only a start
					// already inside the ball meets it
					if (oc.GetSquaredLength() >
					    kBossRadius * kBossRadius)
						continue;
					t = 0.0F;
				} else {
					const float miss2 = oc.GetSquaredLength() -
					                   proj * proj;
					const float r2 = kBossRadius * kBossRadius;
					if (miss2 > r2)
						continue;
					t = proj - std::sqrt(r2 - miss2);
					if (t > len)
						continue;  // met past the segment's end
				}
				if (!met || t < best) {
					best = t;
					met = true;
					metBall = b;
				}
			}
			if (!met)
				return false;
			outAt = from + dir * best;
			if (outNormal) {
				// the skin's outward normal at the meeting point,
				// what a bounce turns about; a meeting dead at the
				// centre (a start swallowed whole) says up
				Vector3 n = outAt - metBall->position;
				const float nl = n.GetLength();
				if (nl > 0.001F)
					*outNormal = n / nl;
				else
					*outNormal = MakeVector3(0.0F, 0.0F, -1.0F);
			}
			return true;
		}

		void BossEntity::ApplyFull(const ServerBoss &b) {
			pieces = b.pieces;
			hp = b.hp;
			hp_max = b.hp_max;
			chase = b.chase;
			fury = b.fury;
			target = MakeVector3(b.x, b.y, b.z);
			moveYaw = b.yaw;
			omega = b.omega;
			if (!positioned) {
				// the first packet it ever gets: take the seat at once,
				// so the ball never slides in from the map's corner
				position = target;
				positioned = true;
			}
		}

		void BossEntity::ApplyMove(const ServerBossMove &m) {
			// damage seen by every standing eye: the health fell
			// between two wire packets, and the gush is sized by how
			// much it fell - the shooter's number is the shooter's
			// own; this is the whole world's blood
			if (positioned && m.hp < hp)
				SpawnHurtBlood(static_cast<int>(hp) - m.hp);
			target = MakeVector3(m.x, m.y, m.z);
			moveYaw = m.yaw;
			omega = m.omega;
			chase = m.chase;
			fury = m.fury;
			hp = m.hp;
			if (!positioned) {
				position = target;
				positioned = true;
			}
		}

		void BossEntity::ApplyServerBosses(Client &cli,
		                                   std::vector<ServerBoss> list) {
			// Nothing can be spawned or steered before the world stands;
			// the wire's full state comes again every five seconds, so
			// this pass is simply missed.
			if (!cli.GetWorld())
				return;

			if (!(float)cg_bossServer) {
				// the player asked for no balls: every one comes
				// down - quietly, a console setting, not a death
				std::vector<BossEntity *> live(s_serverBosses);
				for (BossEntity *b : live)
					b->MarkDead(true);
				return;
			}

			std::vector<std::uint8_t> seen;
			seen.reserve(list.size());
			for (const ServerBoss &b : list) {
				if (b.id == 0)
					continue; // a malformed entry: not ours to draw
				seen.push_back(b.id);

				BossEntity *existing = FindById(b.id);
				if (existing) {
					existing->ApplyFull(b);
					continue;
				}
				auto ent = stmp::make_unique<BossEntity>(cli, b.id);
				ent->ApplyFull(b);
				cli.AddLocalEntity(std::move(ent));
			}

			// What the list does not name is not standing: the wire's
			// whole truth. Take the unnamed down and let the next Client
			// update sweep them.
			std::vector<BossEntity *> live(s_serverBosses);
			for (BossEntity *b : live) {
				bool named = false;
				for (std::uint8_t s : seen)
					if (s == b->wireId) {
						named = true;
						break;
					}
				if (!named)
					b->MarkDead();
			}
		}

		void BossEntity::ApplyServerBossMoves(Client &cli,
		                                      std::vector<ServerBossMove> list) {
			if (!cli.GetWorld())
				return;
			for (const ServerBossMove &m : list) {
				BossEntity *b = FindById(m.id);
				if (b)
					b->ApplyMove(m);
				// a move for a ball never named: the full state was
				// missed (a packet dropped); the five-second full
				// packet covers it. Nothing to do but wait for it.
			}
		}

		// the module's reader for its three subs. The packet id and the
		// sub byte are eaten by the Smoke dispatcher already; what is
		// read here is the body alone, each packet as the server half
		// (Training/Boss.h) writes it - so a mode ports the boss by
		// porting these files, and Smoke.cpp needs no knowledge of
		// the ball.
		namespace boss {
		void HandleSmokeSub(std::uint8_t sub, NetPacketReader &r,
		                    Client &client) {
			switch (sub) {
			case kSubFull: {
				// count then each ball complete: id x y z
				// yaw roll chase hp hp_max, a piece count, and
				// every piece as 4 bytes - the variant, part and
				// life packed in one, then the three angles of
				// its place and tilt on the ball. The whole set
				// of the server's balls, replacing everything
				// sent before: count 0 is valid too - none stand.
				if (r.GetNumRemainingBytes() < 1) {
					SPLog("Dropped a Boss of the wrong size");
					return;
				}
				const int count = r.ReadByte();
				std::vector<ServerBoss> list;
				list.reserve(count);
				for (int k = 0; k < count; ++k) {
					if (r.GetNumRemainingBytes() < 11) {
						SPLog("Dropped a Boss truncated in the middle of its balls");
						return;
					}
					ServerBoss b;
					b.id = static_cast<std::uint8_t>(r.ReadByte());
					const auto x = static_cast<std::int16_t>(r.ReadShort());
					const auto y = static_cast<std::int16_t>(r.ReadShort());
					b.z = static_cast<float>(r.ReadByte()) / 4.0F;
					b.x = static_cast<float>(x) / 8.0F;
					b.y = static_cast<float>(y) / 8.0F;
					const std::uint8_t yaw_pack =
					  static_cast<std::uint8_t>(r.ReadByte());
					const std::uint8_t roll_pack =
					  static_cast<std::uint8_t>(r.ReadByte());
					b.yaw = static_cast<float>(yaw_pack) *
					          ((float)kTwoPi / 128.0F) -
					        (float)kPi;
					b.omega = static_cast<float>(roll_pack) / 32.0F;
					// the chase byte is a flag word: bit 0 the hunt,
					// bit 1 the fury - an old server sends only the
					// hunt
					const std::uint8_t flags_b =
					  static_cast<std::uint8_t>(r.ReadByte());
					b.chase = (flags_b & 1) != 0;
					b.fury = (flags_b & 2) != 0;
					b.hp = static_cast<std::uint16_t>(r.ReadShort());
					b.hp_max = static_cast<std::uint16_t>(r.ReadShort());
					const int pcount = r.ReadByte();
					if (r.GetNumRemainingBytes() < 4 * pcount) {
						SPLog("Dropped a Boss truncated in the middle of its parts");
						return;
					}
					b.pieces.reserve(pcount);
					for (int j = 0; j < pcount; ++j) {
						ServerBossPiece p;
						const int spec = r.ReadByte();
						p.variant = static_cast<std::uint8_t>((spec >> 4) & 15);
						p.part = static_cast<std::uint8_t>((spec >> 1) & 7);
						p.alive = (spec & 1) != 0;
						const std::uint8_t theta_pack =
						  static_cast<std::uint8_t>(r.ReadByte());
						const std::uint8_t phi_pack =
						  static_cast<std::uint8_t>(r.ReadByte());
						const std::uint8_t orient_pack =
						  static_cast<std::uint8_t>(r.ReadByte());
						p.theta = static_cast<float>(theta_pack) *
						            ((float)kTwoPi / 256.0F);
						p.phi = ((static_cast<float>(phi_pack) *
						            (180.0F / 255.0F)) -
						         90.0F) * ((float)kPi / 180.0F);
						p.orient = static_cast<float>(orient_pack) *
						             ((float)kTwoPi / 256.0F);
						b.pieces.push_back(p);
					}
					list.push_back(b);
				}
				BossEntity::ApplyServerBosses(client, std::move(list));
				} break;
			case kSubMove: {
				// count then each ball's light state, 10 bytes
				// apiece: id x y z yaw roll chase hp. The bearing
				// and the roll speed are the client's own to turn
				// into the tumble between the full packets.
				if (r.GetNumRemainingBytes() < 1) {
					SPLog("Dropped a Boss Move of the wrong size");
					return;
				}
				const int count = r.ReadByte();
				if (r.GetNumRemainingBytes() < 10 * count) {
					SPLog("Dropped a Boss Move truncated in the middle of its balls");
					return;
				}
				std::vector<ServerBossMove> list;
				list.reserve(count);
				for (int k = 0; k < count; ++k) {
					ServerBossMove m;
					m.id = static_cast<std::uint8_t>(r.ReadByte());
					const auto x = static_cast<std::int16_t>(r.ReadShort());
					const auto y = static_cast<std::int16_t>(r.ReadShort());
					m.z = static_cast<float>(r.ReadByte()) / 4.0F;
					m.x = static_cast<float>(x) / 8.0F;
					m.y = static_cast<float>(y) / 8.0F;
					const std::uint8_t yaw_pack =
					  static_cast<std::uint8_t>(r.ReadByte());
					const std::uint8_t roll_pack =
					  static_cast<std::uint8_t>(r.ReadByte());
					m.yaw = static_cast<float>(yaw_pack) *
					          ((float)kTwoPi / 128.0F) -
					        (float)kPi;
					m.omega = static_cast<float>(roll_pack) / 32.0F;
					const std::uint8_t flags_m =
					  static_cast<std::uint8_t>(r.ReadByte());
					m.chase = (flags_m & 1) != 0;
					m.fury = (flags_m & 2) != 0;
					m.hp = static_cast<std::uint16_t>(r.ReadShort());
					list.push_back(m);
				}
				BossEntity::ApplyServerBossMoves(client, std::move(list));
				} break;
			case kSubDamage: {
				// the shooter's own number: id(1) damage(2) then
				// the impact position, encoded like the move's
				// positions - x(2) y(2) z(1)
				if (r.GetNumRemainingBytes() < 8) {
					SPLog("Dropped a Boss Damage of the wrong size");
					return;
				}
				const std::uint8_t id =
				  static_cast<std::uint8_t>(r.ReadByte());
				const int damage =
				  static_cast<int>(
				    static_cast<std::uint16_t>(r.ReadShort()));
				const auto x =
				  static_cast<std::int16_t>(r.ReadShort());
				const auto y =
				  static_cast<std::int16_t>(r.ReadShort());
				const float z =
				  static_cast<float>(r.ReadByte()) / 4.0F;
				client.ApplyBossDamage(
				  id, damage,
				  MakeVector3(static_cast<float>(x) / 8.0F,
				              static_cast<float>(y) / 8.0F, z));
				} break;
			default:
				SPLog("Ignoring an unknown boss Smoke sub packet %d",
				      static_cast<int>(sub));
				break;
			}
		}
		} // namespace boss

		// the ball's damage number: the server's word on the damage it
		// applied, sent to the shooter alone. The wire owes it - the
		// ball's hide is the server's own to read, its hp a ledger no
		// client could predict - so the number is the server's alone,
		// the same honesty the Damage Markers extension owes a player.
		// One number per ball: the shots of a burst pile onto it the
		// way a shotgun's pellets pile on a player, and it never waits
		// the refusal delay a predicted number does - the server
		// already said it.
		void Client::ApplyBossDamage(std::uint8_t bossId, int damage,
		                             const Vector3& position) {
			if (damage == 0)
				return;
			if (!(bool)cg_damageIndicators)
				return;
			// a key no player ever wears: the ball's own wire id,
			// lifted past every player slot
			const int key = 0x100 + bossId;
			for (DamageIndicator& ind : damageIndicators) {
				if (ind.playerId == key) {
					ind.Accumulate(damage, time);
					ind.position = position;
					return;
				}
			}
			DamageIndicator ind =
			  DamageIndicator::Make(key, damage, position, time, false);
			damageIndicators.push_back(ind);
		}

		bool BossEntity::Update(float dt) {
			if (dead) {
				// The wire took it down: the ball's death, sent at
				// once - unless the console asked the balls away,
				// which is a setting and not a death.
				if (!hushed)
					Burst();
				return false;
			}

			// the clock the limbs' ragdoll wobble swings on
			age += dt;

			// the console values, handed to the ball's brain once a
			// frame while a boss stands: the knockback numbers and
			// the chase leap cadence (the brain keeps its own until
			// this first call)
			::boss::set_shove_tunables((float)cg_bossKnockPerHp,
			                             (float)cg_bossKnockSpend,
			                             (float)cg_bossKnockMaxSpeed,
			                             (float)cg_bossChaseLeapEvery,
			                             (float)cg_bossChaseLeapChance);

			// the centre eases toward the wire's last position, close
			// enough to smooth the tenth-of-a-second gaps and quick
			// enough to never drag behind a rolling ball
			if (!positioned) {
				position = target;
				positioned = true;
			} else {
				const float k = std::min(1.0F, dt * kFollow);
				position += (target - position) * k;
			}

			// the roll: turn the whole frame about the axis the bearing
			// names, the horizontal perpendicular to the right of the
			// way it rolls. The visual up is -Z (z grows down), so
			// up x dir is the axis; if the ball tumbles the wrong way in
			// play, this cross is the one line to flip.
			if (omega > 0.001F) {
				const Vector3 dir(std::sin(moveYaw), std::cos(moveYaw), 0.0F);
				Vector3 axis = Vector3::Cross(MakeVector3(0.0F, 0.0F, -1.0F),
				                              dir);
				axis = axis.Normalize();
				orientation = Matrix4::Rotate(axis, omega * dt) * orientation;
			}

			// the trail it leaves behind: while it rolls, blood pours
			// out of the ball's centre, every way at once - the same
			// dark red the game's gore sprays, at the pace the setting
			// names, fogged out with the rest of the far world. A
			// carry keeps whole drops out of the fractional rate, so
			// the pour never stutters
			if ((float)cg_bossBlood && (float)cg_particles && omega > 0.05F) {
				World *world = client.GetWorld();
				if (world) {
					const Handle<GameMap>& map = world->GetMap();
					if (map && (client.GetLastSceneDef().viewOrigin -
					            position).GetSquaredLength2D() <=
					             FOG_DISTANCE_SQ) {
						bloodCarry += (float)cg_bossBloodRate * dt;
						while (bloodCarry >= 1.0F) {
							bloodCarry -= 1.0F;
							SpawnBlood(*map);
						}
					}
				}
			} else {
				bloodCarry = 0.0F;
			}

			// the ball's own voice, boss1 while it walks and boss2 in
			// the fury: the sample's own length is the loop, for the
			// audio device has no loop primitive
			if ((float)cg_bossAmbient && !client.IsMuted())
				UpdateAmbient(dt);
			else
				ambientTimer = 0.0F;
			return true;
		}

		void BossEntity::SpawnBlood(GameMap& map) {
			// the game's own blood, drawn whole the way a wound draws
			// it (Client::Bleed's own square, kept private - its look
			// copied here the way BodyBurstEntity's is): the simple
			// red square the hits themselves wear, nothing more
			Handle<IImage> img =
			  client.GetRenderer().RegisterWhiteImage();
			uint32_t col = IntVectorToColor(MakeIntVector3(127, 0, 0));
			col = map.GetColorJit(col);
			const Vector4 color =
			  ConvertColorRGBA(IntVectorFromColor(col));

			auto ent =
			  stmp::make_unique<ParticleSpriteEntity>(client, img, color);
			ent->SetTrajectory(position,
			                   (RandomVector() +
			                    MakeVector3(0, 0, -0.5F) * 0.5F) * 8.0F);
			ent->SetRadius(0.4F);
			ent->SetLifeTime(3.0F, 0.0F, 1.0F);
			ent->SetBlockHitAction(BlockHitAction::BounceWeak);
			client.AddLocalEntity(std::move(ent));
		}

		void BossEntity::SpawnHurtBlood(int drop) {
			// the damage drawn in blood, sized by the drop: every
			// standing eye sees it, the same dark red the trail pours,
			// flung every way at once the way the burst's own gore
			// does. A hit at all is three drops, a rocket's full hit
			// still fits
			if (!(float)cg_bossHurtBlood || !(float)cg_particles)
				return;
			World *world = client.GetWorld();
			if (!world)
				return;
			const Handle<GameMap>& map = world->GetMap();
			if (!map || (client.GetLastSceneDef().viewOrigin -
			             position).GetSquaredLength2D() >
			             FOG_DISTANCE_SQ)
				return;
			int count = static_cast<int>(
			  static_cast<float>(drop) * (float)cg_bossHurtBloodPerHp);
			if (count < 3)
				count = 3;
			if (count > kHurtBloodMax)
				count = kHurtBloodMax;
			Handle<IImage> img =
			  client.GetRenderer().RegisterWhiteImage();
			uint32_t col = IntVectorToColor(MakeIntVector3(127, 0, 0));
			col = map->GetColorJit(col);
			const Vector4 color =
			  ConvertColorRGBA(IntVectorFromColor(col));
			for (int i = 0; i < count; ++i) {
				auto ent =
				  stmp::make_unique<ParticleSpriteEntity>(client, img,
				                                       color);
				ent->SetTrajectory(position,
				                   (RandomVector() +
				                    MakeVector3(0, 0, -0.5F)) * 9.0F);
				ent->SetRadius(0.5F);
				ent->SetLifeTime(3.0F, 0.0F, 1.0F);
				ent->SetBlockHitAction(BlockHitAction::BounceWeak);
				client.AddLocalEntity(std::move(ent));
			}
		}

		void BossEntity::UpdateAmbient(float dt) {
			// no loop primitive in the audio device: the clock plays
			// the sample again every length of its own, boss1 walking,
			// boss2 in the fury. The files are guarded: absent means
			// silence, never the game down
			ambientTimer -= dt;
			if (ambientTimer > 0.0F)
				return;
			// the next trigger comes kAmbientOverlap BEFORE this one
			// ends: a few frames of both sounds crossed, never a gap
			// between them, for the sample's seamless tail meets its
			// own seamless head under the crossfade
			ambientTimer += (fury ? kAmbientFury : kAmbientCalm) -
			                kAmbientOverlap;
			if (!ambientTried) {
				ambientTried = true;
				// each loop logs its own loading: a sample the game
				// cannot find is a word in the console, not a silence
				// to guess at
				try {
					calmLoop =
					  client.GetAudioDevice().RegisterSound(kCalmLoopFile);
					SPLog("Boss ambient: loaded %s", kCalmLoopFile);
				} catch (...) {
					SPLog("Boss ambient: %s not found, the ball walks in silence",
					      kCalmLoopFile);
				}
				try {
					furyLoop =
					  client.GetAudioDevice().RegisterSound(kFuryLoopFile);
					SPLog("Boss ambient: loaded %s", kFuryLoopFile);
				} catch (...) {
					SPLog("Boss ambient: %s not found, the fury burns in silence",
					      kFuryLoopFile);
				}
			}
			Handle<IAudioChunk> chunk = fury ? furyLoop : calmLoop;
			if (!chunk)
				return;
			AudioParam param;
			param.volume = (float)cg_bossAmbientVolume;
			param.referenceDistance = kAmbientRefDist;
			client.GetAudioDevice().Play(chunk.GetPointerOrNull(),
			                             position, param);
		}

		// The one place the ball's composition is read: one piece's
		// complete drawn frame - seat, tilt, ragdoll swing, scale - and
		// the outward direction it points. Render3D draws it and Burst
		// flies it, the same frame both times, so the ball's death reads
		// as it coming apart where the eye last saw it, and not as an
		// explosion at its centre.
		bool BossEntity::PieceFrame(const ServerBossPiece &p,
		                            Handle<IModel> &outModel,
		                            Matrix4 &outMat,
		                            Vector3 &outOutward) const {
			if (!p.alive)
				return false;
			if (p.variant >= 9 || p.part >= 6)
				return false;
			const Handle<IModel> &model = models[p.variant][p.part];
			if (!model)
				return false; // the file was absent: no piece there

			// the piece's bearing on the ball, turned by the roll the
			// client has kept: a direction in the ball's frame. Theta
			// counts from +Y toward +X (azimuth), phi is the latitude,
			// positive up (z down), so the direction is the horizontal
			// (sin theta, cos theta) cos phi, lifted by -sin phi on z.
			// The old line swapped the factors (x = cos theta sin
			// theta): no direction could ever carry a strong x, and
			// every bearing near a quarter turn collapsed onto the
			// poles - the whole composition crushed into the one
			// great circle of the Y-Z plane, the ring the eye could
			// not stop seeing, whatever the depths did
			const float ct = std::cos(p.theta), st = std::sin(p.theta);
			const float cp = std::cos(p.phi), sp = std::sin(p.phi);
			const Vector3 local(st * cp, ct * cp, -sp);
			const Vector4 turned = orientation *
			                       MakeVector4(local.x, local.y, local.z,
			                                   0.0F);
			Vector3 outward(turned.x, turned.y, turned.z);
			const float len = outward.GetLength();
			if (len < 0.001F)
				return false;
			outward = outward / len;

			// how deep the part sits into the ball, as a share of the
			// radius: the torsos sink to the very core, the heads sit
			// half-buried in that mass with their faces out, the
			// limbs root inside it and reach past its surface - the
			// parts clip through their neighbours, packed the way a
			// ball that rolled itself together would look.
			//
			// The share is drawn from the piece's own wire-said
			// orient, which the server picks at random, NEVER from
			// its bearing: a depth that rides the bearing sweeps once
			// round the ball, and every part of a kind then lies on
			// its own spiral ramp, the classes spaced apart like
			// three coiled shells - the very spiral the first look
			// threw out. The orient is uncorrelated with the place on
			// the ball, so the depths scatter; and the classes' own
			// bands overlap (torsos 0.05-0.35, heads 0.30-0.55, limbs
			// 0.30-0.60), so no class rides its own shell: one
			// shapeless connected mass, torsos and heads and limbs
			// all through one another - the limbs pulled in deep,
			// their roots buried in the middle of it, no
			// free-floating ends
			const float depth01 =
			  p.orient * (1.0F / (float)kTwoPi); // random, stable
			const float embed =
			  (p.part == 0) ? (0.05F + 0.30F * depth01)
			  : (p.part == 1) ? (0.30F + 0.25F * depth01)
			                  : (0.30F + 0.30F * depth01);
			const Vector4 seat = orientation *
			                     MakeVector4(local.x * kBossRadius * embed,
			                                 local.y * kBossRadius * embed,
			                                 local.z * kBossRadius * embed,
			                                 0.0F);
			// the ground gap, closed from the console: the mass the
			// eye reads is a little smaller than the 2.8-block sphere
			// the physics rests on the ground plane, so the drawn ball
			// rides high above the floor its position says. The sink
			// walks the composed pieces down toward that floor - zero
			// rides high again, a full radius would bury the middle in
			// the ground.
			const float sink = (float)cg_bossGroundSink;
			const Vector3 at =
			  position + MakeVector3(seat.x, seat.y, seat.z + sink);

			// the piece stands on the ball's surface pointing out:
			// its model's up (the renderer's own +Z, the axis the
			// turret's FromAxis maps upright) along `outward`, and
			// any tangent for the other two axes
			Vector3 right = Vector3::Cross(MakeVector3(0.0F, 0.0F, 1.0F),
			                                outward);
			if (right.GetSquaredLength() < 0.001F)
				right = MakeVector3(1.0F, 0.0F, 0.0F); // a pole: any
			right = right.Normalize();                 // tangent serves
			const Vector3 fwd = Vector3::Cross(outward, right).Normalize();

			// pivoted on the model's own centre, so every part hangs
			// by its middle rather than by its feet
			const AABB3 bb = model->GetBoundingBox();
			const Vector3 centre = (bb.min + bb.max) * 0.5F;
			const float scale = (float)cg_bossScale;

			Matrix4 mat;
			if (p.part == 1) {
				// a head: sunk in the mass, its FACE turned out.
				// The face is the kv6's own +Y side (the eyes sit
				// at y = max, the mouth below them), the crown its
				// -Z, so the frame maps local Y -> outward and
				// local Z -> the tangent that runs down the ball,
				// the same handedness as every other piece's
				// frame. No own tilt: the face stays turned out.
				Vector3 up = MakeVector3(0.0F, 0.0F, -1.0F) +
				             outward * outward.z; // z down: project
				if (up.GetSquaredLength() < 0.001F)
					up = MakeVector3(0.0F, 1.0F, 0.0F); // a pole:
				up = up.Normalize();                  // any serves
				const Vector3 down = -up;
				mat = Matrix4::FromAxis(Vector3::Cross(outward, down),
				                        outward, down, at) *
				      Matrix4::Scale(scale) *
				      Matrix4::Translate(-centre);
			} else {
				// every other piece: tilted by its own wire-said
				// orient round its outward axis, so the parts lie
				// on the ball at every angle
				mat = Matrix4::FromAxis(right, fwd, outward, at) *
				      Matrix4::Rotate(MakeVector3(0.0F, 0.0F, 1.0F),
				                      p.orient) *
				      Matrix4::Scale(scale) *
				      Matrix4::Translate(-centre);

				if (p.part >= 2 && (float)cg_bossRagdoll) {
					// a limb: rooted deep in the mass, its free
					// end swinging like a ragdoll's - TWO swings
					// on the two tangents through its root, each
					// on its own pace and phase (a slower one on
					// the other axis), so the free end draws a
					// ragged loop rather than a metronome's
					// tick; each piece on its own phase, left
					// and right on their own axes
					const float halfLen =
					  (bb.max.z - bb.min.z) * 0.5F * scale;
					const Vector3 root = at - outward * halfLen;
					const float phase = p.theta * 7.0F + p.orient;
					const float amp = (float)cg_bossRagAmp;
					const float pace = (float)cg_bossRagFreq;
					const float sway =
					  std::sin(age * pace + phase) * amp;
					const float sway2 =
					  std::sin(age * (pace * 0.83F) +
					           phase * 1.7F + 2.1F) *
					  amp * 0.6F;
					const Vector3 &ragAxis =
					  (p.part & 1) ? fwd : right;
					const Vector3 &ragAxis2 =
					  (p.part & 1) ? right : fwd;
					mat = Matrix4::Translate(root) *
					      Matrix4::Rotate(ragAxis2, sway2) *
					      Matrix4::Rotate(ragAxis, sway) *
					      Matrix4::Translate(-root) * mat;
				}
			}
			outMat = mat;
			outOutward = outward;
			outModel = model;
			return true;
		}

		// The ball's death, sent at once: every attached piece blown
		// the way it pointed out, from where the eye last saw it, and
		// the chunks of the mass between them - the body burst's own
		// physics worn by the boss (BossBurstEntity), gated by the
		// same gore setting the players' deaths wear.
		void BossEntity::Burst() {
			if (!(bool)cg_bodyBurstGore)
				return;
			std::vector<BossBurstEntity::PieceSpec> specs;
			specs.reserve(pieces.size());
			for (const ServerBossPiece &p : pieces) {
				BossBurstEntity::PieceSpec s;
				if (!PieceFrame(p, s.model, s.matrix, s.outward))
					continue;
				// the frame already carries its whole scale:
				// PieceFrame bakes cg_bossScale into the matrix, so
				// applying it again here would draw the part at a
				// hundredth of itself - smaller than the chunks it
				// lands beside
				s.scale = 1.0F;
				specs.push_back(std::move(s));
			}
			client.AddLocalEntity(
			  stmp::make_unique<BossBurstEntity>(client, position,
			                                      std::move(specs)));
		}

		// one tentacle grown share of its whole pulse: a quick
		// swell over the first quarter of the cycle, a slow pull
		// over the rest, the smoothstep curve easing both ends
		static float TentacleGrowth(float u) {
			if (u < 0.25F) {
				const float t = u * 4.0F;
				return t * t * (3.0F - 2.0F * t);
			}
			const float t = (1.0F - u) * (4.0F / 3.0F);
			return t * t * (3.0F - 2.0F * t);
		}

		// one bearing as a direction in the ball own frame: theta
		// round the vertical, phi the latitude, positive up -
		// the convention PieceFrame placed the pieces by
		static Vector3 TentacleBearing(float theta, float phi) {
			const float st = std::sin(theta), ct = std::cos(theta);
			const float cp = std::cos(phi);
			return MakeVector3(st * cp, ct * cp, -std::sin(phi));
		}

		// The tentacles seeded from the wire id: ten loops, the
		// same numbers on every client, so every player sees
		// the tentacles the others do
		void BossEntity::SeedTentacles() {
			tentacles.clear();
			std::uint32_t seed = 0x9E3779B9u * wireId + 0x85EBCA6Bu;
			auto Next = [&seed]() {
				seed ^= seed << 13;
				seed ^= seed >> 17;
				seed ^= seed << 5;
				return seed;
			};
			const auto Unit = [&Next]() {
				return (float)(Next() >> 8) * (1.0F / 16777216.0F);
			};
			for (int i = 0; i < 10; ++i) {
				Tentacle t;
				t.theta = Unit() * (float)kTwoPi;
				// a little under the horizon to a good way up: the
				// centre rides a radius above the floor, so even the
				// low ones stay clear of it
				t.phi = -0.25F + Unit() * 1.7F;
				t.period = 5.0F + Unit() * 4.0F; // its own pulse
				t.phase = Unit();
				t.sway = Unit() * (float)kTwoPi;
				t.swayPace = 0.7F + Unit() * 0.9F;
				tentacles.push_back(t);
			}
		}

		// The tentacles drawn. Nothing here reads or writes the
		// wire: the bearings and pulses came off the seed, and
		// the fury flag alone turns the pulse fast
		void BossEntity::RenderTentacles() {
			auto *r = &client.GetRenderer();
			if (!tentacleModel || tentacles.empty() || !positioned)
				return;
			if (!(float)cg_bossTentacles)
				return;

			// the limb the pulses are sized against: the first limb
			// the wire sent, its own length in blocks, read the way
			// PieceFrame reads a piece; a ball with no limb to
			// measure falls back to a share of the radius
			float limbLen = 0.0F;
			for (const ServerBossPiece &p : pieces) {
				if (p.part < 2 || p.variant >= 9)
					continue;
				const Handle<IModel> &m = models[p.variant][p.part];
				if (!m)
					continue;
				const AABB3 bb = m->GetBoundingBox();
				limbLen = (bb.max.z - bb.min.z) * (float)cg_bossScale;
				break;
			}
			if (limbLen < 0.05F)
				limbLen = kBossRadius * 0.35F;

			// the loops hug the ball: each swells out of the
			// heart and comes back, its farthest reach only just
			// past the skin, so the ball keeps its mass and the
			// drops read as its own pulses
			const float loopReach = kBossRadius * 1.25F;

			// the segment: drawn well over its step along the curve,
			// so the joints overlap on a bend, even through the taper
			const AABB3 tbb = tentacleModel->GetBoundingBox();
			const Vector3 tCentre = (tbb.min + tbb.max) * 0.5F;
			const float tLen = tbb.max.z - tbb.min.z;
			if (tLen < 0.001F)
				return;
			const float spacing = 0.25F;
			const float segScale = spacing * 1.8F / tLen;

			// the centre the pieces stand around, sunk by the same
			// ground gap they ride down by
			const float sink = (float)cg_bossGroundSink;
			const Vector3 base = position + MakeVector3(0.0F, 0.0F, sink);

			// the colour the tentacles wear this frame, read by
			// DrawSegment below: the kv6's neutral voxels - colour
			// (0,0,0) - take it. A toxic green at rest, and in the
			// fury the Boomer head blink, set per tentacle in the
			// loop
			Vector3 tentColor = MakeVector3(0.10F, 0.85F, 0.25F);

			// one segment drawn frame: standing at its place, its
			// local +Z - the kv6 capped end - along the tangent,
			// the frame every piece stands in. `size` scales the
			// segment: a taper, or a pulse's whole own scale
			const auto DrawSegment = [&](const Vector3& at,
				const Vector3& tangent, float size) {
				const float tl = tangent.GetLength();
				if (tl < 0.001F)
					return;
				const Vector3 along = tangent / tl;
				Vector3 right = Vector3::Cross(
					MakeVector3(0.0F, 0.0F, 1.0F), along);
				if (right.GetSquaredLength() < 0.001F)
					right = MakeVector3(1.0F, 0.0F, 0.0F);
				right = right.Normalize();
				const Vector3 fwd =
					Vector3::Cross(along, right).Normalize();
				ModelRenderParam param;
				param.customColor = tentColor;
				param.matrix =
					Matrix4::FromAxis(right, fwd, along, at) *
					Matrix4::Scale(segScale * size) *
					Matrix4::Translate(-tCentre);
				if ((float)cg_bossXray) {
					param.xray = true;
					param.xrayColor =
						MakeVector3(0.0F, 0.0F, 0.0F);
				}
				r->RenderModel(*tentacleModel, param);
			};

			// the colour a tentacle wears this frame: green at
			// rest, and in the fury the blink of a Boomer's head
			// on its wick - the shade flips between a red and its
			// dim mate on a beat four a second. The shades are the
			// boomer's own (Training/Server.cpp: kBoomRed,
			// kBoomRedDim). `offset` is the tentacle's own place
			// in the beat
			const auto TentColor = [&](float offset) {
				if (!fury)
					return MakeVector3(0.10F, 0.85F, 0.25F);
				float phase = std::fmod(age * 4.0F + offset, 1.0F);
				if (phase < 0.0F)
					phase += 1.0F;
				return phase < 0.5F
					? MakeVector3(1.0F, 0.125F, 0.125F) // 0xFF2020
					: MakeVector3(0.561F, 0.063F, 0.063F); // 0x8F1010
			};

			for (const Tentacle &t : tentacles) {
				// the pulse: each tentacle on its own period, the fury
				// running the same curve three times as fast
				const float period =
					fury ? t.period * (1.0F / 3.0F) : t.period;
				float u = std::fmod(age / period + t.phase, 1.0F);
				if (u < 0.0F)
					u += 1.0F;
				const float g = TentacleGrowth(u);
				if (g < 0.02F)
					continue; // pulled all the way in

				// the colour this drop wears this pulse
				tentColor = TentColor(
					t.sway * (1.0F / (float)kTwoPi));

				const Vector3 dirA =
					TentacleBearing(t.theta, t.phi);

				// a drop-shaped loop: the pointed end stands at the
				// ball's heart, the loop swells out along its bearing
				// and comes back to its far end beyond the skin. The
				// pulse draws its own share of the loop from the
				// heart, so the drop reaches out of the mass and
				// pulls back into it, its scale swelling and
				// thinning with the same pulse
				Vector3 e1 = Vector3::Cross(
					MakeVector3(0.0F, 0.0F, 1.0F), dirA);
				if (e1.GetSquaredLength() < 0.001F)
					e1 = MakeVector3(1.0F, 0.0F, 0.0F);
				e1 = e1.Normalize();
				const Vector3 e2 =
					Vector3::Cross(dirA, e1).Normalize();
				// the loop own size, off the seed: the same set on
				// every client, no two loops alike
				const float reach = loopReach *
					(0.8F + 0.4F * (t.sway * (1.0F / (float)kTwoPi)));
				// the far end, kept back near the heart so the loop
				// closes: the drop comes home, its far end inside
				// the mass, no loose end out in the air
				const float endDist = reach * 0.3F;
				const float width = reach * 0.45F;
				// the drop's own scale pulse: it swells as it reaches
				// out and thins as it pulls back, while the drawn
				// share alone carries its reach
				const float breath = 0.65F + 0.35F * g;
				// the loop plane turns slowly about its bearing, each
				// loop at its own pace, so a fully grown loop still
				// reads alive
				const float spin = t.sway + age * t.swayPace * 0.5F;
				const Vector3 side =
					e1 * std::cos(spin) + e2 * std::sin(spin);
				const auto Point = [&](float s) {
					const float bow =
						std::sin(0.5F * (float)kTwoPi * s);
					return (dirA * (endDist * s +
					           (reach - 0.5F * endDist) * bow) +
						side * (width * bow)) * breath;
				};
				// the loop own length, sampled: the pulse changes it,
				// and the segment count follows
				float len = 0.0F;
				Vector3 prev = Point(0.0F);
				for (int k = 1; k <= 16; ++k) {
					const Vector3 p = Point((float)k / 16.0F);
					len += (p - prev).GetLength();
					prev = p;
				}
				const int n = std::max(5, std::min(14,
					  (int)(len / spacing + 0.5F)));
				for (int i = 0; i < n; ++i) {
					const float s0 = (float)i / n;
					const float s1 = (float)(i + 1) / n;
					if ((s0 + s1) * 0.5F > g)
						break; // past the grown share
					const Vector3 p0 = Point(s0);
					const Vector3 p1 = Point(s1);
					const Vector4 w0 = orientation *
						  MakeVector4(p0.x, p0.y, p0.z, 0.0F);
					const Vector4 w1 = orientation *
						  MakeVector4(p1.x, p1.y, p1.z, 0.0F);
					// the taper, and the pulse's own scale over the
					// whole drop: it swells out of the heart and
					// shrinks back to nothing, segments and all
					DrawSegment(
						base + MakeVector3(w0.x + w1.x, w0.y + w1.y,
						                   w0.z + w1.z) * 0.5F,
						MakeVector3(w1.x - w0.x, w1.y - w0.y,
						           w1.z - w0.z),
						(0.55F + 0.45F * (s0 + s1) * 0.5F) * breath);
				}
			}

			// the straight tentacles: one per limb piece the wire
			// sent, along the limb's own bearing, the way the limb
			// itself points - from the heart to as far out as the
			// limb's own reach. Only the part past the skin draws:
			// the strand reaches out of the limb and pulls back
			// into it until nothing of it is left
			int limbCount = 0;
			for (std::size_t pi = 0; pi < pieces.size(); ++pi) {
				const ServerBossPiece &p = pieces[pi];
				if (!p.alive || p.part < 2 || p.part > 5)
					continue; // the limbs alone: arms and legs
				// one strand per fourth limb: a bristle, not a brush
				if ((limbCount++ & 3) != 0)
					continue;
				// the strand's own pulse, off the wire id and its
				// place in the wire's list: the same numbers on
				// every client
				std::uint32_t seed = 0x9E3779B9u * wireId +
					0x85EBCA6Eu + 0x1B873593u * (std::uint32_t)pi;
				auto Next = [&seed]() {
					seed ^= seed << 13;
					seed ^= seed >> 17;
					seed ^= seed << 5;
					return seed;
				};
				const float period = 5.0F +
					(float)(Next() >> 8) * (4.0F / 16777216.0F);
				const float phase =
					(float)(Next() >> 8) * (1.0F / 16777216.0F);
				const float pulsePeriod =
					fury ? period * (1.0F / 3.0F) : period;
				float u = std::fmod(age / pulsePeriod + phase, 1.0F);
				if (u < 0.0F)
					u += 1.0F;
				const float g = TentacleGrowth(u);
				if (g < 0.02F)
					continue;
				// the colour this strand wears this pulse
				tentColor = TentColor(phase);
				const Vector3 dirA =
					TentacleBearing(p.theta, p.phi);
				const float strandLen = kBossRadius + limbLen;
				const int n = std::max(6, std::min(16,
					  (int)(strandLen / spacing + 0.5F)));
				for (int i = 0; i < n; ++i) {
					const float s0 = (float)i / n;
					const float s1 = (float)(i + 1) / n;
					if ((s0 + s1) * 0.5F > g)
						break; // past the grown share
					// only the part past the skin draws: the rest sits
					// inside the mass, so the strand reads as the
					// limb's own tail, reaching out of it and pulling
					// back in until nothing of it is left
					if ((s0 + s1) * 0.5F * strandLen < kBossRadius)
						continue;
					const Vector3 p0 = dirA * (strandLen * s0);
					const Vector3 p1 = dirA * (strandLen * s1);
					const Vector4 w0 = orientation *
						  MakeVector4(p0.x, p0.y, p0.z, 0.0F);
					const Vector4 w1 = orientation *
						  MakeVector4(p1.x, p1.y, p1.z, 0.0F);
					// the taper: full at the heart, pointed at the
					// free end
					DrawSegment(
						base + MakeVector3(w0.x + w1.x, w0.y + w1.y,
						                   w0.z + w1.z) * 0.5F,
						MakeVector3(w1.x - w0.x, w1.y - w0.y,
						           w1.z - w0.z),
						1.0F - 0.45F * (s0 + s1) * 0.5F);
				}
			}
		}

		void BossEntity::Render3D() {
			SPADES_MARK_FUNCTION();
			auto *r = &client.GetRenderer();

			for (const ServerBossPiece &p : pieces) {
				Handle<IModel> model;
				Matrix4 mat;
				Vector3 outward;
				if (!PieceFrame(p, model, mat, outward))
					continue;
				ModelRenderParam param;
				param.matrix = mat;
				// the silhouette: the ball shows through the walls
				// the way the horde's own specials do, in black - the
				// same xray the revealed players wear, always on, for
				// a ball you cannot see coming is no fun to run from
				if ((float)cg_bossXray) {
					param.xray = true;
					param.xrayColor = MakeVector3(0.0F, 0.0F, 0.0F);
				}
				r->RenderModel(*model, param);
			}

			// the tentacles: drop loops the ball grows out of its
			// heart, drawn after the mass so they read in front of it
			RenderTentacles();
		}
	} // namespace client
} // namespace spades
