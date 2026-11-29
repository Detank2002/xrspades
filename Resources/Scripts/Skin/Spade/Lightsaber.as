/*
 Copyright (c) 2013 yvt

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

 namespace spades {
	class ViewSpadeSaberSkin : IToolSkin, IViewToolSkin, ISpadeSkin {
		private float sprintState;
		private float raiseState;
		private Vector3 teamColor;
		private Matrix4 eyeMatrix;
		private Vector3 swing;
		private Vector3 leftHand;
		private Vector3 rightHand;
		private SpadeActionType actionType;
		private float actionProgress;
		private float sprintStateSmooth;

		float SprintState { set { sprintState = value; } }
		float RaiseState { set { raiseState = value; } }
		Vector3 TeamColor { set { teamColor = value; } }
		bool IsMuted { set {} } // nothing to do
		Matrix4 EyeMatrix { set { eyeMatrix = value; } }
		Vector3 Swing { set { swing = value; } }
		Vector3 LeftHandPosition { get { return leftHand; } }
		Vector3 RightHandPosition { get { return rightHand; } }
		SpadeActionType ActionType { set { actionType = value; } }
		float ActionProgress { set { actionProgress = value; } }

		private Renderer@ renderer;
		private AudioDevice@ audioDevice;
		private Model@ model;
		private Image@ sightImage;
		private Image@ ballImage;

		private float currentTime;
		
		protected ConfigItem cg_viewWeaponX("cg_viewWeaponX");
		protected ConfigItem cg_viewWeaponY("cg_viewWeaponY");
		protected ConfigItem cg_viewWeaponZ("cg_viewWeaponZ");
		protected ConfigItem cg_viewWeaponSide("cg_viewWeaponSide");
		
		protected ConfigItem gg1("gg1", "1");
		protected ConfigItem gg2("gg2", "1");
		protected ConfigItem gg3("gg3", "1");
		protected ConfigItem gg4("gg4", "1");
		protected ConfigItem gg5("gg5", "1");
		protected ConfigItem gg6("gg6", "1");
		protected ConfigItem gg7("gg7", "1");
		protected ConfigItem gg8("gg8", "0");
		protected ConfigItem gg9("gg9", "0");

		// ---- Bash: diagonal slash tunables ---------------------------------
		// View frame: x = left, y = forward, z = down. The blade rotates
		// around the forward axis (yaw): + tips the blade lower-right,
		// - tips it upper-left. Own clock (cf. Bastard sword): the
		// engine's action is too short to read the motion, so the cut
		// and the recovery run on OUR timer, in seconds.
		private float slashCutTime = 0.30F;      // seconds: the cut itself
		private float slashRecoverTime = 0.50F;  // seconds: glide back to idle
		private float slashStartYaw = 2.2F;   // start stance (POSITION DEPART): tip lower-right
		private float slashEndYaw = -1.0F;    // end of the cut: tip upper-left
		// Grip path: cocked lower-right, then sweeps left, rises and
		// pushes forward (the "swing vers l'avant") into the cut.
		private Vector3 slashStartMove = Vector3(-0.30F, 0.0F, 0.15F);
		private Vector3 slashEndMove = Vector3(0.30F, 0.35F, -0.20F);

		// ---- Action stance pitch ---------------------------------------------
		// Blade pitch while an action plays (slash, dig): 0 = straight
		// up, 0.7854 = 45 deg up-forward. At idle the blade blends back
		// to vertical (90 deg), cf. tiltBlend.
		private float actionTilt = 0.7854F;
		// 0 = idle (vertical blade), 1 = full action stance; chased in
		// Update (~0.1 s) so the stance eases in and out.
		private float tiltBlend = 0.0F;

		// ---- Blade glow --------------------------------------------------------
		// Beam girth of the innermost glow layer, same length as before
		// (the stock value was 0.03).
		private float bladeBaseThickness = 0.05F;
		// Seconds for the full color loop: blue -> red -> green ->
		// violet -> blue, eased between the keys.
		private float colorCycleTime = 8.0F;

		// ---- Saber throw (right click = Dig) ----------------------------
		// Cf. Jedi Academy Force Saber Throw: arm windup, the saber
		// launches FLAT and spins around the vertical axis out to its
		// range, hangs there spinning, then flies back into the hand.
		private float throwWindupTime = 0.15F;   // quick windup, the saber leaves
		                                          // as the engine's first block breaks
		private float throwOutTime = 0.45F;      // flight out
		private float throwHoverTime = 0.35F;    // spinning at range
		private float throwBackTime = 0.45F;     // flight back
		private float throwCatchTime = 0.30F;    // settle into the grip
		private float throwWindupAngle = 0.7F;   // rad, blade tips back
		private float throwRange = 6.0F;         // Jedi arc: full range in front
		private float throwRise = 0.35F;          // arc apex height above the hand
		private float throwFlatAngle = 1.5708F;   // blade horizontal in flight
		private float throwSpinSpeed = 14.0F;    // rad/s rotor spin

		// slash playback state (new bash = actionProgress jumping back
		// toward 1: the engine chains bashes with no gap when held)
		private float slashClock = 9999.0F;   // seconds since the cut started
		private bool slashPlaying = false;
		private bool bashWasActive = false;
		private float lastBashProgress = 1.0F;

		// throw playback state
		private float throwClock = 9999.0F;   // seconds since the windup started
		private bool throwPlaying = false;
		private bool digWasActive = false;
		// end of the hover phase on the throw clock: pushed forward every
		// frame the player keeps holding the right button
		private float throwHoverEnd = 9999.0F;
		// seconds since the dig button was last seen held (grace clock)
		private float digHoldClock = 9999.0F;
		// clicks buffered while another animation is playing, so quick
		// left-right chains are never dropped
		private bool throwQueued = false;
		private bool slashQueued = false;
		// per-frame flight state (set in the throw branch, read at the draw)
		private bool throwFlying = false;
		private float throwFlightQ = 0.0F;   // 0 = in hand, 1 = at hover range
		private float throwWheelAngle = 0.0F;   // wheel spin around the lateral axis
		
		ViewSpadeSaberSkin(Renderer@ r, AudioDevice@ dev) {
			@renderer = r;
			@audioDevice = dev;
			@model = renderer.RegisterModel("WeaponMods/SpadeLvl3/Models/Weapons/Spade/Spade.kv6");
			@sightImage = renderer.RegisterImage("Gfx/Sight.tga");
			@ballImage = renderer.RegisterImage("Gfx/Ball.png");
			
			currentTime = 0.0F;
		}

		void Update(float dt) {
			 currentTime += dt;
		
			float sprintStateSS = sprintState * sprintState;
			if (sprintStateSS > sprintStateSmooth)
				sprintStateSmooth = Mix(sprintStateSmooth, sprintStateSS, 1.0F - pow(0.001F, dt));
			else
				sprintStateSmooth = sprintStateSS;

			// ---- bash slash: own clock (engine action too short) ------
			bool bashActive = (actionType == spades::SpadeActionType::Bash);
			if (bashActive) {
				bool newBash = (not bashWasActive)
					or (actionProgress > lastBashProgress + 0.3F);
				// no slash while the saber is away on a throw: queue it
				// instead, it starts as soon as the saber is back in hand
				if (newBash) {
					if (throwPlaying) {
						slashQueued = true;
					} else {
						slashClock = 0.0F;
						slashPlaying = true;
					}
				}
			}
			lastBashProgress = actionProgress;
			bashWasActive = bashActive;
			if (slashPlaying) {
				slashClock += dt;
				if (slashClock > slashCutTime + slashRecoverTime) {
					slashPlaying = false;
					// a right click landed mid-slash: the throw launches
					// right as the recover ends, nothing is dropped
					if (throwQueued) {
						throwQueued = false;
						throwClock = 0.0F;
						throwPlaying = true;
						throwHoverEnd = throwWindupTime + throwOutTime
							+ throwHoverTime;
					}
				}
			}

			// ---- saber throw: right click (Dig) launches it ---------
			// One throw per press: re-throw only once the saber is back
			// in hand, and never during a slash.
			bool digActive = (actionType == spades::SpadeActionType::DigStart
				or actionType == spades::SpadeActionType::Dig);
			if (digActive)
				digHoldClock = 0.0F;
			else
				digHoldClock += dt;
			if (digActive and (not digWasActive) and (not throwPlaying)) {
				if (slashPlaying) {
					// left-right chain too fast: buffer the throw, it
					// will launch when the slash recovers
					throwQueued = true;
				} else {
					throwClock = 0.0F;
					throwPlaying = true;
					throwHoverEnd = throwWindupTime + throwOutTime
						+ throwHoverTime;
				}
			}
			digWasActive = digActive;
			if (throwPlaying) {
				throwClock += dt;
				// HOLD = keep the saber spinning at range: the engine digs
				// continuously, so the rotor matches while the button is
				// down. A 0.15 s grace absorbs the engine's micro-gaps
				// between chained dig actions; after a real release the
				// hover ends 0.10 s later.
				float oEnd = throwWindupTime + throwOutTime;
				if (digHoldClock < 0.15F
					and throwClock > oEnd and throwClock < throwHoverEnd)
					throwHoverEnd = throwClock + 0.10F;
				float throwTotal = throwHoverEnd
					+ throwBackTime + throwCatchTime;
				if (throwClock > throwTotal) {
					throwPlaying = false;
					// still holding right as the catch ends: the engine
					// is still digging, chain a fresh throw
					if (digActive) {
						throwClock = 0.0F;
						throwPlaying = true;
						throwHoverEnd = throwWindupTime + throwOutTime
							+ throwHoverTime;
					} else if (slashQueued) {
						// a left click landed mid-flight: the slash
						// starts the moment the saber is caught
						slashQueued = false;
						slashClock = 0.0F;
						slashPlaying = true;
					}
				}
			}

			// ---- stance pitch: 45 deg in action, vertical at idle ----
			// (the throw owns its pitch, so only the slash tilts)
			bool tiltActive = slashPlaying;
			float tiltTarget = tiltActive ? 1.0F : 0.0F;
			float tiltStep = dt / 0.10F;
			if (tiltBlend < tiltTarget)
				tiltBlend = Min(tiltBlend + tiltStep, tiltTarget);
			else
				tiltBlend = Max(tiltBlend - tiltStep, tiltTarget);
		}

		// ---- Blade color cycle ------------------------------------------------
		// Keys of the loop, in order: blue, red, green, violet.
		Vector3 CycleKey(int i) {
			switch (i) {
			case 0: return Vector3(0.3F, 0.3F, 1.0F);    // blue
			case 1: return Vector3(1.0F, 0.3F, 0.3F);    // red
			case 2: return Vector3(0.3F, 1.0F, 0.3F);    // green
			default: return Vector3(0.75F, 0.3F, 1.0F);   // violet
			}
		}

		// Current loop color, eased between the keys by currentTime.
		Vector3 BladeCycleColor() {
			float ft = currentTime / colorCycleTime;
			ft = ft - float(int(ft));        // one loop, 0..1
			float seg = ft * 4.0F;
			int idx = int(seg);              // 0..3
			float pose = SmoothStep(seg - float(idx));
			int next = (idx + 1) % 4;
			return Mix(CycleKey(idx), CycleKey(next), pose);
		}

		void AddToScene() {
			Matrix4 mat = CreateScaleMatrix(0.033F);

			// stance pitch: 45 deg up-forward while an action plays, the
			// blade stands back up (vertical) when idle; eased by tiltBlend.
			mat = CreateRotateMatrix(Vector3(1, 0, 0), actionTilt * tiltBlend) * mat;
			
			float weapSide = Clamp(cg_viewWeaponSide.FloatValue, -1.0F, 1.0F);
			bool leftHanded = weapSide < 0.0F;

			if (sprintStateSmooth > 0.0F or raiseState < 1.0F) {
				float per = Max(sprintStateSmooth, 1.0F - raiseState);
				mat = CreateRotateMatrix(Vector3(0.0F, -5.0F, 0.0F), per * 1.3F) * mat;
				mat = CreateTranslateMatrix(Vector3(0.0F, 0.0F, 0.5F) * per) * mat;
			}
			mat = CreateTranslateMatrix(0.0F, (1.0F - raiseState) * -0.3F, 0.0F) * mat;

			if (slashPlaying) {
				// Diagonal slash (cf. Bastard sword): the blade ROTATES
				// from the lower-right start stance up to upper-left
				// (yaw around the forward axis) while the grip travels
				// the same diagonal, with a forward push at the cut.
				// Own clock: keeps playing after the engine's short
				// action ends, so the recovery reads as one smooth move.
				float yaw = 0.0F;
				Vector3 move = Vector3(0.0F, 0.0F, 0.0F);
				if (slashClock < slashCutTime) {
					// the cut: one eased diagonal sweep
					float pose = SmoothStep(slashClock / slashCutTime);
					yaw = Mix(slashStartYaw, slashEndYaw, pose);
					move = Mix(slashStartMove, slashEndMove, pose);
				} else {
					// recovery: glide back to the idle stance
					float pose = SmoothStep((slashClock - slashCutTime)
						/ slashRecoverTime);
					yaw = slashEndYaw * (1.0F - pose);
					move = slashEndMove * (1.0F - pose);
				}
				mat = CreateRotateMatrix(Vector3(0, 1, 0), yaw) * mat;
				mat = CreateTranslateMatrix(move) * mat;
			} else if (throwPlaying) {
				// SABER THROW (cf. Jedi Academy Force Saber Throw).
				// Runs on our own clock: the engine's dig action is far
				// shorter than the flight, and the render must outlive it.
				// The flight transforms wrap the FINAL draw matrix (cf.
				// the draw block below), so the hands stay on the arm
				// pose while the saber is away.
				float t = throwClock;
				float wEnd = throwWindupTime;
				float oEnd = wEnd + throwOutTime;
				// throwHoverEnd grows while the button is held, so the
				// hover lasts exactly as long as the player digs
				float hEnd = throwHoverEnd;
				float bEnd = hEnd + throwBackTime;
				throwFlying = false;
				throwFlightQ = 0.0F;
				if (t < wEnd) {
					// windup: arm pulls back, blade tips FORWARD
					float p = SmoothStep(t / wEnd);
					mat = CreateRotateMatrix(Vector3(1, 0, 0), throwWindupAngle * p) * mat;
					mat = CreateTranslateMatrix(0.0F, -0.15F * p, 0.0F) * mat;
				} else if (t < bEnd) {
					// released: arm snaps forward, saber flies
					float p = SmoothStep(Min((t - wEnd) / 0.10F, 1.0F));
					mat = CreateRotateMatrix(Vector3(1, 0, 0), Mix(throwWindupAngle, 0.25F, p)) * mat;
					mat = CreateTranslateMatrix(0.0F, Mix(-0.15F, 0.20F, p), 0.0F) * mat;
					throwFlying = true;
					// vertical wheel: the blade spins around the LATERAL
					// (horizontal) axis, sweeping the vertical plane, like a
					// saber thrown end over end. One rotation around X: the
					// flat offset tips the blade forward at release, then
					// the spin takes over.
					throwWheelAngle = throwFlatAngle + throwSpinSpeed * (t - wEnd);
					float q;
					if (t < oEnd) {
						// flight out
						q = SmoothStep((t - wEnd) / throwOutTime);
					} else if (t < hEnd) {
						// hovering, wheeling at range
						q = 1.0F;
					} else {
						// flight back
						float bp = SmoothStep((t - hEnd) / throwBackTime);
						q = 1.0F - bp;
						// land the wheel on a whole turn so the blade
						// meets the hand UPRIGHT: no snap at the catch
						float a0 = throwFlatAngle
							+ throwSpinSpeed * (hEnd - wEnd);
						int turn = int(a0 / 6.2832F) + 1;
						float whole = 6.2832F * float(turn);
						throwWheelAngle = Mix(a0, whole, bp);
					}
					throwFlightQ = q;
				} else {
					// caught: settle back into the guard stance
					float p = SmoothStep((t - bEnd) / throwCatchTime);
					mat = CreateRotateMatrix(Vector3(1, 0, 0), 0.25F * (1.0F - p)) * mat;
					mat = CreateTranslateMatrix(0.0F, 0.20F * (1.0F - p), 0.05F * (1.0F - p)) * mat;
				}
			}
			
			// add weapon offset
			Vector3 trans(0.0F, 0.0F, 0.0F);
			trans += Vector3(-0.4F, 1.0F, 0.15F);

			// manual adjustment
			trans.x += cg_viewWeaponX.FloatValue;
			trans.y += cg_viewWeaponY.FloatValue;
			trans.z += cg_viewWeaponZ.FloatValue;
			trans.x *= abs(weapSide);

			// add weapon sway
			// our bash slash already carries the strike motion; the
			// engine's own bash vector would double it during the cut.
			// Same while the saber is away on a throw: the flight has
			// its own motion, sway on a flying saber looks wrong.
			if (not (slashPlaying or throwPlaying
				or actionType == spades::SpadeActionType::Bash))
				trans += swing;

			mat = CreateTranslateMatrix(trans) * mat;
			
			// mirror geometry when left-handed
			if (leftHanded)
				mat = CreateScaleMatrix(Vector3(-1.0F, 1.0F, 1.0F)) * mat;

			// hands offset
			leftHand = Vector3(0.0F, 0.0F, 0.0F);
			rightHand = mat * Vector3(-1.0F, -0.5F, 10.0F);

			ModelRenderParam param;
			Matrix4 drawMat = eyeMatrix * mat;
			if (throwFlying) {
				// In flight the saber pivots around its GRIP. T(-pivot)
				// undoes the hand offset carried inside mat, so the wheel
				// rotation acts in the saber's own frame, around the grip;
				// then T(pivot+offset) places the grip in flight. The
				// offset cancels pivot.x, so at q=1 the wheel spins dead
				// ahead on the view axis, and z rides the Jedi arc: the
				// saber rises throwRise at apex. No depth hack while away, so walls
				// can hide the flying saber; the hands stay on the arm pose.
				param.depthHack = false;
				Vector3 pivot = trans;
				if (leftHanded)
					pivot = Vector3(-trans.x, trans.y, trans.z);
				Vector3 offset = Vector3(-pivot.x * throwFlightQ,
					throwRange * throwFlightQ, -throwRise * throwFlightQ);
				drawMat = eyeMatrix
					* CreateTranslateMatrix(pivot + offset)
					* CreateRotateMatrix(Vector3(1.0F, 0.0F, 0.0F), throwWheelAngle)
					* CreateTranslateMatrix(-pivot)
					* mat;
			} else {
				param.depthHack = true;
			}
			param.matrix = drawMat;
			renderer.AddModel(model, param);
		
			Vector3 hue = BladeCycleColor();
			Vector4 baseColor = Vector4(hue.x, hue.y, hue.z, 0.0F);
			// cycles blue -> red -> green -> violet -> blue over
			// colorCycleTime seconds, eased between the keys
			
			Vector3 p1 = param.matrix * Vector3(0, 0, 2.0F);
			Vector3 p2 = param.matrix * Vector3(0, 0, -30.0F);
			
			if (raiseState < 1.0F) {
				float per = (1.0F - raiseState) * 5.0F;
				p2 = param.matrix * Vector3(0, 0, -20.0F * (1.0F - per));
			}
		
			DynamicLightParam light;
			light.origin = p1;
			light.point2 = p2;
			light.color = Vector3(baseColor.x, baseColor.y, baseColor.z);
			light.color = light.color * GetRandom(0.7F, 1.0F);
			light.useLensFlare = true;
			light.radius = 3.0F;
			light.type = spades::DynamicLightType::Linear;
			renderer.AddLight(light);
			
			for (int i = 0; i < 4; ++i) {
				float thickness = bladeBaseThickness * pow(2.0F, i) + GetRandom(0.0F, 0.01F);
				float intensity = (1.0F - (i * 0.2F)) + GetRandom(0.0F, 0.05F);
				renderer.Color = baseColor * intensity;
				renderer.AddLongSprite(ballImage, p1, p2, thickness);
			}
		}

		void Draw2D() {
			renderer.ColorNP = Vector4(1.0F, 1.0F, 1.0F, 1.0F);
			renderer.DrawImage(sightImage,
				Vector2((renderer.ScreenWidth - sightImage.Width) * 0.5F,
						(renderer.ScreenHeight - sightImage.Height) * 0.5F));
		}
	}
}