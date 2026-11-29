#pragma once

// Optional timing of the client's main thread while a Tower Defense or aim
// course runs on the game's own server thread (cg_tdTiming 1): waits on the
// course's locks, the network read of a frame, the whole frame, and the
// stages of building and drawing a scene (the player loop and its skin
// scripts, corpses, local entities, the renderer's model queue, recording the
// eyes, the shadow pass, the fence waits, the 2D pass, the flip). Off, each
// scope costs one branch. One line in the log every 10 s, per piece:
// count, average and worst, in milliseconds. A stage after kFrame is summed
// over the frame (a scope hit many times a frame adds up) and each frame is
// one sample; stages nest, so a stage's time includes its inner ones.
// Main thread only.

#include <chrono>
#include <cstdio>
#include <ctime>

#include "Debug.h"

namespace spades {
	namespace tdtiming {
		enum Slot {
			kNet, kLock, kFrame,
			// summed per frame from here on
			kScene, kPlayers, kPlayerSkin, kCorpses, kLocalEnts, kEndScene, kRegModel,
			kAddModel, kVrEyes, kFenceWait, kRecord, kShadow, kDraw2D, kFlip, kXrWait, kLate, kQueue,
			kLoopWall, kLoopCpu, kGpu, kResPct,
			kSlots
		};
		static const int kFirstPerFrame = kScene;
		static const char* const kNames[kSlots] = {
			"net", "lock", "frame", "scene", "players", "skin", "corpses", "ents",
			"endscene", "regmodel", "addmodel", "vreyes", "fencewait", "record",
			"shadow", "draw2d", "flip", "xrwait", "late", "queue", "loopwall", "loopcpu", "gpu", "respct"};

		struct State {
			bool on = false;
			long n[kSlots] = {};
			double total[kSlots] = {}, mx[kSlots] = {};
			double acc[kSlots] = {};
			std::chrono::steady_clock::time_point lastLoop;
			double lastCpu = 0;
			bool lastLoopValid = false;
			long calls[kSlots] = {};
			double lastMs[kSlots] = {};
			long slow = 0, slowLogged = 0;
			long players = 0, playersMax = 0, playerFrames = 0, curPlayers = 0;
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
				if (slot >= kFirstPerFrame) {
					st.acc[slot] += ms;
					++st.calls[slot];
					return;
				}
				st.lastMs[slot] = ms;
				++st.n[slot];
				st.total[slot] += ms;
				if (ms > st.mx[slot])
					st.mx[slot] = ms;
			}
		};

		/** A value in milliseconds (or whatever the slot holds) measured elsewhere. */
		inline void Sample(int slot, double value) {
			State& st = GetState();
			if (st.on)
				st.acc[slot] = value;
		}

		/** Call once at the start of a frame: the stages summed over the last one
		    become one sample each. */
		inline void NotePlayers(long n) { GetState().curPlayers = n; }

		inline void FrameBegin() {
			State& st = GetState();
			if (!st.on)
				return;
			const long playerCount = st.curPlayers;
			// The loop's turn since the last frame began, in wall time and in the
			// thread's own CPU time: the two apart means the thread waited or was
			// pre-empted.
			{
				auto now = std::chrono::steady_clock::now();
				double cpu = 0;
#if defined(CLOCK_THREAD_CPUTIME_ID)
				timespec ts;
				if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0)
					cpu = ts.tv_sec * 1e3 + ts.tv_nsec * 1e-6;
#endif
				if (st.lastLoopValid) {
					st.acc[kLoopWall] = std::chrono::duration<double, std::milli>(now - st.lastLoop).count();
					st.acc[kLoopCpu] = cpu - st.lastCpu;
				}
				st.lastLoop = now;
				st.lastCpu = cpu;
				st.lastLoopValid = true;
			}
			// A turn well past the headset's frame is named, with what the turn's
			// own stages cost, so a wait (the GPU's fence, the network read) is told
			// from the thread being pre-empted (little of it in any stage).
			if (st.acc[kLoopWall] > 15.5) {
				++st.slow;
				if (st.slowLogged < 12) {
					++st.slowLogged;
					SPLog("[TdTiming] slow turn wall %.1f cpu %.1f ms: frame %.1f net %.1f scene %.1f "
					      "(players %.1f record %.1f fence %.1f) draw2d %.1f flip %.1f xrwait %.1f",
					      st.acc[kLoopWall], st.acc[kLoopCpu], st.lastMs[kFrame], st.lastMs[kNet],
					      st.acc[kScene], st.acc[kPlayers], st.acc[kRecord], st.acc[kFenceWait],
					      st.acc[kDraw2D], st.acc[kFlip], st.acc[kXrWait]);
				}
			}
			for (int i = kFirstPerFrame; i < kSlots; i++) {
				++st.n[i];
				st.total[i] += st.acc[i];
				if (st.acc[i] > st.mx[i])
					st.mx[i] = st.acc[i];
				st.acc[i] = 0;
			}
			++st.playerFrames;
			st.players += playerCount;
			if (playerCount > st.playersMax)
				st.playersMax = playerCount;
		}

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
			char line[512];
			int len = snprintf(line, sizeof(line), "[TdTiming] stages avg/max ms (players avg %.0f max %ld):",
			                   st.playerFrames ? double(st.players) / st.playerFrames : 0.0,
			                   st.playersMax);
			for (int i = kFirstPerFrame; i < kSlots && len > 0 && len < (int)sizeof(line); i++)
				len += snprintf(line + len, sizeof(line) - len, " %s %.2f/%.2f", kNames[i],
				                avg(i), st.mx[i]);
			SPLog("%s", line);
			SPLog("[TdTiming] turns over 15.5 ms: %ld of %ld", st.slow, st.playerFrames);
			st.slow = st.slowLogged = 0;
			st.players = st.playersMax = st.playerFrames = 0;
			for (int i = 0; i < kSlots; i++) {
				st.n[i] = 0;
				st.total[i] = 0;
				st.mx[i] = 0;
				st.acc[i] = 0;
				st.calls[i] = 0;
			}
		}
	} // namespace tdtiming
} // namespace spades
