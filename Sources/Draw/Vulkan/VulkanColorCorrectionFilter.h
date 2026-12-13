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

#include <vector>
#include <vulkan/vulkan.h>
#include "VulkanFramesInFlight.h"
#include "VulkanPostProcessFilter.h"
#include <Core/Math.h>

namespace spades {
	namespace draw {

		// Color correction filter (Vulkan port of GLColorCorrectionFilter).
		//
		// A fullscreen pass that applies:
		//   - sharpening (r_sharpen), reversing a blur whose horizontal half is
		//     a pass of its own, as GL's
		//   - white-balance tint (cancels fog colour cast)
		//   - saturation desaturation toward gray
		//   - ACES filmic tonemap (the actual HDR compression)
		//   - smoothstep enhancement
		//
		// Tint and saturation are recomputed every frame from the fog colour,
		// eased towards the scene's as GL eases it, and the r_saturation cvar,
		// matching GLRenderer's.
		//
		// Call Filter(cmd, input, output). input must be in
		// SHADER_READ_ONLY_OPTIMAL; output ends up in SHADER_READ_ONLY_OPTIMAL.

		class VulkanColorCorrectionFilter : public VulkanPostProcessFilter {

			VkFormat colorFormat;
			VkSampler linearSampler;

			VkRenderPass ppRenderPass;
			VkDescriptorSetLayout singleSamplerDSL; // the blur's input
			VkDescriptorSetLayout dualSamplerDSL;   // the input and its blur
			VkPipelineLayout layout;
			VkPipeline pipeline;
			VkPipelineLayout blurLayout;
			VkPipeline blurPipeline;
			// Multiview twins (both eyes in one pass), made only in multiview.
			VkRenderPass ppRenderPassMV = VK_NULL_HANDLE;
			VkPipeline pipelineMV = VK_NULL_HANDLE;

			// The fog colour the tint is worked out from, eased towards the scene's a
			// little every frame as GL does; negative until the first frame
			Vector3 smoothedFogColor{-1.0F, -1.0F, -1.0F};

			// The grade inside the scene pass (GradeInPass): its pipeline, made for
			// the scene pass's second subpass, and the input attachment it reads,
			// made again when the scene's targets are
			VkDescriptorSetLayout inPassDSL = VK_NULL_HANDLE;
			VkPipelineLayout inPassLayout = VK_NULL_HANDLE;
			VkPipeline inPassPipeline = VK_NULL_HANDLE;
			VkDescriptorPool inPassPool = VK_NULL_HANDLE;
			VkDescriptorSet inPassSet = VK_NULL_HANDLE;
			VkRenderPass inPassMadeFor = VK_NULL_HANDLE;
			VkImageView inPassView = VK_NULL_HANDLE;
			uint32_t inPassGeneration = 0xFFFFFFFFu;
			// The frame slot the fog colour was last eased in, so a frame with
			// two scene passes eases it once
			int easedInSlot = -1;

			static constexpr int MAX_FRAME_SLOTS = MaxFrameSlots;
			VkDescriptorPool perFrameDescPool[MAX_FRAME_SLOTS];
			std::vector<VkFramebuffer> perFrameFramebuffers[MAX_FRAME_SLOTS];

			void InitRenderPass();
			void InitDescriptorSetLayout();
			void InitPipeline();
			void InitDescriptorPools();

			VkShaderModule LoadSPIRV(const char* path);

			VkFramebuffer MakeFramebuffer(VulkanImage* image, int frameSlot, VkRenderPass pass);
			VkDescriptorSet BindTexture(int frameSlot, VkImageView view);
			VkDescriptorSet BindTextures(int frameSlot, VkImageView view, VkImageView blurred);

			/** A full-screen pipeline drawing `fragmentShader` with `pipelineLayout` */
			VkPipeline BuildPipeline(const char* fragmentShader, VkPipelineLayout pipelineLayout,
			                         VkRenderPass renderPass = VK_NULL_HANDLE,
			                         VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT,
			                         uint32_t subpass = 0);

			/** The tint, the enhancement, the saturation and HDR for this frame,
			 * into the first two vec4s of `out`, easing the tint's fog colour */
			void ComputeGrade(float out[8], bool ease);

			void CreatePipeline() override {}
			void CreateRenderPass() override {}

		public:
			VulkanColorCorrectionFilter(VulkanRenderer& renderer);
			~VulkanColorCorrectionFilter();

			void Filter(VkCommandBuffer cmd,
			            VulkanImage* input, VulkanImage* output) override;

			bool SupportsLayers() const override { return pipelineMV != VK_NULL_HANDLE; }

			/** The grade drawn in the scene pass's second subpass, which the
			 * framebuffer manager makes when the eyes go straight into the
			 * headset's images (GradesInPass): `pass` is that render pass, begun
			 * and moved on to its second subpass, `sceneColor` the multisampled
			 * colour its first one drew. */
			void GradeInPass(VkCommandBuffer cmd, VkRenderPass pass, VkImageView sceneColor,
			                 VkSampleCountFlagBits samples, uint32_t width, uint32_t height,
			                 uint32_t generation);
		};

	} // namespace draw
} // namespace spades
