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

#include <algorithm>
#include <cstddef>
#include <vector>

#include "IRenderer.h"
#include <Core/Math.h>

namespace spades {
	namespace client {
		/**
		 * The glow lights of tower defense effects (sentry muzzle flashes,
		 * rockets) gathered over a frame, so that only the nearest few reach
		 * the renderer: a crowd of turrets and rockets would otherwise hand a
		 * headset one more light pass apiece.
		 */
		class TdLightBudget {
			std::vector<DynamicLightParam> lights;

		public:
			void Add(const DynamicLightParam& light) { lights.push_back(light); }

			/** Hands the `maxLights` lights nearest to `viewOrigin` on (all of
			 * them when `maxLights` is 0 or less) and starts the next frame. */
			void Submit(IRenderer& renderer, const Vector3& viewOrigin, int maxLights) {
				if (maxLights > 0 && lights.size() > static_cast<size_t>(maxLights)) {
					std::partial_sort(
					  lights.begin(), lights.begin() + maxLights, lights.end(),
					  [&](const DynamicLightParam& a, const DynamicLightParam& b) {
						  return (a.origin - viewOrigin).GetSquaredLength() <
						         (b.origin - viewOrigin).GetSquaredLength();
					  });
					lights.resize(static_cast<size_t>(maxLights));
				}
				for (const auto& l : lights)
					renderer.AddLight(l);
				lights.clear();
			}
		};
	} // namespace client
} // namespace spades
