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

#include <Gui/UI/Framework/UIElement.h>
#include <string>

namespace spades {

	namespace client {
		class ClientUI;

		/** The Tower Defense mode presentation: one page of plain text,
		 * the mechanics and the special zombies, as the Tower Defense
		 * pak's Store/intro.txt writes them. Raised once a match by the
		 * team selection screen once the store is heard, and again by
		 * the chat command /tips. A pak without the file raises no
		 * page. */
		class ModeIntroWindow : public gui::ui::UIElement {
			ClientUI* ui;
			gui::ui::UIElement* owner;
			std::string text;

		public:
			/** The pak's own words, empty when the pak ships no
			 * Store/intro.txt. The '#' comment lines are passed over. */
			static std::string ReadText();

			ModeIntroWindow(gui::ui::UIElement* owner, ClientUI* ui);
			void Run();
			void Close();
			void HotKey(const std::string& key) override;
			void Render() override;
		};
	} // namespace client
} // namespace spades
