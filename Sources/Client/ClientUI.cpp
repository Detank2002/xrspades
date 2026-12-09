/*
 Copyright (c) 2013 yvt
 Portion of the code is based on Serverbrowser.cpp.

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
 along with OpenSpades.	 If not, see <http://www.gnu.org/licenses/>.

 */

#include <algorithm>

#include "ChatWindow.h"
#include "ClientUI.h"
#include "ClientUIHelper.h"
#include "IAudioChunk.h"
#include "NetClient.h"
#include "World.h"
#include <Client/Client.h>
#include <Client/Fonts.h>
#include <Core/Exception.h>
#include <Core/Settings.h>
#include <Gui/UI/Framework/UIManager.h>
#include <Gui/UI/InGame/ChatLogWindow.h>
#include <Gui/UI/InGame/ChatWindow.h>
#include <Gui/UI/InGame/VRControlsWindow.h>
#include <Gui/UI/InGame/StoreWindow.h>
#include <Gui/UI/InGame/ModeIntroWindow.h>
#include <Gui/UI/InGame/VRBindingsWindow.h>
#include <Gui/UI/InGame/ClientMenu.h>

// The rocket's own switch, defined in Smoke.cpp: 0 and neither
// the Rocket sub packet of the Smoke extension nor the "/rocket"
// chat command launches.
SPADES_SETTING(cg_rpgRocket);

namespace spades {
	namespace client {
		ClientUI::ClientUI(IRenderer* r, IAudioDevice* a, FontManager* fontManager, Client* client)
		    : renderer(r), audioDevice(a), fontManager(fontManager), client(client) {
			SPADES_MARK_FUNCTION();
			if (!renderer)
				SPInvalidArgument("renderer");
			if (!audioDevice)
				SPInvalidArgument("audioDevice");

			helper = Handle<ClientUIHelper>::New(this);
			preferenceState = Handle<gui::PreferenceViewPersistedState>::New();

			manager = Handle<gui::ui::UIManager>::New(renderer.GetPointerOrNull(),
			                                          audioDevice.GetPointerOrNull());
			manager->GetRootElement().SetFont(&fontManager->GetGuiFont());

			// These screens bake the screen extent into their layout, so a resize has
			// to rebuild them rather than just resize the root.
			manager->screenSizeChanged = [this] { ReloadScreens(); };

			// clientMenu is built lazily in EnterClientMenu() so that
			// helper->IsDemoMode() reflects the demo flag, which isn't set until
			// after Client::DoInit runs.
			chatLogWindow = Handle<ChatLogWindow>::New(this);
		}

		ClientUI::~ClientUI() {
			SPADES_MARK_FUNCTION();
			helper->ClientUIDestroyed();
		}

		void ClientUI::SendChat(const std::string& msg, bool isGlobal) {
			if (!client)
				return;
			// /tips raises the mode presentation; it never reaches the wire
			// (spaces typed around it are forgiven)
			std::string command = msg;
			while (!command.empty() &&
			       (command.back() == ' ' || command.back() == '\t'))
				command.pop_back();
			const size_t start = command.find_first_not_of(" \t");
			if (start != std::string::npos)
				command.erase(0, start);
			if (command == "/tips") {
				OpenModeIntro();
				return;
			}
			// "/rocket": a rocket out of the local player's own tube,
			// drawn by this client alone - nothing is said to the
			// server, no damage, no crater: a way to see the Smoke
			// extension's RocketEntity without the RPG's dress.
			if (msg == "/rocket") {
				if (!cg_rpgRocket) {
					RecordChatLog("Rocket command disabled (cg_rpgRocket 0)",
					              MakeVector4(1, 1, 1, 1));
					return;
				}
				World* world = client->GetWorld();
				if (!world) {
					RecordChatLog("Rocket: no world to launch from",
					              MakeVector4(1, 1, 1, 1));
					return;
				}
				stmp::optional<Player&> p = world->GetLocalPlayer();
				if (!p || !p->IsAlive()) {
					RecordChatLog("Rocket: needs a living local player",
					              MakeVector4(1, 1, 1, 1));
					return;
				}
				const Vector3 muzzle = p->GetEye() + p->GetFront() * 1.2F;
				Handle<IAudioChunk> woosh;
				if (!client->IsMuted())
					woosh = audioDevice->RegisterSound(
						  "WeaponMods/GrenadeRPG/Sounds/Weapons/Rifle/woosh.opus");
				client->AddLocalEntity(stmp::make_unique<RocketEntity>(
				  *client,
				  client->IsMuted() ? nullptr
				                      : audioDevice.GetPointerOrNull(),
				  std::move(woosh), muzzle, p->GetFront().Normalize()));
				RecordChatLog("Rocket away", MakeVector4(1, 1, 1, 1));
				return;
			}
			client->activeNet->SendChat(msg, isGlobal);
		}

		void ClientUI::AlertNotice(const std::string& msg) {
			if (!client)
				return;
			client->ShowAlert(msg, Client::AlertType::Notice);
		}

		void ClientUI::AlertWarning(const std::string& msg) {
			if (!client)
				return;
			client->ShowAlert(msg, Client::AlertType::Warning);
		}

		void ClientUI::AlertError(const std::string& msg) {
			if (!client)
				return;
			client->ShowAlert(msg, Client::AlertType::Error);
		}

		void ClientUI::ClientDestroyed() { client = NULL; }

		void ClientUI::SetActiveUI(gui::ui::UIElement* value) {
			// The chat panel belongs to the screen that is being replaced, so forget it before
			// that screen can go away. Entering a panel sets it again afterwards.
			chatPanel = nullptr;
			peeking = false;

			if (activeUI)
				manager->GetRootElement().RemoveChild(activeUI.GetPointerOrNull());
			activeUI = value;
			if (activeUI) {
				activeUI->SetBounds(manager->GetRootElement().GetBounds());
				manager->GetRootElement().AddChild(activeUI.GetPointerOrNull());
			}
			manager->KeyPanic();
		}

		void ClientUI::MouseEvent(float x, float y) { manager->MouseEvent(x, y); }
		void ClientUI::WheelEvent(float x, float y) { manager->WheelEvent(x, y); }
		void ClientUI::KeyEvent(const std::string& key, bool down) { manager->KeyEvent(key, down); }
		void ClientUI::TextInputEvent(const std::string& ch) { manager->TextInputEvent(ch); }
		void ClientUI::TextEditingEvent(const std::string& ch, int start, int len) {
			manager->TextEditingEvent(ch, start, len);
		}

		bool ClientUI::AcceptsTextInput() { return manager->AcceptsTextInput(); }
		AABB2 ClientUI::GetTextInputRect() { return manager->GetTextInputRect(); }

		void ClientUI::RunFrame(float dt) {
			SPADES_MARK_FUNCTION();
			if (time < 0.0F)
				time = 0.0F;

			// The mode presentation asked for since the last frame: the
			// chat composer that may have asked is closed by now, so the
			// window stands once raised.
			if (modeIntroWanted) {
				modeIntroWanted = false;
				auto window = Handle<ModeIntroWindow>::New(
					activeUI.GetPointerOrNull(), this);
				window->Run();
			}

			manager->RunFrame(dt);
			if (activeUI) {
				if (peeking) {
					// the peek view has no mouse, so the UI cursor must stay hidden
					activeUI->Render();
				} else {
					manager->Render();
				}
			}

			time += std::min(dt, 0.05F);
		}

		void ClientUI::Closing() {}

		bool ClientUI::WantsClientToBeClosed() { return shouldExit; }
		bool ClientUI::NeedsInput() { return static_cast<bool>(activeUI) && !peeking; }

		void ClientUI::RecordChatLog(const std::string& formatted, Vector4 color) {
			// The log draws text alone, so the chat window's color and image bytes
			// would show up there as stray symbols.
			std::string msg = ChatWindow::StripFormatting(formatted);
			chatLogRecords.emplace_back(msg, color);
			chatLogWindow->Record(msg, color);
			if (chatPanel)
				chatPanel->Record(msg, color);
		}

		void ClientUI::ReloadScreens() {
			// A chat composer is open only while the player is typing; closing it is
			// better than leaving a misplaced one, and the partial message is not worth
			// carrying across a resize.
			CloseUI();
			// A window opened from the menu (preferences, a dialog) attaches beside
			// it on the root, so closing the menu leaves it behind with nothing to
			// return to. Drop everything still attached, as the main screen does.
			gui::ui::UIElement& root = manager->GetRootElement();
			while (!root.GetChildren().empty())
				root.RemoveChild(root.GetChildren()[0].GetPointerOrNull());

			// Rebuild through the constructors so the new layout is exactly what
			// entering the game at this extent would have produced. The menu is pure
			// chrome and comes back on next open; the log has to be replayed, since it
			// lives nowhere but in the window we just dropped.
			clientMenu = nullptr;
			chatLogWindow = Handle<ChatLogWindow>::New(this);
			for (const auto& record : chatLogRecords)
				chatLogWindow->Record(record.first, record.second);

			// Rebuilt by an interface scale change made from the preferences window:
			// bring it back where it was, so the change looks applied in place.
			if (preferenceState->reopenAfterRebuild) {
				EnterClientMenu();
				clientMenu->OpenSetup();
			}
		}

		bool ClientUI::IsChatEnabled() {
			return !helper->IsDemoMode() && helper->HasLocalPlayer();
		}

		void ClientUI::EnterClientMenu() {
			// Made again once the headset or the store comes or goes: their
			// buttons differ.
			if (!clientMenu || clientMenu->IsForVR() != helper->IsVRActive() ||
			    clientMenu->HasStore() !=
			      (client != nullptr && client->GetStoreState().received)) {
				clientMenu = Handle<ClientMenu>::New(this);
				clientMenu->SetBounds(manager->GetRootElement().GetBounds());
			}
			SetActiveUI(clientMenu.GetPointerOrNull());
		}

		void ClientUI::EnterSetup() {
			EnterClientMenu();
			if (clientMenu)
				clientMenu->OpenSetup();
		}

		void ClientUI::EnterMenuPage(const std::string& page) {
			EnterClientMenu();
			if (clientMenu)
				clientMenu->OpenPage(page);
		}

		void ClientUI::EnterTeamChatWindow() {
			Handle<ClientChatWindow> wnd =
			    Handle<ClientChatWindow>::New(this, true, ChatWindowMode::Docked);
			SetActiveUI(wnd.GetPointerOrNull());
			chatPanel = wnd.GetPointerOrNull();
			manager->SetActiveElement(wnd->field);
		}

		void ClientUI::OpenStoreWindow() {
			// The store page overlays the gameplay the way the pie menu does:
			// raised on the middle click by the core, and it restores whatever
			// stood under it when it closes.
			auto window =
				Handle<StoreWindow>::New(activeUI.GetPointerOrNull(), this);
			window->Run();
		}

		void ClientUI::OpenModeIntro() {
			// The mode presentation: raised once a match by the team
			// selection screen once the store is heard, and by the
			// chat command /tips. A pak without Store/intro.txt
			// raises nothing.
			if (ModeIntroWindow::ReadText().empty())
				return;
			// Asked for, not raised at once: /tips comes through the chat
			// composer, and its own closing resets the active UI after
			// the send, dropping a window raised in the middle of it.
			// RunFrame raises this the frame after.
			modeIntroWanted = true;
		}

		void ClientUI::EnterGlobalChatWindow() {
			Handle<ClientChatWindow> wnd =
			    Handle<ClientChatWindow>::New(this, false, ChatWindowMode::Docked);
			SetActiveUI(wnd.GetPointerOrNull());
			chatPanel = wnd.GetPointerOrNull();
			manager->SetActiveElement(wnd->field);
		}

		void ClientUI::EnterChatPeek() {
			if (peeking)
				return;
			Handle<ClientChatWindow> wnd =
			    Handle<ClientChatWindow>::New(this, false, ChatWindowMode::Peek);
			SetActiveUI(wnd.GetPointerOrNull());
			chatPanel = wnd.GetPointerOrNull();
			peeking = true;
		}

		void ClientUI::ExitChatPeek() {
			// another screen may have replaced the peek view in the meantime
			if (peeking)
				SetActiveUI(nullptr);
		}

		void ClientUI::EnterVRControlsWindow() {
			// Made each time: it opens on the slide for the controllers in use.
			vrControlsWindow = Handle<VRControlsWindow>::New(this);
			SetActiveUI(vrControlsWindow.GetPointerOrNull());
		}

		void ClientUI::EnterVRBindingsWindow() {
			vrBindingsWindow = Handle<VRBindingsWindow>::New(this);
			SetActiveUI(vrBindingsWindow.GetPointerOrNull());
		}

		void ClientUI::EnterChatLogWindow() {
			chatLogWindow->UpdateState(IsChatEnabled());
			chatLogWindow->ScrollToEnd();
			SetActiveUI(chatLogWindow.GetPointerOrNull());
		}

		void ClientUI::CloseUI() { SetActiveUI(nullptr); }

		bool ClientUI::IsIgnored(const std::string& key) {
			return !ignoreInput.empty() && EqualsIgnoringCase(ignoreInput, key);
		}
		void ClientUI::SetIgnored(const std::string& key) { ignoreInput = key; }
	} // namespace client
} // namespace spades
