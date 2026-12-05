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

// The ball's death: BossEntity builds the pieces' seats and throws
// them here; this file flies them apart and paints the blood they land
// in, with the body burst's own physics.

#include "BossBurstEntity.h"

#include "Client.h"
#include "GameConstants.h"
#include "GameMap.h"
#include "IAudioChunk.h"
#include "IAudioDevice.h"
#include "IRenderer.h"
#include "ParticleSpriteEntity.h"
#include "World.h"
#include <Core/Debug.h>
#include <Core/Math.h>
#include <Core/Settings.h>
#include <Core/TMPUtils.h>

#include <algorithm>
#include <iterator>

// The body burst's gore gate and volume, shared with the players'
// deaths; a boss burst is the same setting, just a wider one.
SPADES_SETTING(cg_bodyBurstGore);
SPADES_SETTING(cg_headshotGoreVolume);
SPADES_SETTING(cg_particles);
SPADES_SETTING(cg_blood);

namespace spades {

	namespace client {
		namespace {
			// total piece lifetime, in seconds: the pieces outlast
			// the chunks, for the parts are the whole corpse this
			// death leaves
			constexpr float PIECE_LIFETIME = 12.0F;
			constexpr float CHUNK_LIFETIME = 8.0F;
			// gravity (the z axis points down), same as GunCasing
			constexpr float CHUNK_GRAVITY = 32.0F;
			// velocity kept after a bounce
			constexpr float CHUNK_RESTITUTION = 0.46F;
			// burst sound / blood splat range (squared)
			constexpr float BURST_DIST_SQ = 40.0F * 40.0F;

			// Every burst's pieces at once, at most: the pieces are
			// whole models drawn, and a ball's death throws fifty of
			// them at a time, where a busy wave bursts several
			// players a second. A burst over the cap gets what is
			// left, or none.
#if defined(__ANDROID__)
			constexpr int kMaxLivePieces = 64;
#else
			constexpr int kMaxLivePieces = 256;
#endif
			int livePieces = 0;

			// the chunk models of the skull burst, scaled up for the
			// mass of the ball
			const char* const kChunkModels[] = {
				"Models/Effects/HeadBurst/Chunk1.kv6",
				"Models/Effects/HeadBurst/Chunk2.kv6",
				"Models/Effects/HeadBurst/Chunk3.kv6",
				"Models/Effects/HeadBurst/Chunk4.kv6",
				"Models/Effects/HeadBurst/Chunk5.kv6",
				"Models/Effects/HeadBurst/Chunk6.kv6",
				"Models/Effects/HeadBurst/Chunk7.kv6",
			};

			// burst sound files, the skull burst's own, pitched down
			const char* const kBurstSounds[] = {
				"Sounds/Effects/HeadBurst/HeadBurst1.opus",
				"Sounds/Effects/HeadBurst/HeadBurst2.opus",
				"Sounds/Effects/HeadBurst/HeadBurst3.opus",
				"Sounds/Effects/HeadBurst/HeadBurst4.opus",
			};

			// the death's second explosion: how long it waits before
			// playing the whole explosion again
			constexpr float ECHO_DELAY = 1.0F;
		}

		BossBurstEntity::BossBurstEntity(Client& cli, Vector3 origin,
		                                 std::vector<PieceSpec> specs)
		    : client(&cli), renderer(cli.GetRenderer()), origin(origin) {
			// The chunks of the mass, the skull burst's own scaled
			// up: a missing file leaves its chunk out and the pieces
			// stand alone.
			for (const char* name : kChunkModels) {
				try {
					chunkModels.push_back(renderer.RegisterModel(name));
				} catch (...) {
					// model file missing: skip it
				}
			}

			// The death's first stroke, played whole: the fountain
			// and the sound live in Detonate, for the same whole
			// explosion plays once more from Update, a second after
			// the first, so the death reads as a longer event.
			Detonate();

			// The parts wait out the first second: the ball bursts
			// without them - fountain, sound and chunks alone - and
			// the limbs fly only at the second stroke, Update's
			// echo, from the seats they were last drawn in.
			pending = std::move(specs);

			// the chunks of the mass between them, under the cap
			const int thrown = ThrowChunks();
			counted += thrown;
			livePieces += thrown;
		}

		void BossBurstEntity::Detonate() {
			Client& cli = *client;

			// the stroke's own range, judged fresh each time: the
			// second stroke is judged on its own, never on the
			// first's
			const float distSqr =
			  (cli.GetLastSceneDef().viewOrigin - origin)
			    .GetSquaredLength2D();

			// The blood drawn at the stroke itself: a fountain of it
			// at the ball's centre, thicker than the splats its
			// pieces land in, for a burst without its red is a
			// fireworks show - the body's own fountain, half again
			// as many.
			if ((bool)cg_particles && distSqr < BURST_DIST_SQ) {
				Handle<IImage> img = renderer.RegisterWhiteImage();
				uint32_t col = IntVectorToColor(MakeIntVector3(127, 0, 0));
				col = cli.GetWorld()->GetMap()->GetColorJit(col);
				const Vector4 blood = ConvertColorRGBA(IntVectorFromColor(col));
				const int sprays = SampleRandomInt(42, 66);
				for (int i = 0; i < sprays; i++) {
					auto ent =
					  stmp::make_unique<ParticleSpriteEntity>(cli, img, blood);
					ent->SetTrajectory(origin,
					                   (RandomVector() +
					                    MakeVector3(0, 0, -0.6F)) *
					                     9.0F);
					ent->SetRadius(0.5F);
					ent->SetLifeTime(3.0F, 0.0F, 1.0F);
					ent->SetBlockHitAction(BlockHitAction::BounceWeak);
					cli.AddLocalEntity(std::move(ent));
				}
			}

			// One of the burst sounds, the skull burst's own pick,
			// pitched down for the bigger thing; silent when it is
			// not installed.
			if (!cli.IsMuted() && distSqr < BURST_DIST_SQ) {
				const int pick = SampleRandomInt(
				  0, static_cast<int>(std::size(kBurstSounds)) - 1);
				Handle<IAudioChunk> sound;
				try {
					sound = cli.GetAudioDevice().RegisterSound(kBurstSounds[pick]);
				} catch (...) {
					// sound file missing: stay silent
				}
				if (sound) {
					AudioParam param;
					param.volume = static_cast<float>(cg_headshotGoreVolume);
					// larger reference distance keeps the burst
					// audible at range
					param.referenceDistance = 8.0F;
					param.pitch = 0.55F + SampleRandomFloat() * 0.2F;
					cli.GetAudioDevice().Play(sound.GetPointerOrNull(),
					                          origin, param);
				}
			}
		}

		int BossBurstEntity::ThrowChunks() {
			if (chunkModels.empty())
				return 0;
			const int room = kMaxLivePieces - livePieces;
			if (room <= 0)
				return 0;
			const int numChunks = std::min(SampleRandomInt(28, 34), room);
			for (int i = 0; i < numChunks; ++i) {
				Piece p;
				p.matrix = Matrix4::Translate(origin);
				// out of the centre every way at once, and up
				p.velocity =
				  MakeVector3(SampleRandomFloat() - SampleRandomFloat(),
				              SampleRandomFloat() - SampleRandomFloat(),
				              SampleRandomFloat() - SampleRandomFloat()) *
				    4.0F +
				  MakeVector3(0, 0, -1) * (4.0F + SampleRandomFloat() * 9.0F);
				p.angVel = MakeVector3(SampleRandomFloat() - SampleRandomFloat(),
				                       SampleRandomFloat() - SampleRandomFloat(),
				                       SampleRandomFloat() - SampleRandomFloat()) * 8.0F;
				p.scale = 0.06F + SampleRandomFloat() * 0.06F;
				p.life = CHUNK_LIFETIME;
				p.model = chunkModels[SampleRandomInt(
				  0, (int)chunkModels.size() - 1)];
				p.splatDone = false;
				pieces.push_back(p);
			}
			return numChunks;
		}

		BossBurstEntity::~BossBurstEntity() { livePieces -= counted; }

		int BossBurstEntity::ThrowPieces() {
			int room = kMaxLivePieces - livePieces;
			if (room <= 0)
				return 0;
			int thrown = 0;
			for (PieceSpec& s : pending) {
				if (!s.model || room <= 0)
					continue;
				Piece p;
				p.matrix = s.matrix;
				// out along the way the piece pointed, and a geyser
				// on top of it (the z axis points down)
				p.velocity =
				  s.outward * (3.0F + SampleRandomFloat() * 4.0F) +
				  RandomVector() * 2.0F +
				  MakeVector3(0, 0, -1) * (3.0F + SampleRandomFloat() * 6.0F);
				p.angVel = MakeVector3(SampleRandomFloat() - SampleRandomFloat(),
				                       SampleRandomFloat() - SampleRandomFloat(),
				                       SampleRandomFloat() - SampleRandomFloat()) * 10.0F;
				p.scale = s.scale;
				p.life = PIECE_LIFETIME;
				p.model = s.model;
				p.splatDone = false;
				pieces.push_back(p);
				--room;
				++thrown;
			}
			// the parts have taken their one flight: the list they
			// came in on is spent
			pending.clear();
			return thrown;
		}

		bool BossBurstEntity::Update(float dt) {
			// the death's own clock, and its second stroke: the
			// limbs wait out the whole first second - the ball
			// bursts without them - and fly only here, with the
			// whole explosion played again around them: the
			// fountain and the sound, the parts from the seats they
			// were last drawn in, and a fresh volley of chunks out
			// of the same centre, so the death reads as two waves,
			// not one
			age += dt;
			if (!echoDone && age >= ECHO_DELAY) {
				echoDone = true;
				Detonate();
				const int thrown = ThrowPieces() + ThrowChunks();
				counted += thrown;
				livePieces += thrown;
			}

			if (pieces.empty())
				// nothing in flight: over, unless the second stroke
				// still owes the parts their one flight
				return !echoDone && !pending.empty();

			// fog cull on the burst origin
			float distSqr =
			  (client->GetLastSceneDef().viewOrigin - origin).GetSquaredLength2D();
			if (distSqr > FOG_DISTANCE_SQ)
				return false;

			const Handle<GameMap>& map = client->GetWorld()->GetMap();
			SPAssert(map);

			bool anyAlive = false;
			for (auto& p : pieces) {
				if (p.life <= 0.0F)
					continue;

				p.life -= dt;

				Matrix4 lastMat = p.matrix;

				// tumble
				p.matrix = p.matrix * Matrix4::Rotate(MakeVector3(1, 0, 0), p.angVel.x * dt);
				p.matrix = p.matrix * Matrix4::Rotate(MakeVector3(0, 1, 0), p.angVel.y * dt);
				// move in world space (left-multiply, same as GunCasing:
				// right-multiplying would bend the path through the tumble)
				p.matrix = Matrix4::Translate(p.velocity * dt) * p.matrix;
				p.velocity.z += CHUNK_GRAVITY * dt;

				IntVector3 lp = p.matrix.GetOrigin().Floor();

				// dropped into water: vanish with a blood splash
				if (lp.z >= 63) {
					p.life = 0.0F;
					if (!p.splatDone) {
						p.splatDone = true;
						if (distSqr < BURST_DIST_SQ)
							BloodSplat(*map, p.matrix.GetOrigin(), p.velocity);
					}
					continue;
				}

				if (map->ClipWorld(lp.x, lp.y, lp.z)) {
					// bounced off a surface (GunCasing collision logic)
					IntVector3 lp2 = lastMat.GetOrigin().Floor();
					if (lp.z != lp2.z &&
					    ((lp.x == lp2.x && lp.y == lp2.y) ||
					     !map->ClipWorld(lp.x, lp.y, lp2.z))) {
						p.velocity.z = -p.velocity.z;
					} else if (lp.x != lp2.x &&
					           ((lp.y == lp2.y && lp.z == lp2.z) ||
					            !map->ClipWorld(lp2.x, lp.y, lp.z))) {
						p.velocity.x = -p.velocity.x;
					} else if (lp.y != lp2.y &&
					           ((lp.x == lp2.x && lp.z == lp2.z) ||
					            !map->ClipWorld(lp.x, lp2.y, lp.z))) {
						p.velocity.y = -p.velocity.y;
					} else {
						// stuck in geometry: drop this piece
						p.life = 0.0F;
						continue;
					}

					p.matrix = lastMat;
					p.velocity *= CHUNK_RESTITUTION;
					p.angVel *= CHUNK_RESTITUTION;

					// blood mark where the piece lands (first impact only)
					if (!p.splatDone) {
						p.splatDone = true;
						if (distSqr < BURST_DIST_SQ)
							BloodSplat(*map, lastMat.GetOrigin(), p.velocity);
					}
				}

				if (p.life > 0.0F)
					anyAlive = true;
			}

			return anyAlive;
		}

		void BossBurstEntity::Render3D() {
			if (pieces.empty())
				return;

			ModelRenderParam param;
			for (const auto& p : pieces) {
				if (p.life <= 0.0F)
					continue;
				param.matrix = p.matrix * Matrix4::Scale(p.scale);
				renderer.RenderModel(*p.model, param);
			}
		}

		void BossBurstEntity::BloodSplat(GameMap& map, Vector3 pos, Vector3 vel) {
			// Client::Bleed is private; reproduce its particle look
			// here, the same as the body burst's
			if (!cg_particles)
				return;

			// persistent marks on the blocks (same gate as vanilla spatter)
			if ((int)cg_blood >= 2)
				client->SpatterBlood(pos, vel);

			Handle<IImage> img = renderer.RegisterWhiteImage();
			uint32_t col = IntVectorToColor(MakeIntVector3(127, 0, 0));
			col = map.GetColorJit(col); // jit the colour
			Vector4 color = ConvertColorRGBA(IntVectorFromColor(col));

			int splats = SampleRandomInt(7, 14);
			for (int i = 0; i < splats; i++) {
				auto ent = stmp::make_unique<ParticleSpriteEntity>(*client, img, color);
				Vector3 velBias = MakeVector3(0, 0, -0.5F);
				ent->SetTrajectory(pos, (RandomVector() + velBias * 0.5F) * 4.0F);
				ent->SetRadius(0.4F);
				ent->SetLifeTime(3.0F, 0.0F, 1.0F);
				ent->SetBlockHitAction(BlockHitAction::BounceWeak);
				client->AddLocalEntity(std::move(ent));
			}
		}
	} // namespace client
} // namespace spades
