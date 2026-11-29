#pragma once

// Optional timing of the client's main thread while a Tower Defense or aim
// course runs on the game's own server thread (cg_tdTiming 1): waits on the
// course's locks, the network read of a frame, the whole frame. Off, each
// scope costs one branch. One line in the log every 10 s, per piece:
// count, average and worst, in milliseconds. Main thread only.

#include <chrono>
#include <cstdio>

#include "Debug.h"

namespace spades {
	namespace tdtiming {
		enum Slot { kNet, kLock, kFrame, kSlots };

		struct State {
			bool on = false;
			long n[kSlots] = {};
			double total[kSlots] = {}, mx[kSlots] = {};
			std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
		};
		inline State& GetState() {
			static State s;
			return s;
		}
		inline void SetEnabled(bool on) { GetState().on = on; }

		class Scope {
			int slot;
			std::chrono::steady_clock::time_point t0;
			bool active;

		public:
			explicit Scope(int s) : slot(s), active(GetState().on) {
				if (active)
					t0 = std::chrono::steady_clock::now();
			}
			~Scope() {
				if (!active)
					return;
				State& st = GetState();
				double ms = std::chrono::duration<double, std::milli>(
				                std::chrono::steady_clock::now() - t0)
				                .count();
				++st.n[slot];
				st.total[slot] += ms;
				if (ms > st.mx[slot])
					st.mx[slot] = ms;
			}
		};

		/** Call once a frame: logs and resets every 10 s. */
		inline void Report() {
			State& st = GetState();
			if (!st.on)
				return;
			auto now = std::chrono::steady_clock::now();
			if (std::chrono::duration<double>(now - st.last).count() < 10.0)
				return;
			st.last = now;
			auto avg = [&](int i) { return st.n[i] ? st.total[i] / st.n[i] : 0.0; };
			SPLog("[TdTiming] client avg/max ms: frame %.2f/%.2f (n=%ld) net %.3f/%.3f "
			      "lockwait %.3f/%.3f (n=%ld)",
			      avg(kFrame), st.mx[kFrame], st.n[kFrame], avg(kNet), st.mx[kNet],
			      avg(kLock), st.mx[kLock], st.n[kLock]);
			for (int i = 0; i < kSlots; i++) {
				st.n[i] = 0;
				st.total[i] = 0;
				st.mx[i] = 0;
			}
		}
	} // namespace tdtiming
} // namespace spades
