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

#include "ILocalEntity.h"
#include "IModel.h"
#include <Core/Math.h>
#include <Core/RefCountedObject.h>

#include <vector>

namespace spades {

	namespace client {

		class Client;
		class GameMap;
		class IRenderer;

		/** The ball's death, drawn in two explosions a second apart:
		 *  the first the burst alone - fountain, sound, fat chunks
		 *  of the mass - and the second every piece it carried
		 *  flying the way it pointed out, so the death reads as the
		 *  ball coming apart on a second stroke, not as one explosion
		 *  at its centre. The body burst's own physics (tumble,
		 *  gravity, bounces, blood where the pieces land), applied
		 *  to the boss; a single entity handles all the pieces of one
		 *  death. */
		class BossBurstEntity : public ILocalEntity {
			Client* client;
			IRenderer& renderer;

			struct Piece {
				Matrix4 matrix;  // current position and tumbling orientation
				Vector3 velocity;
				Vector3 angVel;  // tumble speed, radians per second
				float scale;
				float life;      // seconds left before this piece disappears
				Handle<IModel> model;
				bool splatDone;  // blood already drawn on the first impact
			};
			std::vector<Piece> pieces;

			// the chunks of the mass, the skull burst's own worn
			// broader; missing files are skipped so the effect
			// degrades gracefully without assets
			std::vector<Handle<IModel>> chunkModels;

			// burst centre, used for fog and sound distance culling
			Vector3 origin;
			// How many pieces this burst counts against the cap on
			// every burst's pieces at once (kMaxLivePieces), until it
			// goes.
			int counted = 0;
			// the death's own clock: the second explosion rides on it
			float age = 0.0F;
			// the death's second explosion: played or not yet - the
			// whole explosion plays again once, a second after the
			// first, so the death reads as a longer event, two waves
			// not one
			bool echoDone = false;

		public:
			/** One piece as it hung on the ball: its model, the
			 *  matrix it was drawn with on the ball, the scale it
			 *  was drawn at, and the outward way it flies. */
			struct PieceSpec {
				Handle<IModel> model;
				Matrix4 matrix;
				float scale = 0.1F;
				Vector3 outward;
			};
			BossBurstEntity(Client& client, Vector3 origin,
			                std::vector<PieceSpec> specs);
			~BossBurstEntity() override;

			bool Update(float dt) override;
			void Render3D() override;

		private:
			/** The parts as they hung on the ball, held back from the
			 *  first explosion: the limbs fly only at the second
			 *  explosion, from the seats they were last drawn in. */
			std::vector<PieceSpec> pending;
			/** The explosion itself, sent whole: the blood fountain at
			 *  the centre and the burst sound - the part of the death
			 *  that is played rather than thrown. */
			void Detonate();
			/** The ball's own parts, each flying the way it pointed
			 *  out; returns how many it threw, under the cap. */
			int ThrowPieces();
			/** A volley of the mass's chunks out of the centre, under
			 *  the cap; returns how many it threw. */
			int ThrowChunks();
			/** Blood splat where a piece lands: flying particles plus
			 *  persistent marks on the blocks (Client::Bleed is
			 *  private, so the same particle look is reproduced
			 *  here, as the body burst's does). */
			void BloodSplat(GameMap& map, Vector3 pos, Vector3 vel);
		};
	} // namespace client
} // namespace spades
