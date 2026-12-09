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
 along with ZeroSpades.	 If not, see <http://www.gnu.org/licenses/>.

 */

// The puffs, their drift and the hiss are Serius_Sim's smoke grenade, made
// into one emitter the server drives.

#include "Smoke.h"

#include <algorithm>
#include <vector>
#include <cmath>

#include "Client.h"
#include "CTFGameMode.h"
#include "GameMap.h"
#include "IAudioDevice.h"
#include "IModel.h"
#include "IRenderer.h"
#include "NetProtocol.h"
#include "StoreState.h"
#include "StoreParser.h"
#include <Training/Protocol.h>
#include "World.h"
#include "ParticleSpriteEntity.h"
#include "SentryEntity.h"
#include "BossEntity.h"
#include "SmokeSpriteEntity.h"
#include <Core/Debug.h>
#include <Core/Settings.h>

DEFINE_SPADES_SETTING(cg_smokeVolume, "1");

// Live-tunable orientation fixes (degrees), applied in the MODEL's local
// frame in Render3D, i.e. constant corrections valid for every flight
// direction. Adjust in the in-game console without recompiling, then
// freeze the winning values here.
//   cg_rocketPitchFix : tilt the nose around local X
//   cg_rocketYawFix   : spin in the model plane (around local Z)
//   cg_rocketRollFix  : roll around the flight axis (local Y)
// Rocket.kv6 warhead is along -Y (community model; confirmed in game:
// cg_rocketPitchFix 180 makes the rocket fly nose-first).
// Frozen as the default below. If the fins look upside-down in flight,
// add roll 180 (pitch 180 flips the local Z axis).
DEFINE_SPADES_SETTING(cg_rocketYawFix, "0");
DEFINE_SPADES_SETTING(cg_rocketPitchFix, "180");
DEFINE_SPADES_SETTING(cg_rocketRollFix, "0");

// Flight "woosh" loop volume. DEFINE lives ONLY here (Smoke.cpp
// is the only file that reads this CVar; a duplicate DEFINE anywhere
// else = linker error).
DEFINE_SPADES_SETTING(cg_rocketWooshVolume, "1");

// Detonation boom tuning (LIVE, console, no rebuild):
//   cg_rocketBoomVolume : multiplies the manual 2D falloff of the
//     detonation boom. 1 = old volume, 1.5 = +50% (the fire sample
//     used to mask the close-range boom; the sample was shortened,
//     this boosts what remains).
//   cg_rocketBoomPitch  : 1 = normal; 0.8 = deeper boom, separates
//     it spectrally from the fire crack (less masking).
DEFINE_SPADES_SETTING(cg_rocketBoomVolume, "1.5");
DEFINE_SPADES_SETTING(cg_rocketBoomPitch, "0.85");


// The Rocket sub packet of the Smoke extension and the "/rocket" chat
// command, both behind this switch: 0 and neither launches - the
// sub packet dropped on arrival, the command answered in the chat
// log. The DEFINE lives ONLY here (Smoke.cpp is the only file that
// defines it; ClientUI.cpp says an extern); a duplicate DEFINE
// anywhere else = linker error.
DEFINE_SPADES_SETTING(cg_rpgRocket, "1");

namespace spades {
	namespace client {
		namespace {
			// The hiss lasts about 9 s; while a smoke keeps coming it is played
			// again a little before it ends, so the two overlap rather than cut.
			constexpr float kSoundPeriod = 8.5F;
			// A puff lives this long at most, so a long smoke keeps a steady
			// number of them rather than piling up; it is topped up as they go.
			constexpr float kMaxPuffLife = 8.0F;
			constexpr float kPuffFadeIn = 0.25F;
		} // namespace

		SmokeEntity::SmokeEntity(Client& client, IAudioDevice* audio, Handle<IAudioChunk> sound,
		                         const SmokeParams& params, std::shared_ptr<bool> stop)
		    : client(client), audio(audio), sound(std::move(sound)), params(params),
		      stop(std::move(stop)) {}

		void SmokeEntity::Puff(float untilGone) {
			const float r = params.radius;
			// How much of a grenade's cloud (radius 5) this one is: puffs as
			// big and as many in proportion, within what reads as smoke.
			const float k = std::max(0.2F, std::min(r / 5.0F, 4.0F));

			Vector3 off = RandomUnitVector();
			off.z = std::fabs(off.z) * 0.4F; // z is down: near the ground, not under it
			Vector3 vel;
			float size, growth, damp;
			if (params.style == SmokeParams::Column) {
				// A thin plume rising
				off.x *= r * 0.15F;
				off.y *= r * 0.15F;
				vel = MakeVector3((SampleRandomFloat() - 0.5F) * 0.6F,
				                  (SampleRandomFloat() - 0.5F) * 0.6F,
				                  -7.0F - SampleRandomFloat() * 5.0F);
				size = (0.9F + SampleRandomFloat() * 0.5F) * std::max(0.6F, k);
				growth = 0.22F;
				damp = 0.9F;
			} else if (params.style == SmokeParams::Ground) {
				// A heavy vapour lying in the floor: what lift it has it
				// loses, the drift along the ground is a crawl, and its
				// life is short enough that the bed never stops looking
				// freshly poured - and it stays low, so a trail of it
				// reads as fog on the way in, never a plume over it. Its
				// weight is the look: a puff pours big, wide and slow,
				// barely stirs, and swells at its own leisure rather
				// than blooming - what motion it has is its own inertia, a
				// settling that only ever goes down.
				// The bed is a valley, not a lid: the pour at the centre
				// sits on the floor, thick and out in the open, while the
				// pour at the rim is born sinking into the ground - z is
				// down, so the further a puff lays from the bed's middle,
				// the deeper it starts under the floor's surface, and the
				// earth's own occlusion thins it to a fade at the sides.
				off.x *= r * 0.6F;
				off.y *= r * 0.6F;
				off.z = 0.36F + std::sqrt(off.x * off.x + off.y * off.y) * 0.72F;
				vel = MakeVector3((SampleRandomFloat() - 0.5F) * 0.15F,
				                  (SampleRandomFloat() - 0.5F) * 0.15F,
				                  (SampleRandomFloat() - 0.5F) * 0.06F - 0.035F);
				size = (1.0F + SampleRandomFloat() * 0.5F) * std::max(0.6F, std::min(k, 1.5F));
				growth = 0.035F;
				damp = 0.992F;
			} else if (params.style == SmokeParams::Spray) {
				// The tell a breath charges: drops of the colour itself,
				// thrown up off the origin to fall again - the splash of
				// blood read in the shade the server sends, a drop half
				// a block across reads, gone almost as soon as it lands.
				off = RandomUnitVector();
				off *= 0.3F;
				vel = MakeVector3((SampleRandomFloat() - 0.5F) * 3.0F,
				                  (SampleRandomFloat() - 0.5F) * 3.0F,
				                  -2.5F - SampleRandomFloat() * 3.5F);
				auto drop = stmp::make_unique<ParticleSpriteEntity>(
				  client, client.GetRenderer().RegisterWhiteImage(),
				  params.color);
				drop->SetTrajectory(params.origin + off, vel, 1.0F, 1.0F);
				drop->SetRadius(0.32F + SampleRandomFloat() * 0.20F);
				const float dropLife = 0.55F + SampleRandomFloat() * 0.30F;
				drop->SetLifeTime(dropLife, 0.02F, dropLife * 0.5F);
				drop->SetBlockHitAction(BlockHitAction::BounceWeak);
				client.AddLocalEntity(std::move(drop));
				return;
			} else {
				// A wide cloud, spreading low
				off.x *= r;
				off.y *= r;
				vel = MakeVector3((SampleRandomFloat() - 0.5F) * 8.0F * k,
				                  (SampleRandomFloat() - 0.5F) * 8.0F * k,
				                  -4.35F - SampleRandomFloat() * 4.3F);
				size = (3.2F + SampleRandomFloat() * 1.5F) * std::max(0.5F, std::min(k, 1.5F));
				growth = 0.8F;
				damp = 0.94F;
			}

			auto ent = stmp::make_unique<SmokeSpriteEntity>(client, params.color, 60.0F,
			                                               SmokeSpriteEntity::Type::Steady);
			ent->SetTrajectory(params.origin + off, vel, damp, 0.0F);
			ent->SetRotation(SampleRandomFloat() * kTwoPi);
			ent->SetRadius(size, growth, 0.3F);
		// A ground bed is gone almost as soon as it is poured, so a
		// trail of it swaps its colour fast; the others can linger.
			const float life = std::max(0.5F, std::min(untilGone, kMaxPuffLife)) +
			                   SampleRandomFloat() *
			                       (params.style == SmokeParams::Ground ? 0.15F : 0.5F);
			ent->SetLifeTime(life, kPuffFadeIn, std::min(params.fade, life * 0.5F) + 0.01F);
			ent->SetBlockHitAction(BlockHitAction::Ignore);
			client.AddLocalEntity(std::move(ent));
		}

		bool SmokeEntity::Update(float dt) {
			age += dt;
			if (*stop || age >= params.duration)
				return false; // the puffs out there fade by themselves

			// The hiss, again while it keeps coming
			if (params.sound && audio && sound) {
				soundTimer -= dt;
				if (soundTimer <= 0.0F) {
					soundTimer += kSoundPeriod;
					AudioParam p;
					p.volume = static_cast<float>(cg_smokeVolume);
					audio->Play(sound.GetPointerOrNull(), params.origin, p);
				}
			}

			// A grenade's cloud (radius 5) puffs 40 times a second, a column 14;
			// a bigger or smaller one in proportion to its area. A ground bed
			// keeps its own steady pace: freshness is the look, not volume.
			const float k = std::max(0.2F, std::min(params.radius / 5.0F, 4.0F));
			float interval;
			if (params.style == SmokeParams::Column)
				interval = 0.07F / std::max(1.0F, k);
			else if (params.style == SmokeParams::Ground)
				interval = 0.05F;
			else if (params.style == SmokeParams::Spray)
				interval = 0.03F;
			else
				interval = std::max(0.01F, 0.025F / (k * k));
			puffTimer -= dt;
			int budget = 64; // after a long frame, catch up only so far
			while (puffTimer <= 0.0F && budget-- > 0) {
				puffTimer += interval;
				Puff(params.duration + params.fade - age);
			}
			if (puffTimer < 0.0F)
				puffTimer = 0.0F;
			return true;
		}

		std::shared_ptr<bool> SmokeRegistry::Start(int id) {
			auto flag = std::make_shared<bool>(false);
			if (id == SmokeParams::kAnonymous)
				return flag;
			Clear(id);
			smokes[id] = flag;
			return flag;
		}

		void SmokeRegistry::Clear(int id) {
			if (id == SmokeParams::kAnonymous) {
				for (auto& s : smokes)
					*s.second = true;
				smokes.clear();
				return;
			}
			auto it = smokes.find(id);
			if (it != smokes.end()) {
				*it->second = true;
				smokes.erase(it);
			}
		}

		// detonation flash light tunables (RocketEntity's equivalents
		// are private there; keep the two in sync)
		static constexpr float kFlashRadius = 6.0f; // 4x rifle bullet flash
		static constexpr float kFlashTime = 0.5f;    // s, decaying

		RocketEntity::RocketEntity(Client &cli, IAudioDevice *audio,
		                           Handle<IAudioChunk> woosh,
		                           Vector3 muzzlePos, Vector3 dir)
		    : client(cli), audioDevice(audio), wooshChunk(std::move(woosh)),
		      position(muzzlePos), direction(dir.Normalize()) {
			SPADES_MARK_FUNCTION();

			// first "woosh" right at launch, then Update re-triggers
			// it every WooshInterval (= exact duration of the sample)
			if (audioDevice && wooshChunk) {
				AudioParam param;
				param.volume = (float)cg_rocketWooshVolume;
				audioDevice->Play(wooshChunk.GetPointerOrNull(),
				                  position, param);
				wooshTimer = WooshInterval;
			}

			// grenade blast sample for the detonation boom
			// (played once by RocketFlashEntity at the detonation)
			if (audioDevice)
				explodeChunk = audioDevice->RegisterSound(
				  "Sounds/Weapons/Grenade/Explode1.opus");

			auto *r = &client.GetRenderer();
			rocketModel = r->RegisterModel(
			  "WeaponMods/GrenadeRPG/Models/Weapons/Rifle/Rocket.kv6");

			// map for block collision
			if (client.GetWorld())
				map = client.GetWorld()->GetMap();
		}

		RocketEntity::~RocketEntity() { SPADES_MARK_FUNCTION(); }

		void RocketEntity::Preload(IRenderer *r) {
			// models will register on first use otherwise
			r->RegisterModel(
			  "WeaponMods/GrenadeRPG/Models/Weapons/Rifle/Rocket.kv6");
		}

		void RocketEntity::SpawnExplosionAt(Vector3 pos) {
			SPADES_MARK_FUNCTION();

			// explosion smoke: wider and denser than the grenade's, and it
			// lasts 3x longer (ExplosionLifeTime)
			for (int i = 0; i < 8; i++) {
				auto ent = stmp::make_unique<SmokeSpriteEntity>(
				  client, MakeVector4(0.9f, 0.9f, 0.9f, 1.0f), 60.0f,
				  SmokeSpriteEntity::Type::Explosion);
				ent->SetTrajectory(pos, RandomUnitVector() * 1.5f, 1.0f, 0.0f);
				ent->SetRotation(SampleRandomFloat() * kTwoPi);
				// burst clouds +50%
				ent->SetRadius(1.8f + SampleRandomFloat() * SampleRandomFloat() * 0.9f,
				               4.5f, 0.2f);
				ent->SetLifeTime(ExplosionLifeTime + SampleRandomFloat() * 0.4f,
				                 0.0f, 1.5f);
				ent->SetBlockHitAction(BlockHitAction::Ignore);
				client.AddLocalEntity(std::move(ent));
			}

			// bright detonation flash: 4x a rifle bullet flash,
			// decaying over ExplosionLightTime. Also plays the
			// detonation boom (hosted here because RocketEntity is
			// removed at the explosion).
			auto flash = stmp::make_unique<RocketFlashEntity>(
			  client, audioDevice, explodeChunk, pos);
			client.AddLocalEntity(std::move(flash));

			// lingering dark-gray smoke at the impact point: ~2.5 s,
			// as wide as the impact zone, rising ~7 units total
			// (DarkSmokeRiseSpeed * DarkSmokeLifeTime). z is
			// inverted: rise speed negative, gravScale 0 so the
			// engine's particle gravity does not pull the puffs back
			// down.
			for (int i = 0; i < DarkSmokeCount; i++) {
				Vector3 off = RandomUnitVector();
				off.z = 0.f;
				auto ent = stmp::make_unique<SmokeSpriteEntity>(
				  client, MakeVector4(0.18f, 0.18f, 0.18f, 0.95f), 60.0f,
				  SmokeSpriteEntity::Type::Steady);
				ent->SetTrajectory(pos + off * 0.4f,
				  MakeVector3(0.f, 0.f, -DarkSmokeRiseSpeed), 1.0f, 0.0f);
				ent->SetRotation(SampleRandomFloat() * kTwoPi);
				ent->SetRadius(
				  DarkSmokeRadius + SampleRandomFloat() * 0.5f, 0.12f);
				ent->SetLifeTime(
				  DarkSmokeLifeTime + SampleRandomFloat() * 0.5f,
				  0.3f, 0.8f);
				ent->SetBlockHitAction(BlockHitAction::Ignore);
				client.AddLocalEntity(std::move(ent));
			}
		}

		bool RocketEntity::Update(float dt) {
			SPADES_MARK_FUNCTION();

			age += dt;

			// --- flight "woosh" loop: Play returns no handle (the
			//     device has no stop API), so the short sample is
			//     re-triggered at its EXACT duration while the rocket
			//     flies. On explosion Update returns false and the
			//     loop simply stops re-triggering: the last chunk tail
			//     (at most WooshInterval, keep the sample short) is
			//     masked by the explosion sound.
			wooshTimer -= dt;
			if (audioDevice && wooshChunk && wooshTimer <= 0.f) {
				AudioParam param;
				param.volume = (float)cg_rocketWooshVolume;
				audioDevice->Play(wooshChunk.GetPointerOrNull(),
				                  position, param);
				wooshTimer = WooshInterval;
			}

			// --- move: constant speed along the launch direction,
			//     plus a light gravity drop. +z is DOWN in this
			//     engine, so the drop pulls the z of the velocity
			//     toward the ground. The server simulates this exact
			//     flight (Sources/Training/Grenade.cpp,
			//     rocket_impact), a block a tick.
			Vector3 prevPos = position;
			Vector3 vel = direction * Speed;
			vel.z += Gravity * age;
			position += vel * dt;

			Vector3 stepVec = position - prevPos;
			float step = stepVec.GetLength();
			traveled += step;

			// --- block collision: burst where the rocket hits ---
			// Two guards:
			// (1) GENEROUS SCAN: CastRay2's DDA crosses ONE grid plane
			//     per iteration, so a diagonal step of length 1.73
			//     needs up to 3 iterations ((int)step + 1 = 2 was
			//     skipping the entry voxel on oblique hits).
			// (2) NO TUNNELING: startSolid (rocket inside a solid
			//     voxel: point-blank spawn, or an entry voxel the scan
			//     skipped last frame) detonates right there.
			//     Otherwise every frame spent inside the wall would
			//     suppress the hit: one missed entry = a rocket that
			//     flew through the whole wall.
			if (map && step > 0.f) {
				GameMap::RayCastResult res =
				  map->CastRay2(prevPos, stepVec / step,
				                (int)(step * 2.f) + 4);
				if (res.hit && !res.startSolid) {
					SpawnExplosionAt(res.hitPos);
					return false;
				}
				if (res.startSolid) {
					// inside a solid voxel: never tunnel through
					SpawnExplosionAt(position);
					return false;
				}
			}

			// --- air burst at max range (300 blocks) if nothing was hit ---
			if (traveled >= MaxRange) {
				SpawnExplosionAt(position);
				return false;
			}

			// --- smoke trail puffs (SmokeSpriteEntity, engine-side:
			//     no sandbox, drawn anywhere on the map). Wide, opaque
			//     puffs replace the removed Flame.kv6 exhaust model.
			//     Close to the shooter the puffs are shifted to the
			//     RIGHT of the flight axis (view convention: +X is
			//     left, so the shooter's right is -X: lateral =
			//     up x direction), fading to zero after ~30 units, so
			//     the trail stops blocking the view right after
			//     launch.
			smokeTimer -= dt;
			if (smokeTimer <= 0.f && age < SmokeInterval * 60.f) {
				Vector3 lateral =
				  Vector3::Cross(MakeVector3(0.f, 0.f, 1.f), direction).Normalize();
				float nearBias = Clamp(1.f - traveled / 30.f, 0.f, 1.f);
				Vector3 puffPos = position - direction * 0.5f +
				                  lateral * 0.6f * nearBias;
				auto ent = stmp::make_unique<SmokeSpriteEntity>(
				  client, MakeVector4(0.85f, 0.85f, 0.85f, 0.95f), 100.f,
				  SmokeSpriteEntity::Type::Steady);
				ent->SetTrajectory(puffPos,
				                    MakeVector3(0.f, 0.f, 0.05f), 0.9f, 0.f);
				ent->SetRadius(SmokeRadius, SmokeGrowth);
				ent->SetLifeTime(SmokeLifeTime, 0.05f, 0.35f); // fast fade in/out
				ent->SetBlockHitAction(BlockHitAction::Ignore);
				client.AddLocalEntity(std::move(ent));
				smokeTimer = SmokeInterval;
			}

			// hard safety cap: full flight (300 blocks at 60 u/s) lasts ~5 s
			return age < 60.f;
		}

		void RocketEntity::Render3D() {
			SPADES_MARK_FUNCTION();

			auto *r = &client.GetRenderer();

			// Build an orthonormal basis directly from the flight
			// direction. This is EXACT for every launch angle, unlike
			// a yaw/pitch Euler decomposition, which mixed a wrong
			// yaw sign with a bogus corrective pitch: those two errors
			// happened to cancel only for some directions, so the
			// model orientation changed with the firing angle.
			// (Conventions verified in Sources/Core/Math.{h,cpp}: Matrix4
			// is column-major, mat * v transforms points, FromAxis(a1,
			// a2, a3, origin) sets a1/a2/a3 as the X/Y/Z axis images.)
			//
			// Model frame assumption: Rocket.kv6 nose points along +Y.
			// The two Fix CVars below are applied in the MODEL's local
			// frame (before the basis), so they are constant corrections
			// valid for every flight direction:
			//   cg_rocketPitchFix : tilt nose around local X (180 = fly
			//                       tail-first if the kv6 nose is -Y)
			//   cg_rocketYawFix   : spin around local Z (model plane)
			//   cg_rocketRollFix  : roll around the flight axis (local Y)
			Vector3 fwd = direction; // model +Y is mapped onto this
			Vector3 ref = MakeVector3(0.f, 0.f, 1.f); // world up
			if (fabsf(fwd.z) > 0.999f)
				ref = MakeVector3(0.f, 1.f, 0.f);    // avoid degenerate cross
			Vector3 right = Vector3::Cross(fwd, ref).Normalize();
			Vector3 up = Vector3::Cross(right, fwd).Normalize();

			float d2r = (float)kPi / 180.f;
			// NOTE: Settings::ItemHandle exposes operator float(), not
			// a FloatValue member (checked in Sources/Core/Settings.h).
			// The rocket flies at 0.0425: the launch scale was
			// brought 15 percent down, the rocket read too big
			// against the world it struck.
			Matrix4 mat = Matrix4::FromAxis(right, fwd, up, position) *
			              Matrix4::Rotate(MakeVector3(1, 0, 0),
			                              (float)cg_rocketPitchFix * d2r) *
			              Matrix4::Rotate(MakeVector3(0, 0, 1),
			                              (float)cg_rocketYawFix * d2r) *
			              Matrix4::Rotate(MakeVector3(0, 1, 0),
			                              (float)cg_rocketRollFix * d2r) *
			              Matrix4::Scale(0.0425f);
			ModelRenderParam p;
			p.matrix = mat;
			r->RenderModel(*rocketModel, p);

			// glow along the flight: 2x a rifle bullet flash,
			// warm exhaust orange
			DynamicLightParam light;
			light.type = DynamicLightTypePoint;
			light.origin = position;
			light.radius = FlightLightRadius;
			light.color = MakeVector3(1.0f, 0.7f, 0.35f);
			r->AddLight(light);
		}

		RocketFlashEntity::RocketFlashEntity(Client &cli, IAudioDevice *audio,
		                                     Handle<IAudioChunk> chunk,
		                                     Vector3 pos)
		    : client(cli), audioDevice(audio), origin(pos) {
			// SINGLE detonation boom, played in 2D (PlayLocal) with a
			// MANUAL distance falloff, which keeps distant explosions
			// audible while still quieter than close ones:
			//   volume = cg_rocketBoomVolume * BlastVolume / (1 + dist/12)
			//     0 blk -> 9.0 | 10 blk -> 4.9 | 30 blk -> 2.6
			//    60 blk -> 1.5 | 100 blk -> 0.94   (at boost 1.5)
			// Played right at the impact: delaying the boom to dodge
			// the fire sample's masking was tested and removed - the
			// masking is fixed at the sample level, not on the clock.
			if (audioDevice && chunk) {
				float dist = 1.f;
				if (client.GetWorld()) {
					auto lp = client.GetWorld()->GetLocalPlayer();
					if (lp)
						dist = (origin - lp->GetEye()).GetLength();
				}
				AudioParam param;
				param.volume = (float)cg_rocketBoomVolume * BlastVolume /
				               (1.f + dist / 12.f);
				param.pitch = (float)cg_rocketBoomPitch;
				audioDevice->PlayLocal(chunk.GetPointerOrNull(), param);
			}
		}

		bool RocketFlashEntity::Update(float dt) {
			SPADES_MARK_FUNCTION();
			age += dt;
			return age < kFlashTime;
		}

		void RocketFlashEntity::Render3D() {
			SPADES_MARK_FUNCTION();
			auto *r = &client.GetRenderer();
			float per = Clamp(age / kFlashTime, 0.f, 1.f);
			DynamicLightParam light;
			light.type = DynamicLightTypePoint;
			light.origin = origin;
			// 4x a rifle bullet flash, decaying to nothing
			light.radius = kFlashRadius * (1.f - per);
			light.color = MakeVector3(1.0f, 0.75f, 0.4f);
			r->AddLight(light);
		}

		void ApplySmokePacket(NetPacketReader& r, Client& client) {
			if (r.GetNumRemainingBytes() < 1) {
				SPLog("Dropped a truncated Smoke packet");
				return;
			}
			const int sub = r.ReadByte();
			switch (sub) {
				case SmokeRegistry::kSubSmoke: {
					// id style xyz radius rgb opacity duration fade flags
					if (r.GetNumRemainingBytes() < 1 + 1 + 12 + 1 + 4 + 2 + 1 + 1) {
						SPLog("Dropped a Smoke of the wrong size");
						return;
					}
					SmokeParams p;
					p.id = r.ReadByte();
					p.style = r.ReadByte();
					if (p.style != SmokeParams::Column && p.style != SmokeParams::Ground &&
					    p.style != SmokeParams::Blast && p.style != SmokeParams::Spray)
						p.style = SmokeParams::Cloud; // an unknown style: a cloud
					const float x = r.ReadFloat(), y = r.ReadFloat(), z = r.ReadFloat();
					p.origin = MakeVector3(x, y, z);
					p.radius = std::max(1.0F, static_cast<float>(r.ReadByte()));
					const float cr = r.ReadByte() / 255.0F, cg = r.ReadByte() / 255.0F,
					            cb = r.ReadByte() / 255.0F, ca = r.ReadByte() / 255.0F;
					p.color = MakeVector4(cr, cg, cb, ca);
					p.duration = static_cast<float>(r.ReadShort()) / 10.0F;
					p.fade = static_cast<float>(r.ReadByte()) / 10.0F;
					p.sound = (r.ReadByte() & 1) != 0;
					if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
						SPLog("Dropped a Smoke somewhere that is nowhere");
						return;
					}
					client.StartSmoke(p);
				} break;
				case SmokeRegistry::kSubClear: {
					if (r.GetNumRemainingBytes() < 1) {
						SPLog("Dropped a Clear Smoke of the wrong size");
						return;
					}
					client.ClearSmoke(r.ReadByte());
				} break;
				case SmokeRegistry::kSubPath: {
					// id r g b count then the way as its turns: the first
					// point whole, each later one a byte of delta apiece.
					if (r.GetNumRemainingBytes() < 1 + 3 + 1) {
						SPLog("Dropped a Path of the wrong size");
						return;
					}
					const int front = r.ReadByte();
					const float cr = r.ReadByte() / 255.0F, cg = r.ReadByte() / 255.0F,
					            cb = r.ReadByte() / 255.0F;
					const int count = r.ReadByte();
					if (count == 0) {
						client.ClearTrailPath(static_cast<std::uint8_t>(front));
						break;
					}
					if (r.GetNumRemainingBytes() < 5 + 3 * (count - 1)) {
						SPLog("Dropped a Path truncated in the middle of its way");
						return;
					}
					std::vector<Vector3> pts;
					pts.reserve(count);
					int x = static_cast<int16_t>(r.ReadShort());
					int y = static_cast<int16_t>(r.ReadShort());
					int z = r.ReadByte();
					pts.push_back(MakeVector3(static_cast<float>(x),
					                          static_cast<float>(y), static_cast<float>(z)));
					for (int k = 1; k < count; ++k) {
						x += static_cast<int8_t>(r.ReadByte());
						y += static_cast<int8_t>(r.ReadByte());
						z += static_cast<int8_t>(r.ReadByte());
						pts.push_back(MakeVector3(static_cast<float>(x),
						                          static_cast<float>(y),
						                          static_cast<float>(z)));
					}
					client.SetTrailPath(static_cast<std::uint8_t>(front),
					                     MakeVector3(cr, cg, cb), std::move(pts));
				} break;
				case SmokeRegistry::kSubTurret: {
					// count then each gun as 9 bytes: id level, x y as
					// i16, z as u8, locked, the quantized aim. The
					// whole set of the server's guns, replacing
					// everything sent before: count 0 is a whole truth
					// too - none are standing.
					if (r.GetNumRemainingBytes() < 1) {
						SPLog("Dropped a Turrets of the wrong size");
						return;
					}
					const int count = r.ReadByte();
					if (r.GetNumRemainingBytes() < 9 * count) {
						SPLog("Dropped a Turrets truncated in the middle of its guns");
						return;
					}
					std::vector<ServerTurret> guns;
					guns.reserve(count);
					for (int k = 0; k < count; ++k) {
						ServerTurret t;
						t.id = static_cast<std::uint8_t>(r.ReadByte());
						t.level = static_cast<std::uint8_t>(r.ReadByte());
						t.x = static_cast<int16_t>(r.ReadShort());
						t.y = static_cast<int16_t>(r.ReadShort());
						t.z = r.ReadByte();
						t.locked = (r.ReadByte() & 1) != 0;
						t.yaw_pack = static_cast<std::uint8_t>(r.ReadByte());
						t.pitch_pack = static_cast<std::uint8_t>(r.ReadByte());
						guns.push_back(t);
					}
					client.ApplyTurrets(std::move(guns));
				} break;
				case SmokeRegistry::kSubTurretShot: {
					// one id, the gun that fired, at the tick the shot
					// landed: the tracer, the flash, the report
					if (r.GetNumRemainingBytes() < 1) {
						SPLog("Dropped a Turret Shot of the wrong size");
						return;
					}
					client.ServerTurretFired(static_cast<std::uint8_t>(r.ReadByte()));
				} break;
				case SmokeRegistry::kSubCore: {
					// x y as i16 and the plane of the column's top as u8:
					// the cell the core stands on, whose flag this moves -
					// the only packet that can say a move, a vanilla one
					// always telling of a capture or a drop nobody made.
					if (r.GetNumRemainingBytes() < 2 + 2 + 1) {
						SPLog("Dropped a Core of the wrong size");
						return;
					}
					const auto x = static_cast<std::int16_t>(r.ReadShort());
					const auto y = static_cast<std::int16_t>(r.ReadShort());
					const auto z = static_cast<float>(r.ReadByte());
					World* world = client.GetWorld();
					if (!world)
						break;
					stmp::optional<IGameMode&> mode = world->GetMode();
					if (mode && mode->ModeType() == IGameMode::m_CTF) {
						auto& ctf = dynamic_cast<CTFGameMode&>(mode.value());
						// The flag hops to the top of the column, and the base
						// one plane beneath it: the tent the client draws for
						// the base stands at the core's foot, so a mid game
						// move takes the dress along with the flag.
						ctf.GetTeam(0).flagPos = MakeVector3(static_cast<float>(x) + 0.5F,
						                                     static_cast<float>(y) + 0.5F, z);
						ctf.GetTeam(0).basePos = MakeVector3(static_cast<float>(x) + 0.5F,
						                                      static_cast<float>(y) + 0.5F,
						                                      z + 1.0F);
					}
				} break;
				case SmokeRegistry::kSubStore: {
				// The store's own word, which only a tower defense world
				// speaks. One player's purse, the wave and core, and every
				// upgrade they own.
				//
				// The packet id and this sub packet byte have both been
				// eaten already - the dispatcher took the id, and the
				// switch above took the sub - so what is left is the
				// store's body, and that is what is read. Asking for the
				// whole packet here instead would have the reader looking
				// at the purse's first two bytes and calling them a packet
				// id, which is how a store can arrive and be dropped.
				const std::size_t from = r.GetPosition();
				const uint8_t* body =
				  reinterpret_cast<const uint8_t*>(r.GetData().data()) + from;
				const std::size_t body_len = r.GetNumRemainingBytes();
				StoreState state;
				if (!ParseStoreBody(body, body_len, state)) {
					SPLog("Dropped a Store the store could not read");
					return;
				}
				client.ApplyStoreState(state);
				// Said on every word so a buy that never shows on the
				// hand can be told from a store that was never heard.
				SPLog("Store word heard: %d owned, %d Zedcreds",
				      static_cast<int>(state.ownedCount),
				      static_cast<int>(state.zedcreds));
			} break;
				case boss::kSubFull:
				case boss::kSubMove:
				case boss::kSubDamage:
					// the boss module's own three words (BossEntity.h): the
					// balls whole, the rolling light state, the shooter's
					// own number - parsed by the module itself, so this
					// dispatcher knows no word of the ball beyond the names
					// of its subs.
					boss::HandleSmokeSub(sub, r, client);
					break;
				case SmokeRegistry::kSubRocket: {
					// The RPG's launch: origin and direction, the flight
					// drawn by this client. The server keeps simulating the
					// round and says where it bursts, as it does a
					// grenade's.
					if (r.GetNumRemainingBytes() < 12 + 12) {
						SPLog("Dropped a Rocket of the wrong size");
						return;
					}
					const float x = r.ReadFloat(), y = r.ReadFloat(),
					            z = r.ReadFloat();
					const float dx = r.ReadFloat(), dy = r.ReadFloat(),
					            dz = r.ReadFloat();
					if (!std::isfinite(x) || !std::isfinite(y) ||
					    !std::isfinite(z) || !std::isfinite(dx) ||
					    !std::isfinite(dy) || !std::isfinite(dz)) {
						SPLog("Dropped a Rocket somewhere that is nowhere");
						return;
					}
					Vector3 dir = MakeVector3(dx, dy, dz);
					if (dir.GetSquaredLength() < 1.0e-8F) {
						SPLog("Dropped a Rocket aimed at nothing");
						return;
					}
					// the rocket's own switch: off, and the launch is
					// dropped rather than drawn
					if (!cg_rpgRocket) {
						SPLog("Dropped a Rocket: cg_rpgRocket is off");
						return;
					}
					Handle<IAudioChunk> woosh;
					if (!client.IsMuted())
						woosh = client.GetAudioDevice().RegisterSound(
							  "WeaponMods/GrenadeRPG/Sounds/Weapons/Rifle/woosh.opus");
					client.AddLocalEntity(stmp::make_unique<RocketEntity>(
					  client,
					  client.IsMuted() ? nullptr
					                    : &client.GetAudioDevice(),
					  std::move(woosh), MakeVector3(x, y, z),
					  dir.Normalize()));
				} break;
				default:
					SPLog("Ignoring an unknown Smoke sub packet %d", sub);
					break;
			}
		}
	} // namespace client
} // namespace spades
