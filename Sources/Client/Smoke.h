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

#pragma once

#include <cstdint>
#include <memory>
#include <unordered_map>

#include "IAudioChunk.h"
#include "ILocalEntity.h"
#include <Core/Math.h>
#include <Core/RefCountedObject.h>

namespace spades {
	namespace client {
		class Client;
		class IAudioDevice;
		class NetPacketReader;
		class IModel;
		class GameMap;
		class IRenderer;

		/**
		 * Client-side state of the *Smoke* protocol extension (extension id 0x3F,
		 * packet id 0x7F), docs/extensions/smoke.md: smoke the server puts in the
		 * world - a cloud, a rising column, or a heavy vapour that pools at
		 * the floor - in a colour, opacity and size, for a
		 * time. Only drawn; the server decides what it means for the game.
		 *
		 *     0  Smoke        S->C  id(1) style(1) x y z(4 each) radius(1) r g b
		 *                           opacity(1 each) duration(2) fade(1) flags(1)
		 *     1  Clear Smoke  S->C  id(1)   255: every smoke
		 *     2  Path         S->C  id(1) r g b(1 each) count(1) then the way
		 *                           as its turns: the first x y z as x(2) y(2)
		 *                           z(1), each later one a byte of delta apiece
		 *     3  Turrets      S->C  count(1) then each gun as 9 bytes:
		 *                           id(1) level(1) x(2) y(2) z(1) locked(1)
		 *                           yaw(1) pitch(1). The whole set of the
		 *                           server's sentry guns, replacing everything
		 *                           sent before: what this list does not name
		 *                           is not standing.
		 *     4  Turret Shot  S->C  id(1), at the very tick the shot lands
		 *     5  Core          S->C  x(2) y(2) z(1): the cell the core's
		 *                           column stands on and the plane of its
		 *                           top, moving the flag the client draws
		 *                           as the core, and the tent it draws for
		 *                           the base one plane beneath (a vanilla
		 *                           packet cannot say it without a
		 *                           capture or a drop nobody made)
		 *    10  Rocket        S->C  the launch: origin and direction,
		 *                           4 bytes apiece; the flight drawn by
		 *                           the client that hears it
		 */
		struct SmokeParams {
			// 0 spreads as a wide cloud, 1 rises as a thin column, 2 gathers
			// as a heavy vapour that hugs the floor and renews rather than
			// climbs - nothing rises out of it, so a trail of it lies along
			// the ground where the eye reads it as a path. 3 is a blast:
			// the whole burst painted once at a stroke, not poured. 4 is a
			// spray: drops of the colour itself, thrown up off the origin
			// to fall again, the splash of blood read in the shade the
			// server sends.
			enum Style : std::uint8_t {
				Cloud = 0, Column = 1, Ground = 2, Blast = 3, Spray = 4};
			static constexpr int kAnonymous = 255;

			int id = kAnonymous;
			int style = Cloud;
			Vector3 origin;
			float radius = 5.0F;   // blocks
			Vector4 color;         // RGB 0-1, A the opacity
			float duration = 10.0F; // s it keeps coming
			float fade = 5.0F;     // s it takes to go after
			bool sound = false;
		};

		/** A smoke: emits puffs for its duration, then lets them fade. */
		class SmokeEntity : public ILocalEntity {
		public:
			SmokeEntity(Client& client, IAudioDevice* audio, Handle<IAudioChunk> sound,
			            const SmokeParams& params, std::shared_ptr<bool> stop);

			bool Update(float dt) override;
			void Render3D() override {} // the puffs are entities of their own

		private:
			Client& client;
			IAudioDevice* audio;
			Handle<IAudioChunk> sound;
			SmokeParams params;
			std::shared_ptr<bool> stop; // set by Clear Smoke
			float age = 0.0F;
			float puffTimer = 0.0F;
			float soundTimer = 0.0F;

			void Puff(float untilGone);
		};

		// Visual rocket projectile, spawned when a player fires the
		// RPG (the grenade tool dressed as the rocket launcher), by the
		// Rocket sub packet of the Smoke extension, or by the local
		// "/rocket" chat command. Purely
		// cosmetic: the damage and the crater are computed by the
		// server, which simulates the same straight flight. Physics
		// mimics an RPG-7 round:
		//   - constant cruise speed, a light gravity drop
		//   - an air burst at MaxRange when nothing was hit
		// The launch-direction drift of the standalone client was
		// dropped: the server would have to roll the same random
		// numbers, and a straight flight reads the same in play.
		class RocketEntity : public ILocalEntity {
			Client &client;
			Handle<IModel> rocketModel;
			                               // WeaponMods/GrenadeRPG/Models/
			                               // Weapons/Rifle/Rocket.kv6

			Vector3 position;
			Vector3 direction; // normalized, constant
			float traveled = 0.f;  // distance traveled (world units)
			float smokeTimer = 0.f;
			float age = 0.f;

			// --- flight "woosh" loop ---------------------------
			// IAudioDevice::Play returns no handle and the device has
			// no stop API, so a loop=true sound could never be cut at
			// the explosion. Same pattern as the smoke grenade: a
			// SHORT sample re-triggered at its EXACT duration while
			// flying; when the rocket dies, Update simply stops
			// re-triggering.
			IAudioDevice *audioDevice;       // may be null when muted
			Handle<IAudioChunk> wooshChunk;  // charged by the caller:
			                                 // WeaponMods/GrenadeRPG/
			                                 // Sounds/Weapons/Rifle/
			                                 // woosh.opus
			Handle<IAudioChunk> explodeChunk; // Sounds/Weapons/Grenade/
			                                  // Explode1.opus
			float wooshTimer = 0.f;          // re-trigger countdown (s)

			Handle<GameMap> map; // for block collision

			// ---- Tunables (keep in sync with the server's
			// Sources/Training/Grenade.cpp, rocket_impact) ---------
			static constexpr float Speed = 60.f;            // world units/s
			// a light bow to the pull of the world over the flight
			static constexpr float Gravity = 0.138f;        // world units/s^2
			static constexpr float SmokeInterval = 0.012f;  // s between puffs
			static constexpr float SmokeLifeTime = 0.8f;   // s; trail = speed * this
			static constexpr float SmokeRadius = 0.5f;      // trail puff radius
			static constexpr float SmokeGrowth = 0.3f;       // puff growth per second
			static constexpr float ExplosionLifeTime = 8.1f; // 4.5x the grenade cloud
			// dynamic lights: the flying rocket glows like 2x a rifle
			// bullet flash, the detonation like 4x
			static constexpr float FlightLightRadius = 3.0f;
			static constexpr float ExplosionLightRadius = 6.0f;
			static constexpr float ExplosionLightTime = 0.5f; // s, decaying
			// Lingering dark-gray impact smoke: stays ~2.5 s at the
			// impact point, as wide as the impact zone, rising ~7
			// units total (LifeTime x RiseSpeed). z is INVERTED in
			// this engine: the rise speed is negative.
			static constexpr int DarkSmokeCount = 6;
			static constexpr float DarkSmokeLifeTime = 2.5f;    // s
			static constexpr float DarkSmokeRiseSpeed = 2.7f;   // u/s (negative = up)
			static constexpr float DarkSmokeRadius = 2.2f;      // initial radius
			// air burst at 300 blocks when nothing was hit
			static constexpr float MaxRange = 300.f;                // blocks
			// Woosh sample re-trigger period. woosh.opus lasts
			// ~0.2 s and is re-triggered every 0.2 s. It MUST keep a
			// fade-in AND a fade-out (however short), otherwise the
			// loop boundary is a click.
			static constexpr float WooshInterval = 0.2f;      // s

		public:
			RocketEntity(Client &client, IAudioDevice *audioDevice,
			              Handle<IAudioChunk> wooshChunk,
			              Vector3 muzzlePos, Vector3 dir);
			~RocketEntity();

			/** @return false when the entity should be removed. */
			bool Update(float dt) override;
			void Render3D() override;

			static void Preload(IRenderer *); // call once at client startup

		private:
			void SpawnExplosionAt(Vector3 pos); // visual burst (smoke + flash)
		};

		// Brief bright dynamic light left at the detonation point,
		// 4x a rifle bullet flash, decaying over ExplosionLightTime.
		// (Must be its own local entity: RocketEntity is removed the
		// moment it explodes, so it can no longer emit light or play
		// its detonation sound.)
		// Also plays the SINGLE detonation boom: the mono chunk
		// played through the spatial path is inaudible past a dozen
		// blocks, so it plays in 2D (PlayLocal) with a MANUAL distance
		// falloff, which keeps distant explosions audible while
		// still quieter than close ones.
		class RocketFlashEntity : public ILocalEntity {
			Client &client;
			IAudioDevice *audioDevice;        // may be null when muted
			Vector3 origin;
			float age = 0.f;

			// Blast volume. MANDATORY: the engine plays its own
			// explosions at volume 6 (GrenadeExplosion in
			// Client_Update.cpp: param.volume = 6.f for Explode1,
			// 4.f for bullet impacts). Spatial Play uses
			// AL_INVERSE_DISTANCE_CLAMPED with referenceDistance = 1,
			// i.e. gain = 1/distance: at a 30-unit impact, volume 1
			// is -30 dB and completely inaudible. Volume 6 gives the
			// boom the exact same falloff as a grenade explosion.
			static constexpr float BlastVolume = 6.f;

		public:
			RocketFlashEntity(Client &client, IAudioDevice *audioDevice,
			                  Handle<IAudioChunk> explodeChunk,
			                  Vector3 origin);
			bool Update(float dt) override;
			void Render3D() override;
		};


		/** The server's smokes, by id, so Clear Smoke can stop them. */
		class SmokeRegistry {
		public:
			static constexpr std::uint8_t kExtensionId = 0x3F;
			static constexpr std::uint8_t kPacketId = 64 + kExtensionId;
			static constexpr std::uint8_t kSubSmoke = 0;
			static constexpr std::uint8_t kSubClear = 1;
			/** Version 4 of the extension: the same negotiation, one
			 * more sub packet - a Rocket launch, drawn by this
			 * client; a v3 client ignores it on arrival. Version 3
			 * the sentry guns, version 2 the paths, version 1 the
			 * beds. */
			static constexpr std::uint8_t kVersion = 4;
			static constexpr std::uint8_t kSubPath = 2;
			static constexpr std::uint8_t kSubTurret = 3;
			static constexpr std::uint8_t kSubTurretShot = 4;
			/** The core's standing place, said again at once when it moves
			 * (the /core server command) and whole on the same five seconds
			 * the guns are - a client that finished loading mid game is
			 * owed the flag and the tent of its base whatever its
			 * StateData said. */
			static constexpr std::uint8_t kSubCore = 5;
			/** One player's Tower Defense store: the Zedcred purse, the wave and
			 * core standing, and which upgrades are already bought. Sent to
			 * each player on their own, since the purse differs. */
			static constexpr std::uint8_t kSubStore = 6;

			/** The RPG's launch, as one sub packet: origin and
			 * direction, the flight drawn by this client, the burst
			 * said by the server's own word, as a grenade's is. Ids
			 * 7, 8 and 9 stay with the boss module of the tower
			 * defense branch. */
			static constexpr std::uint8_t kSubRocket = 10;

			/** The stop flag for a new smoke; an id in use stops the old one. */
			std::shared_ptr<bool> Start(int id);
			/** Stops one smoke, or every one (255); their puffs fade. */
			void Clear(int id);

		private:
			std::unordered_map<int, std::shared_ptr<bool>> smokes;
		};

		/** A Smoke packet (after its id) applied to the client's world: a smoke
		 * started or cleared. A malformed one is dropped; an unknown sub packet,
		 * and an unknown style (drawn as a cloud), are how it grows. */
		void ApplySmokePacket(NetPacketReader& r, Client& client);
	} // namespace client
} // namespace spades
