/*
 Copyright (c) 2026 the XRSpades contributors

 This file is part of XRSpades, a fork of OpenSpades.

 OpenSpades is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.

 OpenSpades is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with OpenSpades.  If not, see <http://www.gnu.org/licenses/>.

 */

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include <Core/Math.h>

namespace spades {
	namespace client {
		/** Where Tower Defense's way-in markers go. Everything is counted from the
		 * core's end: that one stays, while the other walks with the pack's leader. */
		namespace trailpath {
			/** Places kept per block of the way */
			constexpr int kPerBlock = 2;
			/** Half a marker's breadth, a little over, in blocks */
			constexpr float kHalf = 0.24F;

			/** The top of the ground nearest to the height z in the column: a solid block
			 * with none on it, up to three off; -1 if there is none. */
			template <class Solid> int Floor(const Solid& solid, int x, int y, int z) {
				for (int k : {0, -1, 1, -2, 2, -3, 3})
					if (z + k >= 0 && solid(x, y, z + k) && !solid(x, y, z + k - 1))
						return z + k;
				return -1;
			}

			/** The smallest of each value's neighbours, then their mean: smooth, and never
			 * above the value itself (reach at most under). */
			inline std::vector<float> SmoothUnder(const std::vector<float>& v, int under,
			                                      int reach) {
				const int n = static_cast<int>(v.size());
				std::vector<float> low(v.size()), out(v.size());
				for (int i = 0; i < n; i++) {
					low[i] = v[i];
					for (int j = std::max(0, i - under); j <= std::min(n - 1, i + under); j++)
						low[i] = std::min(low[i], v[j]);
				}
				for (int i = 0; i < n; i++) {
					float sum = 0.0F;
					for (int j = i - reach; j <= i + reach; j++)
						sum += low[std::max(0, std::min(n - 1, j))];
					out[i] = sum / static_cast<float>(2 * reach + 1);
				}
				return out;
			}

			/** The way's places, kPerBlock a block, from the core's end out.
			 * @param points the blocks it turns at, the core's end last
			 * @param lateral how far to its side it is drawn, so ways that share a road
			 *        lie side by side; less where a wall or a ledge is in the way */
			template <class Solid>
			std::vector<Vector3> Build(const std::vector<Vector3>& points, float lateral,
			                           const Solid& solid) {
				struct Sample {
					Vector3 at;      // the middle of the way
					float dx, dy;    // along it, away from the core
					float sx, sy;    // to its side
				};
				std::vector<Sample> s;
				if (points.empty())
					return {};
				const float step = 1.0F / static_cast<float>(kPerBlock);
				float toNext = 0.0F;
				for (size_t p = points.size() - 1; p > 0; p--) {
					const Vector3 a = points[p], b = points[p - 1];
					const float flat = std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
					if (flat < 1.0E-4F)
						continue; // straight up or down
					const float dx = (b.x - a.x) / flat, dy = (b.y - a.y) / flat;
					for (; toNext < flat; toNext += step)
						s.push_back({a + (b - a) * (toNext / flat) + MakeVector3(0.5F, 0.5F, 0.0F),
						             dx, dy, -dy, dx});
					toNext -= flat;
				}
				if (s.empty())
					s.push_back({points.back() + MakeVector3(0.5F, 0.5F, 0.0F), 1.0F, 0.0F, 0.0F, 0.0F});

				const int n = static_cast<int>(s.size());
				auto cell = [](float v) { return static_cast<int>(std::floor(v)); };
				std::vector<Vector3> side(s.size());
				std::vector<float> share(s.size()), up(s.size());
				std::vector<int> ground(s.size());
				for (int i = 0; i < n; i++) {
					// The side turns over a couple of blocks, not at once
					Vector3 sum = MakeVector3(0.0F, 0.0F, 0.0F);
					for (int j = i - 2 * kPerBlock; j <= i + 2 * kPerBlock; j++) {
						const Sample& q = s[std::max(0, std::min(n - 1, j))];
						sum += MakeVector3(q.sx, q.sy, 0.0F);
					}
					side[i] = sum * (lateral / static_cast<float>(4 * kPerBlock + 1));

					const Vector3& c = s[i].at;
					const int level = static_cast<int>(c.z + 0.5F);
					const int found = Floor(solid, cell(c.x), cell(c.y), level);
					ground[i] = found < 0 ? level : found;
					// As far to the side as its whole breadth has the same ground
					const float len = side[i].GetLength();
					for (float k : {1.0F, 0.5F, 0.0F}) {
						share[i] = k;
						if (k <= 0.0F || len < 1.0E-3F)
							break;
						const Vector3 edge = c + side[i] * (k + kHalf / len);
						if (Floor(solid, cell(edge.x), cell(edge.y), ground[i]) == ground[i])
							break;
					}
				}
				share = SmoothUnder(share, kPerBlock, kPerBlock);

				std::vector<Vector3> out(s.size());
				for (int i = 0; i < n; i++) {
					out[i] = s[i].at + side[i] * share[i];
					// Over the highest ground under it: on a step, the upper one
					// (the way's own ground to either side, however high the ledge)
					int top = std::min(ground[i], std::min(ground[std::max(0, i - 1)],
					                                       ground[std::min(n - 1, i + 1)]));
					for (float u : {-kHalf, kHalf})
						for (float v : {-kHalf, kHalf}) {
							const int z = Floor(solid, cell(out[i].x + s[i].dx * u - s[i].dy * v),
							                    cell(out[i].y + s[i].dy * u + s[i].dx * v), ground[i]);
							if (z >= 0)
								top = std::min(top, z);
						}
					up[i] = static_cast<float>(top);
				}
				up = SmoothUnder(up, 2, 1);
				for (int i = 0; i < n; i++)
					out[i].z = up[i] - 0.35F;
				return out;
			}

			struct Dot {
				Vector3 position;
				float scale;
			};

			/** The markers on a way now. Each keeps its number for as long as it walks, so
			 * neither the viewer's step nor the leader's moves the others: farther off,
			 * every other one shrinks away instead of the gaps growing.
			 * @param walked how many gaps the markers have walked towards the core */
			inline void Place(const std::vector<Vector3>& path, float spacing, double walked,
			                  const Vector3& viewer, float fogDistance, size_t most,
			                  std::vector<Dot>& out) {
				out.clear();
				if (path.empty())
					return;
				const float length =
				  static_cast<float>(path.size() - 1) / static_cast<float>(kPerBlock);
				auto add = [&](const Vector3& at, float scale, bool thin) {
					const float dist = (at - viewer).GetLength();
					if (thin)
						scale *= std::max(0.0F, std::min((fogDistance * 0.5625F - dist) /
						                                   (fogDistance * 0.125F), 1.0F));
					if (dist < fogDistance && scale > 0.05F && out.size() < most)
						out.push_back({at, scale});
				};
				// Both ends always stand
				add(path.front(), 1.0F, false);
				if (path.size() > 1)
					add(path.back(), 1.0F, false);
				for (std::int64_t n = static_cast<std::int64_t>(std::ceil(walked));; n++) {
					const float along = static_cast<float>((static_cast<double>(n) - walked) * spacing);
					if (!(along < length))
						break;
					const float at = along * static_cast<float>(kPerBlock);
					const size_t i = std::min(static_cast<size_t>(at), path.size() - 2);
					const Vector3 pos = path[i] + (path[i + 1] - path[i]) * (at - static_cast<float>(i));
					// Out of the one end and into the other, not there at once
					add(pos, std::max(0.0F, std::min(std::min(along, length - along), 1.0F)),
					    (n & 1) != 0);
				}
			}
		} // namespace trailpath
	} // namespace client
} // namespace spades
