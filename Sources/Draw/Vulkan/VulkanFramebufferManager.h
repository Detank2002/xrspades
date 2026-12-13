/*
 Copyright (c) 2013 Fran6nd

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

#include <memory>
#include <vector>
#include <vulkan/vulkan.h>
#include <Core/RefCountedObject.h>
#include <Core/Math.h>

namespace spades {
	namespace gui {
		class SDLVulkanDevice;
	}

	namespace draw {
		class VulkanSettings;
		class VulkanImage;
		class VulkanBuffer;

		class VulkanFramebufferManager {
			/** Copies `aspect` of `depth`, an attachment, into `sample`, an image
			 * sampled by fragment shaders and compute: R32F for the depth, R8_UINT for
			 * the stencil; `depth` stays an attachment */
			void CopyDepthForSampling(VkCommandBuffer commandBuffer, VulkanImage& depth,
			                          VkImageAspectFlagBits aspect, VulkanImage& sample);

		public:
			class BufferHandle {
				VulkanFramebufferManager *manager;
				size_t bufferIndex;
				bool valid;

			public:
				BufferHandle();
				BufferHandle(VulkanFramebufferManager *manager, size_t index);
				BufferHandle(const BufferHandle &);
				~BufferHandle();

				void operator=(const BufferHandle &);

				bool IsValid() const { return valid; }
				void Release();
				VkFramebuffer GetFramebuffer();
				Handle<VulkanImage> GetColorImage();
				Handle<VulkanImage> GetDepthImage();
				int GetWidth();
				int GetHeight();
				VkFormat GetColorFormat();

				VulkanFramebufferManager *GetManager() { return manager; }
			};

		private:
			Handle<gui::SDLVulkanDevice> device;

			struct Buffer {
				VkFramebuffer framebuffer;
				Handle<VulkanImage> colorImage;
				Handle<VulkanImage> depthImage;
				int refCount;
				int w, h;
				VkFormat colorFormat;
			};

			bool useHighPrec;
			bool useHdr;
			bool useSRGB;

			bool doingPostProcessing;

			int renderWidth;
			int renderHeight;

			VkFormat fbColorFormat;
			VkFormat fbDepthFormat;

			// MSAA sample count for the scene attachments (1 = MSAA off). When > 1
			// the scene renders to multisampled colour/depth and is resolved into the
			// single-sample *Resolve images below before post-processing.
			VkSampleCountFlagBits sampleCount;
			bool useMSAA;
			bool resolveInPass = false;
			// The scene's passes have a second subpass, which may grade the
			// colour before it is resolved (GradesInPass)
			bool gradeInPass = false;
			// Whether the 1x depth copies hold the depth as it is now: set by a
			// copy, cleared by `InvalidateDepthSamples`
			bool sceneDepthSampleCurrent = false;
			bool mirrorDepthSampleCurrent = false;

			// Main render framebuffer
			VkFramebuffer renderFramebuffer;
			Handle<VulkanImage> renderColorImage;
			Handle<VulkanImage> renderDepthImage;

			// Sampled copy of the scene depth (the 1x attachment has no SAMPLED usage)
			Handle<VulkanImage> sceneDepthSampleImage;
			// And of its stencil, at 1x
			Handle<VulkanImage> sceneStencilSampleImage;
			// The mirror's, at 1x with SSAO or r_water 3
			Handle<VulkanImage> mirrorDepthSampleImage;
			// What the copies into those pass through, at 1x
			Handle<VulkanBuffer> depthCopyBuffer;

			// Foveated rendering (vr_foveation): every scene render pass reads a
			// fragment density map. The headset's runtime makes the real ones, a
			// map for each of its eye images (the direct targets below); the
			// manager's own targets get this one, full density everywhere, a layer
			// an eye, whose contents go up on the first frame
			// (RecordDensityMapUpload). Null without foveation.
			Handle<VulkanImage> densityMapImage;
			Handle<VulkanBuffer> densityMapUpload;
			bool densityMapUploaded = false;
			/** `foveation` 1: full density everywhere; 2, the scope's: full
			 * inside the round lens of the first layer, the coarsest outside it
			 * and on all of the second (only the first is shown) */
			void CreateDensityMap(int foveation);

			// The headset's eye images the scene pass resolves straight into
			// (SetDirectTargets): each wrapped, with the runtime's density map's
			// view and the scene pass's framebuffer onto both
			struct DirectTarget {
				Handle<VulkanImage> color;
				VkImageView density = VK_NULL_HANDLE;
				VkFramebuffer framebuffer = VK_NULL_HANDLE;
			};
			std::vector<DirectTarget> directTargets;
			uint32_t directGeneration = 0;
			int directIndex = -1;
			void DestroyDirectTargets();

			// Single-sample resolve targets for the scene attachments. Only created
			// when useMSAA; the post-process chain and any code that *reads* the
			// finished scene samples these instead of the multisampled attachments
			// (which can't be linearly sampled). When MSAA is off these stay null and
			// GetResolved*Image() falls back to the render images.
			Handle<VulkanImage> renderColorResolveImage;
			Handle<VulkanImage> renderDepthResolveImage;
			Handle<VulkanImage> renderStencilResolveImage;

			// Mirror framebuffer for water reflections
			VkFramebuffer mirrorFramebuffer;
			Handle<VulkanImage> mirrorColorImage;
			Handle<VulkanImage> mirrorDepthImage;

			// Single-sample resolves of the mirror images, so the water shader can
			// sample reflections under MSAA (the mirror attachments are multisampled
			// for pipeline compatibility with the scene). Colour is R8/16-format like
			// the scene; depth is the R32F raw-depth convention. Only when useMSAA.
			Handle<VulkanImage> mirrorColorResolveImage;
			Handle<VulkanImage> mirrorDepthResolveImage;

			// Screen copy images for water refraction sampling
			// (can't sample from render targets during the water pass)
			Handle<VulkanImage> screenCopyColorImage;
			Handle<VulkanImage> screenCopyDepthImage;

			// Render pass used for all framebuffers
			uint32_t viewCount = 1;
			// Multiview: one eye's picture and depth, copied out for the post chain.
			Handle<VulkanImage> postColorImage;
			Handle<VulkanImage> postDepthImage;
			int extractedView = -1;

			VkRenderPass renderPass;
			// The scene pass continuing what is in its targets: colour, depth and
			// stencil loaded from where the scene's pass left them. Compatible with
			// renderPass, so every scene pipeline draws in it.
			VkRenderPass continueRenderPass;
			// The mirror's depth pre-pass, and its lit pass, clearing or continuing
			// that: the scene pass and its continue pass loading and storing only
			// what is read. Its stencil never is (the x-ray reveal is the main
			// view's), its depth after the lit pass only by the water's depth-aware
			// reflections (r_water 3).
			VkRenderPass mirrorPrepassRenderPass;
			VkRenderPass mirrorRenderPass;
			VkRenderPass mirrorContinueRenderPass;
			VkRenderPass spriteRenderPass; // Color-only render pass for soft sprite rendering
			VkFramebuffer spriteFramebuffer;

			std::vector<Buffer> buffers;

			void CreateRenderPass(bool mirrorDepthRead);

		public:
			/** The format the scene's stencil is sampled in, copied or resolved */
			static constexpr VkFormat kSampledStencilFormat = VK_FORMAT_R8_UINT;

			/** Makes the targets, sized and formatted from the renderer's latched
			 * `settings`. `viewCount` 2: multiview (vr_multiview). The scene's
			 * targets get a layer per eye and its render passes draw both at once;
			 * after the scene, ExtractView copies one eye out into single-layer
			 * images for the post-process chain. */
			VulkanFramebufferManager(Handle<gui::SDLVulkanDevice> device, VulkanSettings& settings,
			                         int renderWidth, int renderHeight, int viewCount = 1,
			                         int foveation = 0, bool resolveInPass = false,
			                         VkFormat colorFormat = VK_FORMAT_UNDEFINED);
			~VulkanFramebufferManager();

			/** Sets up for scene rendering. */
			void PrepareSceneRendering(VkCommandBuffer commandBuffer);

			BufferHandle PrepareForWaterRendering(VkCommandBuffer commandBuffer);
			BufferHandle StartPostProcessing();

			void MakeSureAllBuffersReleased();

			// Raw scene attachments (multisampled when useMSAA). Used as render-pass
			// attachments and for the scene-pass layout barriers — NOT for sampling.
			Handle<VulkanImage> GetDepthImage() { return renderDepthImage; }
			Handle<VulkanImage> GetColorImage() { return renderColorImage; }

			// Single-sample views of the finished scene for everything downstream
			// (post-process, water screen copy, framebuffer readback). Identical to
			// GetColorImage()/GetDepthImage() when MSAA is off.
			Handle<VulkanImage> GetResolvedColorImage() {
				if (extractedView >= 0)
					return postColorImage;
				if (directIndex >= 0)
					return directTargets[directIndex].color;
				return useMSAA ? renderColorResolveImage : renderColorImage;
			}

			/** The headset's eye images (two layers, the scene's colour format,
			 * each `width` x `height`), for the scene pass to resolve straight
			 * into, with the runtime's density map for each when foveated (the
			 * pass reads a density map, IsFoveated). Only where the pass resolves
			 * itself and the images are the targets' size; false otherwise, and
			 * there are none. `generation` tells a new set of images from the
			 * last (GetDirectTargetsGeneration). */
			bool SetDirectTargets(const std::vector<VkImage>& images,
			                      const std::vector<VkImage>& densityImages, uint32_t width,
			                      uint32_t height, uint32_t generation);
			bool HasDirectTargets() const { return !directTargets.empty(); }
			uint32_t GetDirectTargetsGeneration() const { return directGeneration; }
			/** This frame's scene into direct target `index` (GetRenderFramebuffer,
			 * GetResolvedColorImage), or -1 into the manager's own targets. */
			void SelectDirectTarget(int index) {
				directIndex = index >= 0 && index < static_cast<int>(directTargets.size()) ? index : -1;
			}
			int GetDirectTarget() const { return directIndex; }
			Handle<VulkanImage> GetResolvedDepthImage() {
				if (extractedView >= 0)
					return postDepthImage;
				return useMSAA ? renderDepthResolveImage : sceneDepthSampleImage;
			}
			/** The scene's stencil as a single-sample R8_UINT image, read in
			 * SHADER_READ_ONLY: its resolve under MSAA (VulkanDepthResolveFilter's
			 * ResolveStencil), its copy at 1x (`CopySceneStencilForSampling`). Holds
			 * the surface bits of VulkanSceneStencil.h once the scene is drawn. */
			Handle<VulkanImage> GetResolvedStencilImage() {
				return useMSAA ? renderStencilResolveImage : sceneStencilSampleImage;
			}
			/** The view of GetResolvedStencilImage a filter reads: under ExtractView,
			 * the extracted eye's layer alone. */
			VkImageView GetResolvedStencilView();
			int GetViewCount() const { return static_cast<int>(viewCount); }
			/** Multiview: copy eye `view`'s colour and sampled depth out of the
			 * layered scene, and answer GetResolved* with the copies until
			 * EndExtractedView. Both scene images must be in SHADER_READ_ONLY
			 * (they are after the scene's last pass); so are the copies after. */
			void ExtractView(VkCommandBuffer commandBuffer, int view, bool withColor = true);
			void EndExtractedView() { extractedView = -1; }
			bool IsMSAA() const { return useMSAA; }
			/** The scene pass resolves its colour itself and keeps no depth
			 * (VulkanRenderer::SceneResolvesInPass): there is no resolved depth or
			 * stencil, and ResolveScene only makes the pass's resolve visible. */
			bool ResolvesInPass() const { return resolveInPass; }
			/** Whether the scene's passes (the scene, its continue, the mirror's)
			 * have a second subpass, in which the colour correction can grade the
			 * multisampled colour on chip before the subpass resolves it: when the
			 * eyes can go straight into the headset's images, which no filter can
			 * follow. Every instance of these passes has to move on to it
			 * (vkCmdNextSubpass) before it ends; one that draws nothing there only
			 * resolves, as before. */
			bool GradesInPass() const { return gradeInPass; }
			/** Counts up each time the scene's targets are made (a handle's
			 * value may come back for a new object, so it cannot say this). */
			uint32_t GetTargetGeneration() const { return targetGeneration; }
			/** Tells the depth copies below the depth may have changed since they
			 * last ran (a new frame, or a draw writing depth after the pre-pass),
			 * so that each copies again; until then a repeated copy is skipped */
			void InvalidateDepthSamples();
			/** Foveation: puts the density map's contents into it, the first time.
			 * Called before the frame's first scene render pass. */
			void RecordDensityMapUpload(VkCommandBuffer commandBuffer);
			bool IsFoveated() const { return densityMapImage; }

			// Depth in/out: ATTACHMENT_OPTIMAL; copy ends SHADER_READ_ONLY. No-op under MSAA.
			void CopySceneDepthForSampling(VkCommandBuffer commandBuffer);
			/** The scene's stencil into its single-sample copy, as the depth above:
			 * once its last stamp is drawn, every time, since the depth's copy may
			 * be taken before the lit pass stamps it. No-op under MSAA. */
			void CopySceneStencilForSampling(VkCommandBuffer commandBuffer);
			/** The mirror's depth into its single-sample copy, at 1x with SSAO or
			 * r_water 3 */
			void CopyMirrorDepthForSampling(VkCommandBuffer commandBuffer);
			/** The mirror's depth sampled as the scene's (`GetResolvedDepthImage`): its
			 * resolve under MSAA, its copy at 1x; R32F, read in SHADER_READ_ONLY */
			Handle<VulkanImage> GetMirrorResolvedDepthImage() {
				return useMSAA ? mirrorDepthResolveImage : mirrorDepthSampleImage;
			}
			VkSampleCountFlagBits GetSampleCount() const { return sampleCount; }
		private:
			uint32_t targetGeneration = 0;
		public:

			// Resolves the multisampled scene colour into renderColorResolveImage
			// (single-sample), which the post-process chain then samples. No-op when
			// MSAA is off. Call once after all scene passes (main + water + sprites)
			// and before post-processing. `currentColorLayout` is the layout the
			// multisampled colour attachment is in at call time; the resolved image
			// is left in SHADER_READ_ONLY_OPTIMAL. Depth is resolved separately by
			// VulkanDepthResolveFilter.
			void ResolveScene(VkCommandBuffer commandBuffer, VkImageLayout currentColorLayout);

			VkFormat GetMainColorFormat() { return fbColorFormat; }
			VkRenderPass GetRenderPass() { return renderPass; }
			/** The scene pass continuing what is in its targets (`LOAD`): the
			 * water's, and the lit pass's after a depth pre-pass */
			VkRenderPass GetContinueRenderPass() { return continueRenderPass; }
			/** The mirror's depth pre-pass */
			VkRenderPass GetMirrorPrepassRenderPass() { return mirrorPrepassRenderPass; }
			/** The mirror's lit pass, after a depth pre-pass or not */
			VkRenderPass GetMirrorRenderPass(bool continuePrepass) {
				return continuePrepass ? mirrorContinueRenderPass : mirrorRenderPass;
			}
			VkRenderPass GetSpriteRenderPass() { return spriteRenderPass; }
			VkFramebuffer GetRenderFramebuffer() {
				return directIndex >= 0 ? directTargets[directIndex].framebuffer : renderFramebuffer;
			}
			VkFramebuffer GetSpriteFramebuffer() { return spriteFramebuffer; }

			/**
			 * Creates BufferHandle with a given size and format.
			 */
			BufferHandle CreateBufferHandle(int w = -1, int h = -1, bool alpha = false);

			/**
			 * Creates BufferHandle with a given size and format.
			 */
			BufferHandle CreateBufferHandle(int w, int h, VkFormat colorFormat);

			Handle<VulkanImage> GetMirrorColorImage() { return mirrorColorImage; }
			Handle<VulkanImage> GetMirrorDepthImage() { return mirrorDepthImage; }
			VkFramebuffer GetMirrorFramebuffer() { return mirrorFramebuffer; }

			// Resolves the multisampled mirror colour into mirrorColorResolveImage
			// for the water shader (r_water >= 2). No-op when MSAA is off. Mirror
			// depth is resolved by the renderer via VulkanDepthResolveFilter.
			// `currentColorLayout` is the mirror colour's layout at call time; the
			// resolve target ends in SHADER_READ_ONLY_OPTIMAL.
			void ResolveMirrorColor(VkCommandBuffer commandBuffer, VkImageLayout currentColorLayout);

			void CopySceneForWaterSampling(VkCommandBuffer commandBuffer);
			Handle<VulkanImage> GetScreenCopyColorImage() { return screenCopyColorImage; }
			Handle<VulkanImage> GetScreenCopyDepthImage() { return screenCopyDepthImage; }

			// Single-sample images the water shader samples. These hide MSAA: at 1x
			// they are the original copy targets; under MSAA they are the resolved
			// versions (refraction depth reuses the scene's resolved depth, since the
			// depth behind the water is the scene depth before the water pass).
			Handle<VulkanImage> GetWaterRefractionColorImage() { return screenCopyColorImage; }
			Handle<VulkanImage> GetWaterRefractionDepthImage() {
				return useMSAA ? renderDepthResolveImage : screenCopyDepthImage;
			}
			// The mirror the water reflects, at r_water >= 2 only: null below.
			Handle<VulkanImage> GetWaterMirrorColorImage() {
				return mirrorColorResolveImage ? mirrorColorResolveImage : mirrorColorImage;
			}
			// r_water >= 3 only: the mirror's depth resolved, or copied at 1x
			Handle<VulkanImage> GetWaterMirrorDepthImage() {
				return GetMirrorResolvedDepthImage();
			}
			Handle<VulkanImage> GetMirrorColorResolveImage() { return mirrorColorResolveImage; }
			Handle<VulkanImage> GetMirrorDepthResolveImage() { return mirrorDepthResolveImage; }
		};

		// Shorter name
		typedef VulkanFramebufferManager::BufferHandle VulkanColorBuffer;
	} // namespace draw
} // namespace spades
