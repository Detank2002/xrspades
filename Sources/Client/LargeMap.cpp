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

#include <zlib.h>

#include "GameMap.h"
#include "GameMapLoader.h"
#include "IRenderer.h"
#include "LargeMap.h"
#include "NetProtocol.h"
#include <Core/Debug.h>
#include <Core/Exception.h>

namespace spades {
	namespace client {
		namespace {
			/** The most a tile may inflate to */
			constexpr std::size_t kMaxTileBytes = 2 * 1024 * 1024;
		} // namespace

		bool SupportsLargeMaps(IRenderer& renderer) {
			return renderer.GetRendererInfo().backend == "Vulkan";
		}

		std::vector<char> CompressMapTile(const std::vector<char>& columns) {
			uLongf size = compressBound(static_cast<uLong>(columns.size()));
			std::vector<char> out(size);
			if (compress2(reinterpret_cast<Bytef*>(out.data()), &size,
			              reinterpret_cast<const Bytef*>(columns.data()),
			              static_cast<uLong>(columns.size()), Z_BEST_SPEED) != Z_OK)
				SPRaise("Failed to compress a map tile");
			out.resize(size);
			return out;
		}

		std::vector<std::uint8_t> DecompressMapTile(const char* data, std::size_t size) {
			std::vector<std::uint8_t> out(kMaxTileBytes);
			uLongf outSize = static_cast<uLongf>(out.size());
			uLong inSize = static_cast<uLong>(size);
			const int result = uncompress2(out.data(), &outSize,
			                               reinterpret_cast<const Bytef*>(data), &inSize);
			if (result != Z_OK)
				SPRaise("Invalid map tile (zlib error %d)", result);
			if (inSize != size)
				SPRaise("Invalid map tile: data past its end");
			out.resize(outSize);
			return out;
		}

		std::size_t LargeMapReceiver::HandlePacket(NetPacketReader& r, GameMapLoader* loader) {
			SPADES_MARK_FUNCTION();

			const int sub = r.ReadByte();
			switch (sub) {
				case LargeMapSubSize: {
					const int size = r.ReadShort();
					const std::uint32_t bytes = r.ReadInt();
					if (size == GameMap::DefaultWidth || !GameMap::IsValidSize(size))
						SPRaise("Unsupported large map size: %d", size);
					nextSize = size;
					SPLog("The next map is %dx%d (%lu bytes)", size, size, (unsigned long)bytes);
					return 0;
				}
				case LargeMapSubTile: {
					const int tileX = r.ReadByte();
					const int tileY = r.ReadByte();
					if (!loader || !loader->IsTiled())
						SPRaise("Unexpected map tile");
					// Past the packet type, sub packet and tile position
					constexpr std::size_t kHeader = 4;
					const std::vector<char> data = r.GetData();
					loader->AddTile(tileX, tileY, data.data() + kHeader, data.size() - kHeader);
					return data.size() - kHeader;
				}
				default: SPLog("Ignoring Large Maps sub packet %d", sub); return 0;
			}
		}

		std::unique_ptr<GameMapLoader> LargeMapReceiver::StartMap() {
			const int size = nextSize;
			nextSize = 0;
			return std::unique_ptr<GameMapLoader>(size ? new GameMapLoader(size)
			                                           : new GameMapLoader());
		}
	} // namespace client
} // namespace spades
