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
#include <Core/Bitmap.h>
#include <Core/Debug.h>
#include <Core/Exception.h>
#include <Core/FileManager.h>
#include <Core/IStream.h>
#include <Core/Strings.h>
#include <Core/VoxelModel.h>
#include <Gui/UI/Framework/UIManager.h>
#include <Gui/UI/Widgets/Button.h>
#include <Gui/UI/Widgets/DrawUtils.h>
#include <Gui/UI/Widgets/Label.h>
#include <Gui/UI/Widgets/ListView.h>
#include <Gui/UI/Widgets/TextViewer.h>
#include <Gui/UI/Widgets/VoxelModelPreview.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <Client/ClientUI.h>
#include <Client/Fonts.h>
#include <Client/IFont.h>
#include <Client/IRenderer.h>

namespace spades {

	namespace client {

		using gui::ui::UIManager;
		using gui::ui::SetColorNP;

		// The specials' cards: the head's square size, the angle the
		// heads stand at, and one card a row of the list.
		constexpr float kHeadSize = 48.0F;
		constexpr float kHeadYaw = 0.5F;
		constexpr float kCardRowHeight = 84.0F;

		// One special of the pak's own words: the name the intro gives
		// it, the description that stands beside its head, and the
		// custom skin the head is read from. A name with no skin here
		// draws no head; the words stand alone.
		struct ModeIntroSpecial {
			std::string name;
			std::string description;
			const char* folder = nullptr;
		};

		// The skin folder each special's head stands in, under
		// Models/Player/Custom, the same reading PlayerOutfit.cpp
		// dresses the zombies by. The healer wears the purple set.
		static const char* SpecialSkinFolder(const std::string& name) {
			static const struct {
				const char* name;
				const char* folder;
			} kSkins[] = {
				{"Grunt", "ZombieGrunt1"},    {"Leaper", "ZombieLeaper"},
				{"Spitter", "ZombieSpitter"}, {"Boomer", "ZombieBoomer"},
				{"Breaker", "ZombieYellow"},  {"Healer", "ZombiePurple"},
			};
			for (const auto& skin : kSkins) {
				if (name == skin.name)
					return skin.folder;
			}
			return nullptr;
		}

		// The pak's text in two: the mode's own words above, the
		// specials under the "THE SPECIALS" line, one block a special,
		// "Name - the words" on a block's first line. A text without
		// the line keeps the old single page.
		static void SplitIntro(const std::string& text, std::string& modeText,
		                       std::string& heading,
		                       std::vector<ModeIntroSpecial>& specials) {
			const auto trim = [](const std::string& s) {
				const size_t a = s.find_first_not_of(" \t");
				if (a == std::string::npos)
					return std::string();
				const size_t b = s.find_last_not_of(" \t");
				return s.substr(a, b - a + 1);
			};
			std::vector<std::string> lines;
			{
				size_t start = 0;
				while (start <= text.size()) {
					const size_t end = text.find('\n', start);
					if (end == std::string::npos) {
						lines.push_back(text.substr(start));
						break;
					}
					lines.push_back(text.substr(start, end - start));
					start = end + 1;
				}
			}
			size_t split = lines.size();
			for (size_t i = 0; i < lines.size(); ++i) {
				if (trim(lines[i]) == "THE SPECIALS") {
					split = i;
					break;
				}
			}
			// The file opens with the page's own title; the window's
			// title says it already, so the first block goes with it.
			size_t first = 0;
			if (split > 0 && trim(lines[0]) == "TOWER DEFENSE") {
				first = 1;
				while (first < split && !trim(lines[first]).empty())
					++first;
				if (first < split)
					++first;
			}
			std::string mode;
			for (size_t i = first; i < split; ++i) {
				mode += lines[i];
				mode += '\n';
			}
			while (!mode.empty() && mode.back() == '\n')
				mode.pop_back();
			modeText = mode;
			if (split >= lines.size())
				return;
			heading = trim(lines[split]);
			// One block a special under the line.
			std::vector<std::string> block;
			const auto flush = [&]() {
				if (block.empty())
					return;
				const std::string firstLine = block[0];
				const size_t dash = firstLine.find(" - ");
				if (dash != std::string::npos) {
					ModeIntroSpecial spec;
					spec.name = trim(firstLine.substr(0, dash));
					std::string words = trim(firstLine.substr(dash + 3));
					for (size_t k = 1; k < block.size(); ++k) {
						if (!words.empty())
							words += ' ';
						words += trim(block[k]);
					}
					spec.description = words;
					spec.folder = SpecialSkinFolder(spec.name);
					specials.push_back(spec);
				}
				block.clear();
			};
			for (size_t i = split + 1; i < lines.size(); ++i) {
				if (trim(lines[i]).empty())
					flush();
				else
					block.push_back(lines[i]);
			}
			flush();
		}

		// One special's card: the head rasterized from the skin's own
		// kv6 on the left, the pak's words beside it. A head that
		// cannot be read leaves the square empty; the words stand.
		class SpecialCard : public gui::ui::UIElement {
			std::string name;
			std::vector<std::string> lines;
			std::string headPath;
			std::unique_ptr<gui::ui::VoxelModelPreview> preview;
			Handle<IImage> image;
			bool loaded = false;
			int loadRetries = 0;

			// The head's model, asked for once; one that fails to read
			// is asked for again a few times before it is given up.
			void LoadHead() {
				loaded = true;
				if (headPath.empty())
					return;
				try {
					auto stream = FileManager::OpenForReading(headPath.c_str());
					if (!stream) {
						SPLog("Mode intro: no head model for %s (%s)",
						      name.c_str(), headPath.c_str());
						return;
					}
					auto model = VoxelModel::LoadKV6(*stream);
					stream.reset();
					if (!model) {
						SPLog("Mode intro: %s's head is not a voxel model (%s)",
						      name.c_str(), headPath.c_str());
						return;
					}
					preview = std::make_unique<gui::ui::VoxelModelPreview>(*model);
				} catch (const std::exception& e) {
					SPLog("Mode intro: %s's head could not be read (%s): %s",
					      name.c_str(), headPath.c_str(), e.what());
					preview.reset();
					if (++loadRetries < 3)
						loaded = false;
				}
			}

			public:
			SpecialCard(UIManager* manager, const ModeIntroSpecial& spec,
			            IFont* font, float textWidth)
			    : UIElement(manager), name(spec.name) {
				SetFont(font);
				// The words wrap once, here, at the width they hold on the
				// card; the bounds the list gives never change them.
				const float wordsWidth = textWidth - (kHeadSize + 8.0F);
				std::string rest = spec.description;
				std::string line;
				while (!rest.empty()) {
					const size_t space = rest.find(' ');
					const std::string word =
						  space == std::string::npos ? rest : rest.substr(0, space);
					rest = space == std::string::npos
						         ? std::string()
						         : rest.substr(space + 1);
					if (word.empty())
						continue;
					const std::string joined =
						  line.empty() ? word : line + " " + word;
					if (!line.empty() && font != nullptr &&
						    font->Measure(joined).x > wordsWidth) {
						lines.push_back(line);
						line = word;
					} else {
						line = joined;
					}
				}
				if (!line.empty())
					lines.push_back(line);
				// The head's model: the custom skin the zombie itself wears
				// in the game.
				if (spec.folder != nullptr) {
					headPath = std::string("Models/Player/Custom/") +
						           spec.folder + "/Head.kv6";
				}
			}

			void Render() override {
				IRenderer& r = GetManager().GetRenderer();
				const Vector2 pos = GetScreenPosition();
				const Vector2 sz = size;
				if (!loaded)
					LoadHead();
				// The head: rasterized once at the size it is drawn, and
				// stood still for the page.
				if (preview && !image) {
					try {
						const float density =
							  std::min({std::max(1.0F, r.ScreenPixelRatio()), 2.0F,
							            512.0F / kHeadSize});
						const int side = std::max(
							  1, static_cast<int>(std::floor(kHeadSize * density)));
						auto pixels = preview->Rasterize(side, side, kHeadYaw);
						auto bitmap = Handle<Bitmap>::New(pixels.data(), side, side);
						image = r.CreateImage(*bitmap);
					} catch (const std::exception& e) {
						SPLog("Mode intro: %s's head could not be drawn: %s",
						      name.c_str(), e.what());
						preview.reset();
					}
				}
				if (image) {
					SetColorNP(r, MakeVector4(1, 1, 1, 1));
					r.DrawImage(image, AABB2(pos.x,
						                         pos.y + (sz.y - kHeadSize) * 0.5F,
						                         kHeadSize, kHeadSize));
				}
				IFont* font = GetFont();
				if (font == nullptr)
					return;
				// The name, and the words under it, beside the head.
				const float textX = pos.x + kHeadSize + 8.0F;
				const Vector4 color = MakeVector4(1, 1, 1, 1);
				const Vector4 shadow = MakeVector4(0, 0, 0, 0.4F);
				font->DrawShadow(name, Vector2(textX, pos.y + 4.0F), 1.0F,
					                 color, shadow);
				float y = pos.y + 26.0F;
				for (const std::string& line : lines) {
					font->DrawShadow(line, Vector2(textX, y), 1.0F, color,
						                 shadow);
					y += 17.0F;
				}
			}
		};

		// The specials list's rows: one card a special, built as the
		// list asks for it.
		class SpecialsModel : public gui::ui::ListViewModel {
			UIManager* manager;
			IFont* font;
			float textWidth;
			std::vector<ModeIntroSpecial> specials;

			public:
			SpecialsModel(UIManager* manager, IFont* font, float textWidth,
			              std::vector<ModeIntroSpecial> specials)
			    : manager(manager), font(font), textWidth(textWidth),
			      specials(std::move(specials)) {}

			int GetNumRows() override {
				return static_cast<int>(specials.size());
			}

			Handle<gui::ui::UIElement> CreateElement(int row) override {
				return Handle<SpecialCard>::New(manager, specials[row], font,
					                                textWidth)
					    .Cast<gui::ui::UIElement>();
			}
		};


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
		// other. The page holds the mode's words and the specials'
		// cards, so it stands as tall as 640 rows when the screen has
		// them. A window too short for both falls back to the plain
		// centred cut.
		static AABB2 PanelRect(float sw, float sh) {
			const float top = 24.0F;
			const float bottom = sh - 150.0F - 12.0F;
			const float w = std::min(sw - 32.0F, 720.0F);
			float h = std::min(bottom - top, 640.0F);
			if (h < 160.0F)
				h = std::min(sh - 48.0F, 640.0F);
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
			// The pak's words in two: the mode's own above, one card a
			// special below, the "THE SPECIALS" line between them.
			std::string modeText;
			std::string sectionTitle;
			std::vector<ModeIntroSpecial> specials;
			SplitIntro(text, modeText, sectionTitle, specials);
			const float bodyTop = contents.min.y + 44.0F;
			const float backTop = contents.max.y - 44.0F;
			const float avail = backTop - bodyTop;
			float textHeight = avail;
			if (!specials.empty()) {
				// The mode's words take their cut of the page; the cards take
				// the rest, and scroll when it runs short.
				textHeight = std::max(96.0F, std::min(240.0F, avail - 210.0F));
			}
			{
				// The mode's own words, scrolled when they run past their
				// cut of the page. The bounds come before the text: the
				// model wraps at the width it is given.
				auto view = Handle<gui::ui::TextViewer>::New(manager);
				view->SetFont(&ui->GetFontManager().GetGuiFont());
				view->SetScrollBarVisible(true);
				view->SetBounds(AABB2(contents.min.x + 16.0F, bodyTop,
					                      contents.GetWidth() - 32.0F, textHeight));
				view->SetText(modeText);
				AddChild(view.GetPointerOrNull());
			}
			if (!specials.empty()) {
				{
					// The specials' own heading: the pak's line itself.
					auto section = Handle<gui::ui::Label>::New(manager);
					section->text = sectionTitle;
					section->SetFont(&ui->GetFontManager().GetHeadingFont());
					section->shadowColor = MakeVector4(0, 0, 0, 0.4F);
					section->SetBounds(AABB2(contents.min.x + 16.0F,
						                         bodyTop + textHeight + 6.0F,
						                         contents.GetWidth() - 32.0F, 24));
					AddChild(section.GetPointerOrNull());
				}
				const float listTop = bodyTop + textHeight + 34.0F;
				{
					// The cards, one row a special, scrolled as one list when the
					// page runs short of room.
					auto list = Handle<gui::ui::ListViewBase>::New(manager);
					list->rowHeight = kCardRowHeight;
					list->SetBounds(AABB2(contents.min.x + 16.0F, listTop,
						                      contents.GetWidth() - 32.0F,
						                      backTop - 6.0F - listTop));
					auto model = Handle<SpecialsModel>::New(
						  manager, &ui->GetFontManager().GetGuiFont(),
						  list->GetItemWidth(), std::move(specials));
					list->SetModel(model.GetPointerOrNull());
					AddChild(list.GetPointerOrNull());
				}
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
