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

		/** The ball's own death: the whole of it blown apart at once,
		 *  every piece it hung on flying the way it pointed out - so
		 *  the burst reads as the ball coming apart, not as an
		 *  explosion at its centre - and fat chunks of the mass
		 *  between them. The body burst's own physics (tumble,
		 *  gravity, bounces, blood where the pieces land), worn by
		 *  the boss; a single entity handles all the pieces of one
		 *  burst. */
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
			// the death's second word: said or not yet - the whole
			// explosion plays again once, a second after the first,
			// so the fall reads as a longer thing, two waves not one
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
			/** The explosion itself, said whole: the blood fountain
			 *  at the heart and the burst sound - the part of the
			 *  death that is said rather than thrown. */
			void Detonate();
			/** A volley of the mass's chunks out of the centre,
			 *  under the cap; returns how many it threw. */
			int ThrowChunks();
			/** Blood splat where a piece lands: flying particles plus
			 *  persistent marks on the blocks (Client::Bleed is
			 *  private, so the same particle look is reproduced
			 *  here, as the body burst's does). */
			void BloodSplat(GameMap& map, Vector3 pos, Vector3 vel);
		};
	} // namespace client
} // namespace spades
