/*
 Copyright (c) 2026 XRSpades contributors

 This file is part of ZeroSpades, a fork of OpenSpades.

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

#include <string>
#include <utility>
#include <vector>

namespace spades {
	namespace gui {
		/**
		 * A quality level: the values it gives a set of settings. Every level of a
		 * set names the same settings, so a config matching none of them is
		 * "Custom".
		 */
		struct QualityPreset {
			std::string name; // untranslated; the menus translate it
			std::vector<std::pair<std::string, std::string>> values;
			/** Also set by the level, but not part of whether it is chosen (the
			 * player may change them and keep the level) */
			std::vector<std::pair<std::string, std::string>> extras;
		};

		/** The Graphics tab's levels: Low, Medium, High (the defaults), Ultra. */
		const std::vector<QualityPreset>& GetPCQualityPresets();

		/**
		 * The VR tab's levels for a headset: Performance (what a standalone
		 * headset's tiled GPU affords, set on a Quest's first start), Balanced,
		 * Quality.
		 */
		const std::vector<QualityPreset>& GetHeadsetQualityPresets();

		/**
		 * A standalone headset's levels, one for each model: Quest 2 (testers'
		 * own, from days of trying), Quest 3 (also the 3S and newer). Both let
		 * the eye resolution follow the frame rate, up to 150%.
		 */
		const std::vector<QualityPreset>& GetQuestPresets();

		/** The Quest level for the headset the game runs in: 1 for a Quest 3
		 * or newer, 0 for a Quest 2 or anything not known. */
		int DetectedQuestPreset();

		/** The Quest level the player chose (vr_questPreset), or -1 for none yet. */
		int ChosenQuestPreset();

		/** Puts the Quest level back, with the refresh rate, foveation and
		 * exposure: Settings, Graphics, Reset Graphics Settings. */
		void ResetQuestGraphics(int level);

		/** Writes the level's values into the config. */
		void ApplyQualityPreset(const QualityPreset&);

		/** Whether every setting the level names has its value now. */
		bool MatchesQualityPreset(const QualityPreset&);
	} // namespace gui
} // namespace spades
