/*
 This file is part of OpenSpades.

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
#include <cstddef>
#include <cstdint>
#include <vector>

namespace spades {
	namespace client {
		/**
		 * The block colours of a large map: only those that were set. A colour for
		 * every block of a 2048x2048 map would be 1 GB, nearly all of it for blocks
		 * nobody can see.
		 *
		 * A column is the set of its coloured blocks (a bit each) and their colours
		 * from the top down, kept with those of the 64x64 columns around it.
		 */
		class SparseMapColors {
		public:
			static constexpr int TileBits = 6;
			static constexpr int TileSize = 1 << TileBits;

			SparseMapColors() = default;
			SparseMapColors(int width, int height)
			    : height(height),
			      tileRows(height >> TileBits),
			      columns((std::size_t)width * height),
			      tiles((std::size_t)(width >> TileBits) * (height >> TileBits)) {}

			/** The colour of a block, or null if it was never set. */
			const std::uint32_t* Find(int x, int y, int z) const {
				const Column& c = columns[ColumnIndex(x, y)];
				const std::uint64_t bit = 1ULL << z;
				if (!(c.mask & bit))
					return nullptr;
				return &tiles[TileIndex(x, y)].pool[c.offset + CountBits(c.mask & (bit - 1))];
			}

			void Set(int x, int y, int z, std::uint32_t color) {
				Column& c = columns[ColumnIndex(x, y)];
				Tile& tile = tiles[TileIndex(x, y)];
				const std::uint64_t bit = 1ULL << z;
				const int rank = CountBits(c.mask & (bit - 1));
				if (c.mask & bit) {
					tile.pool[c.offset + rank] = color;
					return;
				}

				const int count = CountBits(c.mask);
				if (count == c.capacity) {
					// No room: move the column to the end, with some to spare
					const std::size_t offset = tile.pool.size();
					const int capacity = std::min(count + 4, 64);
					tile.pool.resize(offset + capacity);
					std::copy_n(tile.pool.begin() + c.offset, count, tile.pool.begin() + offset);
					tile.wasted += c.capacity;
					c.offset = (std::uint32_t)offset;
					c.capacity = (std::uint8_t)capacity;
				}
				std::uint32_t* colors = tile.pool.data() + c.offset;
				std::copy_backward(colors + rank, colors + count, colors + count + 1);
				colors[rank] = color;
				c.mask |= bit;

				if (tile.wasted > 4096 && tile.wasted > tile.pool.size() / 2)
					Compact(x, y);
			}

			/** Gives a column that has no colours yet those of the blocks in `mask`,
			 * taken from `colors` (one for each of the 64 blocks). */
			void SetColumn(int x, int y, std::uint64_t mask, const std::uint32_t* colors) {
				Column& c = columns[ColumnIndex(x, y)];
				Tile& tile = tiles[TileIndex(x, y)];
				tile.wasted += c.capacity;
				c.mask = mask;
				c.offset = (std::uint32_t)tile.pool.size();
				c.capacity = (std::uint8_t)CountBits(mask);
				for (int z = 0; z < 64; z++)
					if ((mask >> z) & 1)
						tile.pool.push_back(colors[z]);
			}

			/** Gives back the memory a tile's vector grew past its needs. */
			void ShrinkTile(int tileX, int tileY) {
				tiles[(std::size_t)tileX * tileRows + tileY].pool.shrink_to_fit();
			}

			std::size_t GetMemoryUsage() const {
				std::size_t bytes = columns.capacity() * sizeof(Column) + tiles.size() * sizeof(Tile);
				for (const Tile& t : tiles)
					bytes += t.pool.capacity() * sizeof(std::uint32_t);
				return bytes;
			}

		private:
			struct Column {
				std::uint64_t mask = 0;
				std::uint32_t offset = 0;
				std::uint8_t capacity = 0;
			};
			struct Tile {
				std::vector<std::uint32_t> pool;
				std::size_t wasted = 0; // left behind by columns that moved
			};

			int height = 0, tileRows = 0;
			std::vector<Column> columns;
			std::vector<Tile> tiles;

			std::size_t ColumnIndex(int x, int y) const { return (std::size_t)x * height + y; }
			std::size_t TileIndex(int x, int y) const {
				return (std::size_t)(x >> TileBits) * tileRows + (y >> TileBits);
			}

			static int CountBits(std::uint64_t v) {
				v -= (v >> 1) & 0x5555555555555555ULL;
				v = (v & 0x3333333333333333ULL) + ((v >> 2) & 0x3333333333333333ULL);
				v = (v + (v >> 4)) & 0x0F0F0F0F0F0F0F0FULL;
				return (int)((v * 0x0101010101010101ULL) >> 56);
			}

			void Compact(int x, int y) {
				Tile& tile = tiles[TileIndex(x, y)];
				std::vector<std::uint32_t> pool;
				pool.reserve(tile.pool.size() - tile.wasted);
				const int x0 = x & ~(TileSize - 1), y0 = y & ~(TileSize - 1);
				for (int cx = x0; cx < x0 + TileSize; cx++)
					for (int cy = y0; cy < y0 + TileSize; cy++) {
						Column& c = columns[ColumnIndex(cx, cy)];
						const auto from = tile.pool.begin() + c.offset;
						const int count = CountBits(c.mask);
						c.offset = (std::uint32_t)pool.size();
						c.capacity = (std::uint8_t)count;
						pool.insert(pool.end(), from, from + count);
					}
				tile.pool.swap(pool);
				tile.wasted = 0;
			}
		};
	} // namespace client
} // namespace spades
