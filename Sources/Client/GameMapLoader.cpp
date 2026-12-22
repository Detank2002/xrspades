/*
 Copyright (c) 2019 yvt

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

#include <exception>

#include "GameMap.h"
#include "GameMapLoader.h"
#include <Core/Debug.h>
#include <Core/DeflateStream.h>
#include <Core/Exception.h>
#include <Core/IRunnable.h>
#include <Core/PipeStream.h>
#include <Core/Thread.h>

#include <condition_variable>
#include <deque>
#include <mutex>

#include "GameMapWrapper.h"
#include "LargeMap.h"

namespace spades {
	namespace client {

		struct GameMapLoader::Result {
			// The following fields are mutually exclusive.
			std::exception_ptr exceptionThrown;
			Handle<GameMap> gameMap;
			std::unique_ptr<GameMapWrapper> mapWrapper;

			void SetGameMap(Handle<GameMap> map) {
				mapWrapper = stmp::make_unique<GameMapWrapper>(*map);
				mapWrapper->Rebuild();
				gameMap = std::move(map);
			}
		};

		struct GameMapLoader::Decoder : public IRunnable {
			GameMapLoader& parent;
			std::unique_ptr<IStream> rawDataReader;

			Decoder(GameMapLoader& parent, std::unique_ptr<IStream> rawDataReader)
			    : parent{parent}, rawDataReader{std::move(rawDataReader)} {}

			void Run() override {
				SPADES_MARK_FUNCTION();

				auto result = stmp::make_unique<Result>();

				try {
					DeflateStream inflate(rawDataReader.get(), CompressModeDecompress, false);

					GameMap* gameMapPtr =
					  GameMap::Load(&inflate, [this](int x) { HandleProgress(x); });

					result->SetGameMap(Handle<GameMap>{gameMapPtr, false});
				} catch (...) {
					// Capture the current exception
					result->exceptionThrown = std::current_exception();
				}

				// Send back the result
				parent.resultCell.store(std::move(result));
			}

			void HandleProgress(int numColumnsLoaded) {
				parent.progressCell.store(numColumnsLoaded);
			}
		};

		/** Decodes tiles as they come, until there are no more. */
		struct GameMapLoader::TileDecoder : public IRunnable {
			struct Tile {
				int x, y;
				std::vector<char> data;
			};

			GameMapLoader& parent;
			const int size;

			std::mutex mutex;
			std::condition_variable changed;
			std::deque<Tile> queue;
			bool ended = false;

			TileDecoder(GameMapLoader& parent, int size) : parent{parent}, size{size} {}

			void Add(Tile tile) {
				{
					std::lock_guard<std::mutex> lock{mutex};
					queue.push_back(std::move(tile));
				}
				changed.notify_one();
			}

			void End() {
				{
					std::lock_guard<std::mutex> lock{mutex};
					ended = true;
				}
				changed.notify_one();
			}

			void Run() override {
				SPADES_MARK_FUNCTION();

				auto result = stmp::make_unique<Result>();

				try {
					Handle<GameMap> map{new GameMap(size), false};
					std::uint32_t numLoaded = 0;
					for (;;) {
						Tile tile;
						{
							std::unique_lock<std::mutex> lock{mutex};
							changed.wait(lock, [&] { return ended || !queue.empty(); });
							if (queue.empty())
								break;
							tile = std::move(queue.front());
							queue.pop_front();
						}
						const auto columns = DecompressMapTile(tile.data.data(), tile.data.size());
						map->LoadTile(tile.x, tile.y, columns.data(), columns.size());
						parent.progressCell.store(++numLoaded);
					}
					if (numLoaded != parent.numTiles)
						SPRaise("The map is missing %d of its %d tiles",
						        (int)(parent.numTiles - numLoaded), (int)parent.numTiles);
					SPLog("Loaded a map of %dx%d, %d MB in memory", size, size,
					      (int)(map->GetMemoryUsage() >> 20));
					result->SetGameMap(std::move(map));
				} catch (...) {
					result->exceptionThrown = std::current_exception();
				}

				parent.resultCell.store(std::move(result));
			}
		};

		GameMapLoader::GameMapLoader(int size)
		    : numTiles{static_cast<std::uint32_t>((size / GameMap::TileSize) *
		                                          (size / GameMap::TileSize))},
		      tilesPerSide{static_cast<std::uint32_t>(size / GameMap::TileSize)},
		      tilesAdded(numTiles),
		      progressCell{0} {
			SPADES_MARK_FUNCTION();

			auto decoder = stmp::make_unique<TileDecoder>(*this, size);
			tileDecoder = decoder.get();
			decodingThreadRunnable = std::move(decoder);

			decodingThread = stmp::make_unique<Thread>(&*decodingThreadRunnable);
			decodingThread->Start();
		}

		void GameMapLoader::AddTile(int tileX, int tileY, bool last, const char* bytes,
		                            std::size_t numBytes) {
			SPADES_MARK_FUNCTION();

			if (!tileDecoder)
				SPRaise("Unexpected map tile");
			const int side = static_cast<int>(tilesPerSide);
			if (tileX < 0 || tileY < 0 || tileX >= side || tileY >= side)
				SPRaise("Map tile (%d, %d) is outside the map", tileX, tileY);
			const std::size_t index = static_cast<std::size_t>(tileY) * side + tileX;
			if (tilesAdded[index])
				SPRaise("Map tile (%d, %d) was sent twice", tileX, tileY);

			std::vector<char> data;
			const auto partial = partialTiles.find(index);
			if (partial != partialTiles.end()) {
				data = std::move(partial->second);
				partialTiles.erase(partial);
			}
			if (data.size() + numBytes > kMaxMapTileBytes)
				SPRaise("Map tile (%d, %d) is too large", tileX, tileY);
			data.insert(data.end(), bytes, bytes + numBytes);
			if (!last) {
				partialTiles[index] = std::move(data);
				return;
			}
			tilesAdded[index] = true;
			tileDecoder->Add({tileX, tileY, std::move(data)});
		}

		GameMapLoader::GameMapLoader() : progressCell{0} {
			SPADES_MARK_FUNCTION();

			auto pipe = CreatePipeStream();

			rawDataWriter = std::move(std::get<0>(pipe));
			auto rawDataReader = std::move(std::get<1>(pipe));

			decodingThreadRunnable = stmp::make_unique<Decoder>(*this, std::move(rawDataReader));

			decodingThread = stmp::make_unique<Thread>(&*decodingThreadRunnable);
			decodingThread->Start();
		}

		GameMapLoader::~GameMapLoader() {
			SPADES_MARK_FUNCTION();

			// Hang up the writer. This causes the decoder thread to exit gracefully.
			rawDataWriter.reset();
			if (tileDecoder)
				tileDecoder->End();

			decodingThread->Join();
			decodingThread.reset();
		}

		void GameMapLoader::AddRawChunk(const char* bytes, std::size_t numBytes) {
			SPADES_MARK_FUNCTION();

			if (!rawDataWriter)
				SPRaise("The raw data channel is already closed.");
			rawDataWriter->Write(bytes, numBytes);
		}

		void GameMapLoader::MarkEOF() {
			SPADES_MARK_FUNCTION();

			if (tileDecoder) {
				tileDecoder->End();
				return;
			}
			if (!rawDataWriter)
				SPRaise("The raw data channel is already closed.");
			rawDataWriter.reset();
		}

		bool GameMapLoader::IsComplete() const { return resultCell.operator bool(); }

		void GameMapLoader::WaitComplete() {
			SPADES_MARK_FUNCTION();

			decodingThread->Join();

			SPAssert(IsComplete());
		}

		float GameMapLoader::GetProgress() {
			return static_cast<float>(progressCell.load(std::memory_order_relaxed)) /
			       static_cast<float>(numTiles ? numTiles : 512 * 512);
		}

		Handle<GameMap> GameMapLoader::TakeGameMap() {
			SPADES_MARK_FUNCTION();

			SPAssert(IsComplete());

			std::unique_ptr<Result> result = resultCell.take();
			SPAssert(result);

			if (result->gameMap) {
				mapWrapper = std::move(result->mapWrapper);
				return std::move(result->gameMap);
			} else {
				std::rethrow_exception(result->exceptionThrown);
			}
		}

		std::unique_ptr<GameMapWrapper> GameMapLoader::TakeMapWrapper() {
			SPAssert(mapWrapper);
			return std::move(mapWrapper);
		}

	} // namespace client
} // namespace spades