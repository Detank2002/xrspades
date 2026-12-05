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

#include "ModeIntroWindow.h"
#include <Core/Debug.h>
#include <Core/Exception.h>
#include <Core/FileManager.h>
#include <Core/IStream.h>
#include <Core/Strings.h>
#include <Gui/UI/Framework/UIManager.h>
#include <Gui/UI/Widgets/Button.h>
#include <Gui/UI/Widgets/DrawUtils.h>
#include <Gui/UI/Widgets/Label.h>
#include <Gui/UI/Widgets/TextViewer.h>
#include <algorithm>
#include <string>
#include <Client/ClientUI.h>
#include <Client/Fonts.h>

namespace spades {

	namespace client {

		using gui::ui::UIManager;
		using gui::ui::SetColorNP;

		// The page's own words, as the Tower Defense pak writes them:
		// plain lines, the viewer shows them as they are. The '#'
		// comment lines are passed over, and a file that cannot be read
		// at all is not an error: a pak without it raises no page.
		std::string ModeIntroWindow::ReadText() {
			std::string bytes;
			try {
				auto stream = FileManager::OpenForReading("Store/intro.txt");
				if (stream)
					bytes = stream->ReadAllBytes();
			} catch (const std::exception& ex) {
				SPLog("Mode intro: Store/intro.txt could not be read: %s", ex.what());
					return std::string();
			}
			std::string out;
			size_t lineStart = 0;
			while (lineStart <= bytes.size()) {
				const size_t lineEnd = bytes.find('\n', lineStart);
				std::string line = bytes.substr(
				  lineStart, lineEnd == std::string::npos
				              ? std::string::npos
				              : lineEnd - lineStart);
				if (lineEnd == std::string::npos)
					lineStart = bytes.size() + 1;
				else
					lineStart = lineEnd + 1;
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				if (!line.empty() && line[0] == '#')
					continue;
				out += line;
				out += '\n';
			}
			while (!out.empty() && out.back() == '\n')
				out.pop_back();
			SPLog("Mode intro: Store/intro.txt read, %d bytes, %d shown",
			      static_cast<int>(bytes.size()), static_cast<int>(out.size()));
			return out;
		}

		// The panel: centred, clear of the screen's edges, and held
		// above the team select strip that stands across the screen's
		// last 150 rows, so the page and the strip never cover each
		// other. A window too short for both falls back to the plain
		// centred cut.
		static AABB2 PanelRect(float sw, float sh) {
			const float top = 24.0F;
			const float bottom = sh - 150.0F - 12.0F;
			const float w = std::min(sw - 32.0F, 720.0F);
			float h = std::min(bottom - top, 520.0F);
			if (h < 160.0F)
				h = std::min(sh - 48.0F, 520.0F);
			const float x = (sw - w) * 0.5F;
			const float y = top + (bottom - top - h) * 0.5F;
			return AABB2(x, y, w, h);
		}

		ModeIntroWindow::ModeIntroWindow(UIElement* owner, ClientUI* ui)
		    : UIElement(owner != nullptr ? &owner->GetManager()
		                                : &ui->GetUIManager()),
		      ui(ui), owner(owner), text(ReadText()) {
			UIManager* manager = &GetManager();
			SetFont(manager->GetRootElement().GetFont());
			SetBounds(manager->GetRootElement().GetBounds());
			isMouseInteractive = true;

			// The panel's shape, the store page's own cut: centred,
			// clear of the screen's edges and of the team select strip.
			const AABB2 contents = PanelRect(manager->screenWidth,
			                          manager->screenHeight);
			{
				auto title = Handle<gui::ui::Label>::New(manager);
				title->text = _Tr("Client", "Tower Defense");
				title->SetFont(&ui->GetFontManager().GetHeadingFont());
				title->shadowColor = MakeVector4(0, 0, 0, 0.4F);
				title->alignment = MakeVector2(0.5F, 0.0F);
				title->SetBounds(AABB2(contents.min.x, contents.min.y + 6,
					                        contents.GetWidth(), 30));
				AddChild(title.GetPointerOrNull());
			}
			{
				// The pak's own words, scrolled when they run past the
				// panel.
				auto view = Handle<gui::ui::TextViewer>::New(manager);
				// The viewer builds its text model at once, before it is a
				// child of this page, so it inherits no font yet. Without
				// one the model reads a null font and takes the client down.
				view->SetFont(&ui->GetFontManager().GetGuiFont());
				view->SetScrollBarVisible(true);
				const float viewY = contents.min.y + 44.0F;
				view->SetBounds(AABB2(contents.min.x + 16.0F, viewY,
				                      contents.GetWidth() - 32.0F,
					                      contents.max.y - 56.0F - viewY));
				// The model wraps the words at the width the viewer holds
				// when SetText runs: the bounds come first, or every letter
				// lands on a row of its own.
				view->SetText(text);
				AddChild(view.GetPointerOrNull());
			}
			{
				auto button = Handle<gui::ui::Button>::New(manager);
				button->caption = _Tr("Client", "Back");
				button->hotKeyText = _Tr("Client", "[Esc]");
				button->SetBounds(AABB2(contents.max.x - 132,
				                        contents.max.y - 44, 116, 30));
				button->activated = [this](UIElement&) { Close(); };
				AddChild(button.GetPointerOrNull());
			}
		}

		void ModeIntroWindow::Run() {
			// ClientUI can close/rebuild this screen on resize/disconnection too.
			ui->SetActiveUI(this);
		}

		void ModeIntroWindow::Close() {
			Handle<ModeIntroWindow> keepAlive(this);
			ui->SetActiveUI(owner);
		}

		void ModeIntroWindow::HotKey(const std::string& key) {
			if (IsEnabled() && key == "Escape")
				Close();
			else
				UIElement::HotKey(key);
		}

		void ModeIntroWindow::Render() {
			auto& r = GetManager().GetRenderer();
			// The same overlay and panel the store page uses, rather than
			// a chrome of this window's own.
			const float sw = GetManager().screenWidth,
			            sh = GetManager().screenHeight;
			SetColorNP(r, MakeVector4(0, 0, 0, 0.7F));
			r.DrawImage(nullptr, AABB2(0, 0, sw, sh));
			SetColorNP(r, MakeVector4(0, 0, 0, 0.5F));
			r.DrawImage(nullptr, PanelRect(sw, sh));
			UIElement::Render();
		}
	} // namespace client
} // namespace spades
