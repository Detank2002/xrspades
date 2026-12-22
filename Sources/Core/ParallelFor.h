/*
 Copyright (c) 2026 Fran6nd, ZeroSpades developers.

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
#include <future>
#include <thread>
#include <vector>

namespace spades {
	/** Calls `work(begin, end)` for parts of 0 to `count` on every core, and
	 * returns when all are done. An exception from `work` goes to the caller. */
	template <class F> void ParallelFor(int count, F work) {
		const int parts =
		  std::max(1, std::min(count, static_cast<int>(std::thread::hardware_concurrency())));
		auto run = [&](int part) {
			work(static_cast<int>(static_cast<long long>(count) * part / parts),
			     static_cast<int>(static_cast<long long>(count) * (part + 1) / parts));
		};
		// Futures of std::async wait when destroyed, so `work` outlives its threads
		std::vector<std::future<void>> others;
		for (int part = 1; part < parts; part++)
			others.push_back(std::async(std::launch::async, run, part));
		run(0);
		for (auto& other : others)
			other.get();
	}
} // namespace spades
