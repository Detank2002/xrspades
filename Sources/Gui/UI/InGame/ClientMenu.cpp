/*
 Copyright (c) 2026 Fran6nd, ZeroSpades developers.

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

#include "ClientMenu.h"

#include <algorithm>
#include "ModsWindow.h"
#include "StoreWindow.h"
#include <Client/Client.h>
#include "WeaponWindow.h"
#include <Client/ClientUI.h>
#include <Client/ClientUIHelper.h>
#include <Client/Fonts.h>
#include <Client/NetClient.h>
#include <Core/Strings.h>
#include <Gui/UI/Framework/UIManager.h>
#include <Gui/UI/Widgets/Button.h>
#include <Gui/UI/Widgets/Label.h>

namespace spades {
	namespace client {
		using gui::PreferenceView;
		using gui::PreferenceViewOptions;
		using gui::PreferenceViewPersistedState;
		using gui::ui::Button;
		using gui::ui::Label;
		using gui::ui::UIElement;
		using gui::ui::UIManager;

		namespace {
			// Maps the game mode string announced by the server to a translatable display
			// name. Unknown modes are shown exactly as the server announced them.
			std::string GetGameModeDisplayName(const std::string& raw) {
				std::string trimmed = TrimSpaces(raw);
				if (trimmed.empty())
					return trimmed;

				std::string key = ToLowerCase(trimmed);
				if (key == "ctf")
					return _Tr("Client", "Capture the Flag");
				if (key == "tc")
					return _Tr("Client", "Territory Control");
				if (key == "babel")
					return _Tr("Client", "Tower of Babel");
				if (key == "arena")
					return _Tr("Client", "Arena");
				if (key == "push")
					return _Tr("Client", "Push");
				if (key == "tdm")
					return _Tr("Client", "Team Deathmatch");
				if (key == "ffa")
					return _Tr("Client", "Free for All");

				return trimmed;
			}
		} // namespace

		ClientMenu::ClientMenu(ClientUI* ui)
		    : UIElement(&ui->GetUIManager()), ui(ui), helper(&ui->GetHelper()) {
			preferenceState = Handle<PreferenceViewPersistedState>::New();

			UIManager* manager = &GetManager();
			float sw = manager->screenWidth;
			float sh = manager->screenHeight;

			// Two columns: on the left the menu's own rows, the same in every
			// game; on the right what belongs to this game (team and weapon,
			// sights, mods, the Tower Defense store).
			forVR = helper->IsVRActive();
			// The store's row only where the store is (made again when that
			// changes, ClientUI::EnterClientMenu).
			withStore = ui->client != nullptr && ui->client->GetStoreState().received;
			// Team and weapon: not in a demo, where nothing is yours to change
			const bool withTeam = ui->client != nullptr && !helper->IsDemoMode();
			const int leftRows = forVR ? 6 : 4;
			const int rightRows = (withTeam ? 1 : 0) + 2 + (withStore ? 1 : 0);
			const int rows = std::max(leftRows, rightRows);
			const float colW = 180.0F, gap = 16.0F, headH = 22.0F;
			float winW = colW * 2.0F + gap, winH = headH + 32.0F * rows - 2.0F;
			float winX = (sw - winW) * 0.5F;
			float winY = (sh - winH) * 0.5F;
			const float leftX = winX, rightX = winX + colW + gap;

			// draw full background
			{
				Handle<Label> overlay = Handle<Label>::New(manager);
				overlay->backgroundColor = MakeVector4(0.0F, 0.0F, 0.0F, 0.7F);
				overlay->SetBounds(AABB2(0.0F, 0.0F, sw, sh));
				AddChild(overlay.GetPointerOrNull());
			}

			{
				Handle<Label> label = Handle<Label>::New(manager);
				label->backgroundColor = MakeVector4(0.0F, 0.0F, 0.0F, 0.5F);
				label->SetBounds(AABB2(winX - 8.0F, winY - 8.0F, winW + 16.0F, winH + 16.0F));
				AddChild(label.GetPointerOrNull());
			}

			auto heading = [&](float x, const std::string& text) {
				Handle<Label> label = Handle<Label>::New(manager);
				label->text = text;
				label->textColor = MakeVector4(1.0F, 1.0F, 1.0F, 0.6F);
				label->alignment = MakeVector2(0.5F, 0.5F);
				label->SetBounds(AABB2(x, winY, colW, headH - 4.0F));
				AddChild(label.GetPointerOrNull());
			};
			heading(leftX, _Tr("Client", "Menu"));
			heading(rightX, _Tr("Client", "Game"));

			float leftY = winY + headH, rightY = winY + headH;
			auto row = [&](bool right, const std::string& caption,
			               void (ClientMenu::*handler)(UIElement&)) {
				float& y = right ? rightY : leftY;
				Handle<Button> button = Handle<Button>::New(manager);
				button->caption = caption;
				button->SetBounds(AABB2(right ? rightX : leftX, y, colW, 30.0F));
				button->activated = [this, handler](UIElement& s) { (this->*handler)(s); };
				AddChild(button.GetPointerOrNull());
				y += 32.0F;
				return button.GetPointerOrNull();
			};

			row(false, _Tr("Client", "Back to Game"), &ClientMenu::OnBackToGame);
			row(false, _Tr("Client", "Chat Log"), &ClientMenu::OnChatLog);
			row(false, _Tr("Client", "Setup"), &ClientMenu::OnSetup);
			if (forVR) {
				row(false, _Tr("Client", "Controls"), &ClientMenu::OnControls);
				row(false, _Tr("Client", "Reset Height"), &ClientMenu::OnResetHeight);
			}
			row(false,
			    helper->IsDemoMode() ? _Tr("Client", "Exit Demo") : _Tr("Client", "Disconnect"),
			    &ClientMenu::OnDisconnect);

			if (withTeam)
				row(true, _Tr("Client", "Team & Weapon"), &ClientMenu::OnTeam);
			// The sight and aiming options, without digging through Settings
			row(true, _Tr("Client", "Aim & Sights"), &ClientMenu::OnWeapon);
			row(true, _Tr("Client", "Mods"), &ClientMenu::OnMods);
			if (withStore)
				storeButton = row(true, _Tr("Client", "Store"), &ClientMenu::OnStore);

			// add resume game hint
			{
				Handle<Label> escHint = Handle<Label>::New(manager);
				escHint->text = _Tr("Client", "[Esc] Back to Game");
				escHint->textColor = MakeVector4(1, 1, 1, 0.7F);
				escHint->alignment = MakeVector2(0.5F, 0.0F);
				escHint->SetBounds(AABB2(winX, winY + winH + 12.0F, winW, 20.0F));
				AddChild(escHint.GetPointerOrNull());
				this->escHint = escHint.GetPointerOrNull();
			}
		}

		void ClientMenu::OnTeam(UIElement&) {
			// Out of the menu, into the team and weapon choice (as the limbo key)
			ui->SetActiveUI(nullptr);
			if (ui->client)
				ui->client->OpenLimboView();
		}

		void ClientMenu::OnBackToGame(UIElement&) { ui->SetActiveUI(nullptr); }

		void ClientMenu::OnSetup(UIElement&) {
			PreferenceViewOptions opt;
			opt.gameActive = true;
			opt.persistedState = preferenceState;

			if (escHint)
				escHint->visible = false; // hide while in settings

			Handle<PreferenceView> al =
				Handle<PreferenceView>::New(this, opt, &ui->GetFontManager());
			al->closed = [this](UIElement&) {
				if (escHint)
					escHint->visible = true; // restore on close
			};
			al->Run();
		}

		void ClientMenu::OnMods(UIElement&) {
			if (escHint)
				escHint->visible = false; // hide while the page is up

			Handle<ModsWindow> window = Handle<ModsWindow>::New(this, ui);
			window->closed = [this](UIElement&) {
				if (escHint)
					escHint->visible = true;
			};
			window->Run();
		}

		void ClientMenu::OnStore(UIElement&) {
			if (escHint)
				escHint->visible = false; // hide while the page is up

			Handle<StoreWindow> window = Handle<StoreWindow>::New(this, ui);
			window->closed = [this](UIElement&) {
				if (escHint)
					escHint->visible = true;
			};
			window->Run();
		}

		void ClientMenu::OnChatLog(UIElement&) { ui->EnterChatLogWindow(); }

		void ClientMenu::OnWeapon(UIElement&) {
			if (escHint)
				escHint->visible = false;
			Handle<WeaponWindow> window = Handle<WeaponWindow>::New(this, ui, forVR);
			window->closed = [this](UIElement&) {
				if (escHint)
					escHint->visible = true;
			};
			window->Run();
		}

		void ClientMenu::OnDisconnect(UIElement&) { ui->shouldExit = true; }

		void ClientMenu::OnControls(UIElement&) { ui->EnterVRControlsWindow(); }

		void ClientMenu::OnResetHeight(UIElement&) {
			// Standing height from the head as it is now: after the headset was
			// off (on a table, say), an automatic recentre can leave the floor
			// too low, and the player crouching however straight they stand.
			// Only a deliberate one may lower it (Client::RecenterVR).
			helper->ResetVRHeight();
			helper->AlertNotice(_Tr("Client", "Height reset: you stand as tall as you are now"));
			ui->SetActiveUI(nullptr);
		}

		void ClientMenu::HotKey(const std::string& key) {
			if (IsEnabled() && key == "Escape") {
				ui->SetActiveUI(nullptr);
			} else {
				UIElement::HotKey(key);
			}
		}

		// IModalMenu implementation
		bool ClientMenu::IsActive() const { return IsEnabled(); }
		void ClientMenu::Open() { /* Managed by ui->SetActiveUI(this) */ }
		void ClientMenu::Close() { if (ui) ui->SetActiveUI(nullptr); }
		bool ClientMenu::KeyEvent(const std::string& key, bool down) {
			if (down) KeyDown(key);
			else KeyUp(key);
			return true;
		}
		void ClientMenu::TextInputEvent(const std::string& text) { KeyPress(text); }
		bool ClientMenu::AcceptsTextInput() const { return IsEnabled(); }
		void ClientMenu::Draw() { Render(); }

		void ClientMenu::Render() {
			UIElement::Render();

			// The store stands in a tower defense world, and the server says so
			// by being the only kind that carries the store's own state.
			if (storeButton != nullptr) {
				const bool speaks = ui->client != nullptr &&
				                    ui->client->GetStoreState().received;
				storeButton->visible = speaks;
			}

			IFont& guiFont = ui->GetFontManager().GetGuiFont();
			IFont& headingFont = ui->GetFontManager().GetHeadingFont();

			float x = 8.0F;
			float y = 8.0F;

			Vector4 white = MakeVector4(1, 1, 1, 1);
			Vector4 shadow = MakeVector4(0, 0, 0, 0.5F);

			// draw playing time
			int now = static_cast<int>(helper->GetClientTime());
			int hrs = now / 3600;
			int mins = (now % 3600) / 60;
			int secs = now % 60;

			std::string time;
			if (hrs > 0)
				time = _Tr("Client", "{0}h {1}m {2}s", ToString(hrs), ToString(mins), ToString(secs));
			else if (mins > 0)
				time = _Tr("Client", "{0}m {1}s", ToString(mins), ToString(secs));
			else
				time = _Tr("Client", "{0}s", ToString(secs));

			std::string timeStr = _Tr("Client", "Session time: {0}", time);
			headingFont.DrawShadow(timeStr, MakeVector2(x, y), 1.0F, white, shadow);
			y += headingFont.Measure(timeStr).y + 10.0F;

			// draw server name
			std::string serverName = helper->GetServerName();
			if (!serverName.empty()) {
				std::string serverStr = _Tr("Client", "Connected to: {0}", serverName);
				guiFont.DrawShadow(serverStr, MakeVector2(x, y), 1.0F, white, shadow);
				y += guiFont.Measure(serverStr).y;
			}

			// the code friends type to join this match
			std::string roomCode = helper->GetRoomCode();
			if (!roomCode.empty()) {
				std::string roomStr = _Tr("Client", "Room code: {0}", roomCode);
				guiFont.DrawShadow(roomStr, MakeVector2(x, y), 1.0F, white, shadow);
				y += guiFont.Measure(roomStr).y;
			}

			// draw game mode announced by the server list
			std::string gameMode = GetGameModeDisplayName(helper->GetGameMode());
			if (!gameMode.empty()) {
				std::string modeStr = _Tr("Client", "Game mode: {0}", gameMode);
				guiFont.DrawShadow(modeStr, MakeVector2(x, y), 1.0F, white, shadow);
				y += guiFont.Measure(modeStr).y;
			}

			// draw extensions announced by the server
			const auto& extensions = helper->GetServerExtensions();
			if (!extensions.empty()) {
				std::string extStr = _Tr("Client", "Server extensions:");
				guiFont.DrawShadow(extStr, MakeVector2(x, y), 1.0F, white, shadow);
				y += guiFont.Measure(extStr).y;

				for (const auto& ext : extensions) {
					std::string line = GetExtensionDisplayName(ext.id) + " v" + ToString(ext.version);
					// dim unsupported extensions
					Vector4 color = ext.supportedByClient
						? MakeVector4(0.7F, 0.7F, 0.7F, 1.0F)
						: MakeVector4(0.4F, 0.4F, 0.4F, 1.0F);
					guiFont.Draw(line, MakeVector2(x, y), 1.0F, color);
					y += guiFont.Measure(line).y;
				}
			}
		}
	} // namespace client
} // namespace spades
