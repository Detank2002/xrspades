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

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace spades {
	namespace client {
		class GameMapLoader;
		class IRenderer;
		class NetPacketReader;

		/** Whether `renderer` can draw maps larger than 512x512. */
		bool SupportsLargeMaps(IRenderer& renderer);

		/**
		 * What the Large Maps extension (docs/extensions/large-maps.md) said of the
		 * map to come: the size of the next Map Start's map.
		 */
		class LargeMapReceiver {
			int nextSize = 0; // 0: no Map Size since the last Map Start

		public:
			/**
			 * Handles a Large Maps packet whose type byte has been consumed.
			 *
			 * @param loader the map being received, if any
			 * @return the bytes of map data it brought
			 */
			std::size_t HandlePacket(NetPacketReader&, GameMapLoader* loader);

			/** Makes the loader for a Map Start's map. */
			std::unique_ptr<GameMapLoader> StartMap();
		};

		/** The most a tile's columns may take, compressed or not */
		constexpr std::size_t kMaxMapTileBytes = 2 * 1024 * 1024;
		/** The most of a tile a packet carries: a recording's packets, and some
		 * servers', are at most 65535 bytes. */
		constexpr std::size_t kMaxMapTilePartBytes = 60000;

		/** The zlib stream of one tile's columns, as Map Tile carries it. */
		std::vector<char> CompressMapTile(const std::vector<char>& columns);
		/** The Map Tile packets that carry a compressed tile. */
		std::vector<std::vector<char>> MakeMapTilePackets(int tileX, int tileY,
		                                                  const std::vector<char>& data);
		/** Raises an exception if `data` is not one whole zlib stream, or holds more
		 * than a tile may. */
		std::vector<std::uint8_t> DecompressMapTile(const char* data, std::size_t size);
	} // namespace client
} // namespace spades
