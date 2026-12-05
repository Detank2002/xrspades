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
		// heads stand at, and one card a row of the list. The heads'
		// kv6 face away from the reader; half a turn turns them round.
		constexpr float kHeadSize = 48.0F;
		constexpr float kHeadYaw = 0.5F + 3.14159265F;
		constexpr float kCardRowHeight = 84.0F;

		// One special of the pak's own words: the name the intro gives
		// it, the description that stands beside its head, and the
		// custom skin the head is read from. A name with no skin here
		// draws no head; the words stand alone.
		struct ModeIntroSpecial {
			std::string name;
			std::string description;
			const char* folder = nullptr;
			// The redacted one: a black square where its head would be.
			bool black = false;
		};

		// The skin folder each special's head stands in, under
		// Models/Player/Custom, the same reading PlayerOutfit.cpp
		// dresses the zombies by. The healer wears the purple set.
		static const char* SpecialSkinFolder(const std::string& name) {
			static const struct {
				const char* name;
				const char* folder;
			} kSkins[] = {
				{"Grunt", "ZombieGrunt1"},    {"Tank", "ZombieTank"},
				{"Leaper", "ZombieLeaper"},
				{"Spitter", "ZombieSpitter"}, {"Boomer", "ZombieBoomer"},
				{"Breaker", "ZombieYellow"},  {"Healer", "ZombiePurple"},
			};
			// The pak names a special with its color in brackets
			// at times: the skin is looked up by the name alone.
			const size_t color = name.find(" (");
			const std::string base =
			  color == std::string::npos ? name : name.substr(0, color);
			for (const auto& skin : kSkins) {
				if (base == skin.name)
					return skin.folder;
			}
			return nullptr;
		}

		// The pak's text in two: the mode's own words above, the
		// specials under the "THE HORDE" line, one block a special,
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
				if (trim(lines[i]) == "THE HORDE") {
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
					// The boss keeps its surprise: its card is a black square,
					// no head at all.
					if (spec.name == "[REDACTED]")
						spec.black = true;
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

				// The words wrap once at the width they are given: whole words
		// to a line, a word too long standing on its own. A blank line
		// in the source stands as a blank line out.
		static std::vector<std::string> WrapWords(const std::string& text,
		                                          IFont* font, float width) {
			std::vector<std::string> lines;
			std::string rest = text;
			while (!rest.empty()) {
				const size_t end = rest.find('\n');
					const std::string source =
						  end == std::string::npos ? rest : rest.substr(0, end);
					rest = end == std::string::npos
						         ? std::string()
						         : rest.substr(end + 1);
				if (source.find_first_not_of(" \t") == std::string::npos) {
					lines.push_back(std::string());
					continue;
				}
				std::string line;
				std::string words = source;
				while (!words.empty()) {
					const size_t space = words.find(' ');
					const std::string word =
						  space == std::string::npos ? words : words.substr(0, space);
					words = space == std::string::npos
						          ? std::string()
						          : words.substr(space + 1);
					if (word.empty())
						continue;
					const std::string joined =
						  line.empty() ? word : line + " " + word;
					if (!line.empty() && font != nullptr &&
						    font->Measure(joined).x > width) {
						lines.push_back(line);
						line = word;
					} else {
						line = joined;
					}
				}
				if (!line.empty())
					lines.push_back(line);
			}
			return lines;
		}

		// One row of the page's single list: a block of the mode's own
		// words, the specials' heading, or one special's card. Every
		// row stands as tall as a card, so one scrollbar walks the page.
		class IntroRow : public gui::ui::UIElement {
			enum class Kind { Text, Heading, Card };
			Kind kind;
			std::string name;
			std::vector<std::string> lines;
			bool black = false;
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
			// The mode's own words: wrapped lines, four to a row.
			IntroRow(UIManager* manager, IFont* font,
			         std::vector<std::string> textLines)
			    : UIElement(manager), kind(Kind::Text),
			      lines(std::move(textLines)) {
				SetFont(font);
			}

			// The specials' heading, in the heading font.
			IntroRow(UIManager* manager, IFont* headingFont,
			         const std::string& heading)
			    : UIElement(manager), kind(Kind::Heading) {
				lines.push_back(heading);
				SetFont(headingFont);
			}

			// One special's card: the head beside the words.
			IntroRow(UIManager* manager, IFont* font,
			         const ModeIntroSpecial& spec, float textWidth)
			    : UIElement(manager), kind(Kind::Card), name(spec.name),
			      black(spec.black) {
				SetFont(font);
				lines = WrapWords(spec.description, font,
					                 textWidth - (kHeadSize + 8.0F));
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
				IFont* font = GetFont();
				const Vector4 color = MakeVector4(1, 1, 1, 1);
				const Vector4 shadow = MakeVector4(0, 0, 0, 0.4F);
				if (kind != Kind::Card) {
					// The words, a line at a time; the text blocks hold four
					// lines, the heading one.
					if (font == nullptr)
						return;
					float y = pos.y + 2.0F;
					for (const std::string& line : lines) {
						if (!line.empty())
							font->DrawShadow(line, Vector2(pos.x, y), 1.0F,
								                 color, shadow);
						y += 20.0F;
					}
					return;
				}
				if (black) {
					// The redacted one: a black square, edged so the dark
					// panel does not swallow it.
					const float by = pos.y + (sz.y - kHeadSize) * 0.5F;
					SetColorNP(r, MakeVector4(0, 0, 0, 1));
					r.DrawImage(nullptr, AABB2(pos.x, by, kHeadSize, kHeadSize));
					SetColorNP(r, MakeVector4(1, 1, 1, 0.3F));
					r.DrawOutlinedRect(pos.x + 0.5F, by + 0.5F,
						                   pos.x + kHeadSize - 0.5F,
						                   by + kHeadSize - 0.5F);
				} else {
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
				}
				if (font == nullptr)
					return;
				// The name, and the words under it, beside the head.
				const float textX = pos.x + kHeadSize + 8.0F;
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

		// The page's single list: the mode's words in four-line rows,
		// the specials' heading, then one card a special.
		class IntroModel : public gui::ui::ListViewModel {
			public:
				enum class RowKind { Text, Heading, Card };
				struct Row {
					RowKind kind;
					std::vector<std::string> lines;
					ModeIntroSpecial spec;
				};

				private:
					UIManager* manager;
					IFont* font;
					IFont* headingFont;
					float textWidth;
					std::vector<Row> rows;

				public:
					IntroModel(UIManager* manager, IFont* font, IFont* headingFont,
					           float textWidth, const std::string& modeText,
					           const std::string& heading,
					           std::vector<ModeIntroSpecial> specials)
					    : manager(manager), font(font), headingFont(headingFont),
					      textWidth(textWidth) {
						// The mode's own words, four lines to a row.
						const std::vector<std::string> lines =
							  WrapWords(modeText, font, textWidth);
						for (size_t i = 0; i < lines.size(); i += 4) {
							Row row;
							row.kind = RowKind::Text;
							row.lines.assign(lines.begin() + i,
								                 lines.begin() +
								                     std::min(i + 4, lines.size()));
							rows.push_back(std::move(row));
						}
						if (!specials.empty()) {
							// The specials' heading, then one card a special, in the
							// order the pak writes them.
							Row headRow;
							headRow.kind = RowKind::Heading;
							headRow.lines.push_back(heading);
							rows.push_back(std::move(headRow));
							for (const ModeIntroSpecial& spec : specials) {
								Row row;
								row.kind = RowKind::Card;
								row.spec = spec;
								rows.push_back(std::move(row));
							}
						}
					}

					int GetNumRows() override {
						return static_cast<int>(rows.size());
					}

					Handle<gui::ui::UIElement> CreateElement(int row) override {
						const Row& r = rows[static_cast<size_t>(row)];
						switch (r.kind) {
							case RowKind::Text:
								return Handle<IntroRow>::New(manager, font, r.lines)
									    .Cast<gui::ui::UIElement>();
							case RowKind::Heading:
								return Handle<IntroRow>::New(
									         manager, headingFont,
									         r.lines.empty() ? std::string() : r.lines[0])
									    .Cast<gui::ui::UIElement>();
							case RowKind::Card:
							default:
								return Handle<IntroRow>::New(manager, font, r.spec,
									                               textWidth)
									    .Cast<gui::ui::UIElement>();
						}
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
			// special below, the "THE HORDE" line between them.
			std::string modeText;
			std::string sectionTitle;
			std::vector<ModeIntroSpecial> specials;
			SplitIntro(text, modeText, sectionTitle, specials);
			const float bodyTop = contents.min.y + 44.0F;
			const float backTop = contents.max.y - 44.0F;
			{
				// One list holds the whole page: the mode's words, the
				// specials' heading, then the cards, one scrollbar over them
				// all. The rows stand as tall as the cards, so the list's
				// height lands on whole rows and no card sticks out over the
				// button; the shortest window keeps one row standing.
				auto list = Handle<gui::ui::ListViewBase>::New(manager);
				list->rowHeight = kCardRowHeight;
				const float room = backTop - 6.0F - bodyTop;
				const float listHeight = std::max(
					  kCardRowHeight,
					  std::floor(room / kCardRowHeight) * kCardRowHeight);
				list->SetBounds(AABB2(contents.min.x + 16.0F, bodyTop,
					                      contents.GetWidth() - 32.0F, listHeight));
				auto model = Handle<IntroModel>::New(
					  manager, &ui->GetFontManager().GetGuiFont(),
					  &ui->GetFontManager().GetHeadingFont(),
					  list->GetItemWidth(), modeText, sectionTitle,
					  std::move(specials));
				list->SetModel(model.GetPointerOrNull());
				AddChild(list.GetPointerOrNull());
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
			// The same overlay and panel the store page uses, rather
			// than a chrome of this window's own. The veil stands dark
			// enough to cover the team strip behind it.
			const float sw = GetManager().screenWidth,
			            sh = GetManager().screenHeight;
			SetColorNP(r, MakeVector4(0, 0, 0, 0.9F));
			r.DrawImage(nullptr, AABB2(0, 0, sw, sh));
			SetColorNP(r, MakeVector4(0, 0, 0, 0.5F));
			r.DrawImage(nullptr, PanelRect(sw, sh));
			UIElement::Render();
		}
	} // namespace client
} // namespace spades
