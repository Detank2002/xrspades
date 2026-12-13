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

#include "VulkanFramebufferManager.h"
#include "VulkanSettings.h"
#include "VulkanImage.h"
#include "VulkanBuffer.h"
#include "VulkanSceneStencil.h"
#include <Gui/SDLVulkanDevice.h>
#include <Core/Debug.h>
#include <Core/Exception.h>
#include <Core/Settings.h>


namespace spades {
	namespace draw {

		VulkanFramebufferManager::VulkanFramebufferManager(Handle<gui::SDLVulkanDevice> dev,
		                                                   VulkanSettings& settings,
		                                                   int renderWidth, int renderHeight,
		                                                   int views, int foveation,
		                                                   bool inPassResolve, VkFormat colorFormat)
		    : device(dev),
		      doingPostProcessing(false),
		      renderWidth(renderWidth),
		      renderHeight(renderHeight),
		      renderFramebuffer(VK_NULL_HANDLE),
		      mirrorFramebuffer(VK_NULL_HANDLE),
		      renderPass(VK_NULL_HANDLE),
		      continueRenderPass(VK_NULL_HANDLE),
		      mirrorPrepassRenderPass(VK_NULL_HANDLE),
		      mirrorRenderPass(VK_NULL_HANDLE),
		      mirrorContinueRenderPass(VK_NULL_HANDLE),
		      spriteRenderPass(VK_NULL_HANDLE),
		      spriteFramebuffer(VK_NULL_HANDLE) {
			SPADES_MARK_FUNCTION();

			SPLog("Initializing Vulkan framebuffer manager");

			useHighPrec = (bool)(int)settings.r_highPrec;
			useHdr = (bool)(int)settings.r_hdr;
			useSRGB = (bool)(int)settings.r_srgb;

			// MSAA sample count for the scene attachments, resolved (and clamped to
			// hardware support) once at device creation. > 1 enables the multisample
			// scene + resolve path; 1 keeps the original single-sample path.
			sampleCount = device->GetSampleCount();
			viewCount = views >= 2 ? 2U : 1U;
			useMSAA = sampleCount > VK_SAMPLE_COUNT_1_BIT;
			resolveInPass = inPassResolve && useMSAA;
			// The headset's eye format given: the eyes may go straight into its
			// images, foveated, with no filter after the scene
			gradeInPass = resolveInPass && colorFormat != VK_FORMAT_UNDEFINED;

			// Determine color format
			if (colorFormat != VK_FORMAT_UNDEFINED) {
				// The headset's eye images', for the scene to resolve into them
				// (an sRGB one, which encodes the linear output as it is written)
				SPLog("Using the headset's eye format (%d)", static_cast<int>(colorFormat));
				fbColorFormat = colorFormat;
				useHighPrec = false;
			} else if (useSRGB) {
				SPLog("Using SRGB color format");
				fbColorFormat = VK_FORMAT_R8G8B8A8_SRGB;
				useHighPrec = false;
			} else if (useHdr) {
				SPLog("Using HDR color format");
				fbColorFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
			} else {
				// The lit shaders output linear color with no terminal gamma
				// encode; an 8-bit UNORM scene FB would band badly and (until
				// the final sRGB blit) sample ~2x too bright in filters that
				// assume linear precision. Prefer 10-bit linear whenever the
				// hardware allows, regardless of r_highPrec.
				VkFormatProperties colorProps;
				vkGetPhysicalDeviceFormatProperties(device->GetPhysicalDevice(),
				                                    VK_FORMAT_A2B10G10R10_UNORM_PACK32,
				                                    &colorProps);
				const VkFormatFeatureFlags needed =
				    VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
				    VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
				if ((colorProps.optimalTilingFeatures & needed) == needed) {
					SPLog(useHighPrec ? "Using high precision color format"
					                  : "Using high precision color format "
					                    "(auto: linear scene FB requires >8bpc)");
					fbColorFormat = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
				} else {
					SPLog("Using standard RGBA8 color format");
					fbColorFormat = VK_FORMAT_R8G8B8A8_UNORM;
				}
			}

			// The scene depth buffer must carry stencil: the x-ray pass reads a bit
			// the world stamps while the scene is drawn (see VulkanSceneStencil.h).
			//
			// D32_SFLOAT_S8_UINT comes first because its depth aspect is a plain
			// 32-bit float, which is what CopyDepthToSampleImage's DEPTH -> R32_SFLOAT
			// copy reinterprets. D24_UNORM_S8_UINT is the same 4 bytes per texel but a
			// 24-bit unorm, so that copy would hand every depth-reading filter a
			// garbage float; it is kept only as the fallback for hardware that has no
			// float depth-stencil format. Vulkan guarantees at least one of the two.
			{
				auto supportsDepthStencil = [&](VkFormat fmt) {
					VkFormatProperties props;
					vkGetPhysicalDeviceFormatProperties(device->GetPhysicalDevice(), fmt, &props);
					return (props.optimalTilingFeatures &
					        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
				};

				if (supportsDepthStencil(VK_FORMAT_D32_SFLOAT_S8_UINT)) {
					fbDepthFormat = VK_FORMAT_D32_SFLOAT_S8_UINT;
					SPLog("Using D32_SFLOAT_S8_UINT depth format");
				} else if (supportsDepthStencil(VK_FORMAT_D24_UNORM_S8_UINT)) {
					fbDepthFormat = VK_FORMAT_D24_UNORM_S8_UINT;
					SPLog("D32_SFLOAT_S8_UINT not supported, using D24_UNORM_S8_UINT depth format");
					SPLog("Warning: the depth -> R32_SFLOAT copy reinterprets bits, so on this "
					      "format every depth-reading filter gets garbage without MSAA");
				} else {
					SPRaise("No depth+stencil attachment format is supported by this device");
				}
			}

			CreateDensityMap(foveation);
			if (resolveInPass)
				SPLog("The scene pass resolves its colour itself and keeps no depth");
			CreateRenderPass((int)settings.r_water >= 3);

			// Create main render framebuffer
			SPLog("Creating main render framebuffer");
			targetGeneration++;
			renderColorImage = Handle<VulkanImage>::New(
			    device, renderWidth, renderHeight, fbColorFormat,
			    VK_IMAGE_TILING_OPTIMAL,
			    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
			        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
			        (gradeInPass ? VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT : 0),
			    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, sampleCount, viewCount);
			renderColorImage->CreateImageView(VK_IMAGE_ASPECT_COLOR_BIT);
			renderColorImage->CreateSampler(VK_FILTER_LINEAR, VK_FILTER_LINEAR,
			                                VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

			// No SAMPLED usage on the depth attachment at 1x: MoltenVK on Intel Macs
			// gives the scene encoder a nil Metal depth attachment when the depth
			// texture is renderable+sampled, silently disabling the depth test.
			// Consumers sample sceneDepthSampleImage instead. Under MSAA the
			// depth-resolve filter must sample the attachment, so SAMPLED stays.
			{
				VkImageUsageFlags depthUsage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
				                               VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
				if (useMSAA)
					depthUsage |= VK_IMAGE_USAGE_SAMPLED_BIT;
				renderDepthImage = Handle<VulkanImage>::New(
				    device, renderWidth, renderHeight, fbDepthFormat,
				    VK_IMAGE_TILING_OPTIMAL, depthUsage,
				    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, sampleCount, viewCount);
				renderDepthImage->CreateImageView(VK_IMAGE_ASPECT_DEPTH_BIT);
				// The framebuffer needs the stencil aspect too, and a sampled view
				// may carry only one aspect, so the attachment gets its own view.
				renderDepthImage->CreateAttachmentImageView();
				// The stencil resolve samples the other aspect
				if (useMSAA)
					renderDepthImage->CreateStencilImageView();
				renderDepthImage->CreateSampler(VK_FILTER_NEAREST, VK_FILTER_NEAREST,
				                                VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
			}

			if (!useMSAA) {
				// Store depth as R32_SFLOAT color image, NOT as D32_SFLOAT depth.
				// MoltenVK translates sampler2D to Metal's texture2d<float>, but
				// D32 depth textures require depth2d<float> — reading a D32 image
				// through sampler2D silently returns 0 on Metal. Using R32F as the
				// sample target (copied through `depthCopyBuffer`) lets all
				// post-processing shaders (Fog2, LensFlare scanner, etc.) read
				// depth as a plain float texture. The MSAA path already does this
				// via VulkanDepthResolveFilter → R32F color target.
				sceneDepthSampleImage = Handle<VulkanImage>::New(
				    device, renderWidth, renderHeight, VK_FORMAT_R32_SFLOAT,
				    VK_IMAGE_TILING_OPTIMAL,
				    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
				        VK_IMAGE_USAGE_TRANSFER_SRC_BIT, // ExtractView copies an eye out
				    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_SAMPLE_COUNT_1_BIT, viewCount);
				sceneDepthSampleImage->CreateImageView(VK_IMAGE_ASPECT_COLOR_BIT);
				sceneDepthSampleImage->CreateSampler(VK_FILTER_NEAREST, VK_FILTER_NEAREST,
				                                     VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

				// The scene's stencil, copied the same way: a stencil aspect is a byte
				// a texel in a buffer, which goes into an R8_UINT image as it is.
				sceneStencilSampleImage = Handle<VulkanImage>::New(
				    device, renderWidth, renderHeight, kSampledStencilFormat,
				    VK_IMAGE_TILING_OPTIMAL,
				    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
				    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_SAMPLE_COUNT_1_BIT, viewCount);
				sceneStencilSampleImage->CreateImageView(VK_IMAGE_ASPECT_COLOR_BIT);
				// An integer image is never filtered
				sceneStencilSampleImage->CreateSampler(VK_FILTER_NEAREST, VK_FILTER_NEAREST,
				                                       VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

				// Vulkan 1.0 copies an image's depth aspect into a buffer, and a buffer
				// into a colour image, but never one straight into the other
				// (VUID-vkCmdCopyImage-srcImage-01548): the copies go through this.
				// A depth aspect is 4 bytes a texel in a buffer; the mirror's depth,
				// the same size, and the scene's stencil, a byte a texel, share it.
				depthCopyBuffer = Handle<VulkanBuffer>::New(
				    device, (VkDeviceSize)renderWidth * (VkDeviceSize)renderHeight * 4 * viewCount,
				    VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
				    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
			}

			// Single-sample resolve targets sampled by the post-process chain. Color
			// is filled by vkCmdResolveImage; depth by a small depth-resolve pass
			// (see VulkanDepthResolveFilter). Only needed when multisampling.
			if (useMSAA) {
				renderColorResolveImage = Handle<VulkanImage>::New(
				    device, renderWidth, renderHeight, fbColorFormat,
				    VK_IMAGE_TILING_OPTIMAL,
				    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
				        VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
				        (resolveInPass ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0U),
				    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_SAMPLE_COUNT_1_BIT, viewCount);
				renderColorResolveImage->CreateImageView(VK_IMAGE_ASPECT_COLOR_BIT);
				renderColorResolveImage->CreateSampler(VK_FILTER_LINEAR, VK_FILTER_LINEAR,
				                                       VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

				// Resolved depth is stored as R32_SFLOAT *colour* (the raw sample-0
				// depth value), filled by VulkanDepthResolveFilter. Depth-reading
				// filters sample it as a normal sampler2D and read .r, exactly as they
				// do the real depth image at 1x — see DepthResolve.vk.fs.
				renderDepthResolveImage = Handle<VulkanImage>::New(
				    device, renderWidth, renderHeight, VK_FORMAT_R32_SFLOAT,
				    VK_IMAGE_TILING_OPTIMAL,
				    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
				        VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
				    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_SAMPLE_COUNT_1_BIT, viewCount);
				renderDepthResolveImage->CreateImageView(VK_IMAGE_ASPECT_COLOR_BIT);
				renderDepthResolveImage->CreateSampler(VK_FILTER_NEAREST, VK_FILTER_NEAREST,
				                                       VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

				// Resolved stencil, sample 0's as the depth's, filled by the same
				// filter (StencilResolve.vk.fs)
				renderStencilResolveImage = Handle<VulkanImage>::New(
				    device, renderWidth, renderHeight, kSampledStencilFormat,
				    VK_IMAGE_TILING_OPTIMAL,
				    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
				    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_SAMPLE_COUNT_1_BIT, viewCount);
				renderStencilResolveImage->CreateImageView(VK_IMAGE_ASPECT_COLOR_BIT);
				renderStencilResolveImage->CreateSampler(VK_FILTER_NEAREST, VK_FILTER_NEAREST,
				                                         VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
			}

			// Every scene pass's framebuffer has the density map last, when there is
			// one: after the pass's resolve, when it has one
			const VkImageView densityView =
			  densityMapImage ? densityMapImage->GetImageView() : VK_NULL_HANDLE;
			const uint32_t densityCount = densityMapImage ? 1 : 0;
			VkImageView attachments[4] = {renderColorImage->GetImageView(),
			                              renderDepthImage->GetAttachmentImageView()};
			uint32_t attachmentCount = 2;
			if (resolveInPass)
				attachments[attachmentCount++] = renderColorResolveImage->GetImageView();
			if (densityMapImage)
				attachments[attachmentCount++] = densityView;

			VkFramebufferCreateInfo fbInfo = {};
			fbInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
			fbInfo.renderPass = renderPass;
			fbInfo.attachmentCount = attachmentCount;
			fbInfo.pAttachments = attachments;
			fbInfo.width = renderWidth;
			fbInfo.height = renderHeight;
			fbInfo.layers = 1;

			VkDevice vkDevice = device->GetDevice();
			if (vkCreateFramebuffer(vkDevice, &fbInfo, nullptr, &renderFramebuffer) != VK_SUCCESS) {
				SPRaise("Failed to create Vulkan render framebuffer");
			}
			SPLog("Main render framebuffer created");

			// Create sprite framebuffer (color-only, for soft sprite rendering)
			{
				VkImageView spriteAttachments[] = {
				    renderColorImage->GetImageView(),
				    densityView
				};

				VkFramebufferCreateInfo spriteFbInfo = {};
				spriteFbInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
				spriteFbInfo.renderPass = spriteRenderPass;
				spriteFbInfo.attachmentCount = 1 + densityCount;
				spriteFbInfo.pAttachments = spriteAttachments;
				spriteFbInfo.width = renderWidth;
				spriteFbInfo.height = renderHeight;
				spriteFbInfo.layers = 1;

				if (vkCreateFramebuffer(vkDevice, &spriteFbInfo, nullptr, &spriteFramebuffer) != VK_SUCCESS) {
					SPRaise("Failed to create Vulkan sprite framebuffer");
				}
				SPLog("Sprite framebuffer created");
			}

			// The water's mirror, by the water's quality (`r_water`, fixed for the
			// session). At r_water >= 2 the reflected scene is drawn into targets
			// of the scene's sample count, as the scene pipelines draw it, and
			// resolved for the water shader under MSAA, depth too at r_water >= 3 or
			// for SSAO.
			// Below that the water reflects no scene, so there is no mirror.
			const int waterQuality = (int)settings.r_water;
			if (waterQuality >= 2) {
				SPLog("Creating mirror framebuffer for water reflections");
				mirrorColorImage = Handle<VulkanImage>::New(
				    device, renderWidth, renderHeight, fbColorFormat,
				    VK_IMAGE_TILING_OPTIMAL,
				    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
				        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
				    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, sampleCount, viewCount);
				mirrorColorImage->CreateImageView(VK_IMAGE_ASPECT_COLOR_BIT);
				mirrorColorImage->CreateSampler(VK_FILTER_LINEAR, VK_FILTER_LINEAR,
				                                VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

				// SAMPLED only under MSAA, where the depth-resolve filter reads it; at
				// 1x it is read through its copy, `mirrorDepthSampleImage`, for the
				// MoltenVK issue the scene's depth avoids (see `renderDepthImage`)
				VkImageUsageFlags mirrorDepthUsage =
				  VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
				if (useMSAA)
					mirrorDepthUsage |= VK_IMAGE_USAGE_SAMPLED_BIT;
				mirrorDepthImage = Handle<VulkanImage>::New(
				    device, renderWidth, renderHeight, fbDepthFormat,
				    VK_IMAGE_TILING_OPTIMAL, mirrorDepthUsage,
				    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, sampleCount, viewCount);
				mirrorDepthImage->CreateImageView(VK_IMAGE_ASPECT_DEPTH_BIT);
				mirrorDepthImage->CreateAttachmentImageView();
				mirrorDepthImage->CreateSampler(VK_FILTER_NEAREST, VK_FILTER_NEAREST,
				                                VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

				VkImageView mirrorAttachments[] = {
				    mirrorColorImage->GetImageView(),
				    mirrorDepthImage->GetAttachmentImageView(),
				    densityView
				};

				VkFramebufferCreateInfo mirrorFbInfo = {};
				mirrorFbInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
				mirrorFbInfo.renderPass = renderPass;
				mirrorFbInfo.attachmentCount = 2 + densityCount;
				mirrorFbInfo.pAttachments = mirrorAttachments;
				mirrorFbInfo.width = renderWidth;
				mirrorFbInfo.height = renderHeight;
				mirrorFbInfo.layers = 1;

				if (vkCreateFramebuffer(vkDevice, &mirrorFbInfo, nullptr, &mirrorFramebuffer) != VK_SUCCESS) {
					SPRaise("Failed to create Vulkan mirror framebuffer");
				}

				// At 1x the mirror's ambient occlusion and the water's depth-aware
				// reflections (r_water 3) read a copy of its depth, as the scene's
				// readers do (`sceneDepthSampleImage`)
				if (!useMSAA && ((int)settings.r_ssao != 0 || waterQuality >= 3)) {
					mirrorDepthSampleImage = Handle<VulkanImage>::New(
					    device, renderWidth, renderHeight, VK_FORMAT_R32_SFLOAT,
					    VK_IMAGE_TILING_OPTIMAL,
					    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
					    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_SAMPLE_COUNT_1_BIT, viewCount);
					mirrorDepthSampleImage->CreateImageView(VK_IMAGE_ASPECT_COLOR_BIT);
					mirrorDepthSampleImage->CreateSampler(VK_FILTER_NEAREST, VK_FILTER_NEAREST,
					                                      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
				}

				if (useMSAA) {
					// Single-sample resolves the water shader samples
					mirrorColorResolveImage = Handle<VulkanImage>::New(
					    device, renderWidth, renderHeight, fbColorFormat,
					    VK_IMAGE_TILING_OPTIMAL,
					    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
					    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_SAMPLE_COUNT_1_BIT, viewCount);
					mirrorColorResolveImage->CreateImageView(VK_IMAGE_ASPECT_COLOR_BIT);
					mirrorColorResolveImage->CreateSampler(VK_FILTER_LINEAR, VK_FILTER_LINEAR,
					                                       VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

					// Its depth for the depth-aware reflections (r_water 3) and the
					// mirror's screen-space ambient occlusion
					if (waterQuality >= 3 || (int)settings.r_ssao != 0) {
						mirrorDepthResolveImage = Handle<VulkanImage>::New(
						    device, renderWidth, renderHeight, VK_FORMAT_R32_SFLOAT,
						    VK_IMAGE_TILING_OPTIMAL,
						    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
						    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_SAMPLE_COUNT_1_BIT, viewCount);
						mirrorDepthResolveImage->CreateImageView(VK_IMAGE_ASPECT_COLOR_BIT);
						mirrorDepthResolveImage->CreateSampler(VK_FILTER_NEAREST, VK_FILTER_NEAREST,
						                                       VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
					}
				}
				SPLog("Mirror framebuffer created");
			}

			// The scene as the water sees it through itself (refraction), only with
			// water: the water draws into the scene, so it cannot sample it
			// directly. Under MSAA the depth behind the water is the scene's
			// resolved depth, so only the colour is copied then.
			if (waterQuality > 0) {
				SPLog("Creating screen copy images for water sampling");
				screenCopyColorImage = Handle<VulkanImage>::New(
				    device, renderWidth, renderHeight, fbColorFormat,
				    VK_IMAGE_TILING_OPTIMAL,
				    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
				    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_SAMPLE_COUNT_1_BIT, viewCount);
				screenCopyColorImage->CreateImageView(VK_IMAGE_ASPECT_COLOR_BIT);
				screenCopyColorImage->CreateSampler(VK_FILTER_LINEAR, VK_FILTER_LINEAR,
				                                    VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

				if (!useMSAA) {
					screenCopyDepthImage = Handle<VulkanImage>::New(
					    device, renderWidth, renderHeight, fbDepthFormat,
					    VK_IMAGE_TILING_OPTIMAL,
					    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
					    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_SAMPLE_COUNT_1_BIT, viewCount);
					screenCopyDepthImage->CreateImageView(VK_IMAGE_ASPECT_DEPTH_BIT);
					screenCopyDepthImage->CreateSampler(VK_FILTER_NEAREST, VK_FILTER_NEAREST,
					                                    VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
				}
			}

			if (viewCount > 1) {
				postColorImage = Handle<VulkanImage>::New(
				    device, renderWidth, renderHeight, fbColorFormat, VK_IMAGE_TILING_OPTIMAL,
				    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
				        VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
				    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
				postColorImage->CreateImageView(VK_IMAGE_ASPECT_COLOR_BIT);
				postColorImage->CreateSampler(VK_FILTER_LINEAR, VK_FILTER_LINEAR,
				                              VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, false);
				postDepthImage = Handle<VulkanImage>::New(
				    device, renderWidth, renderHeight, VK_FORMAT_R32_SFLOAT, VK_IMAGE_TILING_OPTIMAL,
				    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
				    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
				postDepthImage->CreateImageView(VK_IMAGE_ASPECT_COLOR_BIT);
				postDepthImage->CreateSampler(VK_FILTER_NEAREST, VK_FILTER_NEAREST,
				                              VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, false);
				SPLog("Multiview: scene targets have 2 layers, one per eye");
			}

			// Add main render buffer to managed buffers
			Buffer buf;
			buf.framebuffer = renderFramebuffer;
			buf.colorImage = renderColorImage;
			buf.depthImage = renderDepthImage;
			buf.refCount = 0;
			buf.w = renderWidth;
			buf.h = renderHeight;
			buf.colorFormat = fbColorFormat;
			buffers.push_back(buf);
		}

		VulkanFramebufferManager::~VulkanFramebufferManager() {
			SPADES_MARK_FUNCTION();
			VkDevice vkDevice = device->GetDevice();

			// Clean up managed buffers (except the first one which is the main render buffer)
			for (size_t i = 1; i < buffers.size(); i++) {
				if (buffers[i].framebuffer != VK_NULL_HANDLE) {
					vkDestroyFramebuffer(vkDevice, buffers[i].framebuffer, nullptr);
				}
			}

			if (renderFramebuffer != VK_NULL_HANDLE) {
				vkDestroyFramebuffer(vkDevice, renderFramebuffer, nullptr);
			}
			DestroyDirectTargets();

			if (mirrorFramebuffer != VK_NULL_HANDLE) {
				vkDestroyFramebuffer(vkDevice, mirrorFramebuffer, nullptr);
			}

			if (spriteFramebuffer != VK_NULL_HANDLE) {
				vkDestroyFramebuffer(vkDevice, spriteFramebuffer, nullptr);
			}

			if (renderPass != VK_NULL_HANDLE) {
				vkDestroyRenderPass(vkDevice, renderPass, nullptr);
			}

			if (continueRenderPass != VK_NULL_HANDLE) {
				vkDestroyRenderPass(vkDevice, continueRenderPass, nullptr);
			}

			for (VkRenderPass pass :
			     {mirrorPrepassRenderPass, mirrorRenderPass, mirrorContinueRenderPass})
				if (pass != VK_NULL_HANDLE)
					vkDestroyRenderPass(vkDevice, pass, nullptr);

			if (spriteRenderPass != VK_NULL_HANDLE) {
				vkDestroyRenderPass(vkDevice, spriteRenderPass, nullptr);
			}

			buffers.clear();
		}

		void VulkanFramebufferManager::CreateRenderPass(bool mirrorDepthRead) {
			SPADES_MARK_FUNCTION();

			VkAttachmentDescription colorAttachment = {};
			colorAttachment.format = fbColorFormat;
			colorAttachment.samples = sampleCount;
			colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
			colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
			colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
			colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
			colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			colorAttachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

			VkAttachmentDescription depthAttachment = {};
			depthAttachment.format = fbDepthFormat;
			depthAttachment.samples = sampleCount;
			depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
			depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
			// Stencil is the x-ray pass's "the world is the nearest surface here" mark
			// (VulkanSceneStencil.h). It is cleared to 0 with the rest of the scene and
			// has to survive to whichever later pass draws the reveal.
			depthAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
			depthAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
			depthAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			depthAttachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

			VkAttachmentReference colorAttachmentRef = {};
			colorAttachmentRef.attachment = 0;
			colorAttachmentRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

			VkAttachmentReference depthAttachmentRef = {};
			depthAttachmentRef.attachment = 1;
			depthAttachmentRef.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

			// Resolved in the pass (resolveInPass): on a tiled GPU each tile is
			// resolved on chip and written once at a quarter of the size, where a
			// stored multisampled image is written whole and then read back for
			// vkCmdResolveImage. Nothing reads the depth after it either, so the
			// multisampled colour and the depth are never stored at all.
			VkAttachmentDescription resolveAttachment = {};
			resolveAttachment.format = fbColorFormat;
			resolveAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
			resolveAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
			resolveAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
			resolveAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
			resolveAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
			resolveAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			resolveAttachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			VkAttachmentReference resolveAttachmentRef = {};
			resolveAttachmentRef.attachment = 2;
			resolveAttachmentRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			if (resolveInPass) {
				colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
				depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
				depthAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
			}

			VkSubpassDescription subpasses[2] = {};
			VkSubpassDescription& subpass = subpasses[0];
			subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
			subpass.colorAttachmentCount = 1;
			subpass.pColorAttachments = &colorAttachmentRef;
			subpass.pResolveAttachments = resolveInPass && !gradeInPass ? &resolveAttachmentRef : nullptr;
			subpass.pDepthStencilAttachment = &depthAttachmentRef;

			// The grade's (GradesInPass): the multisampled colour, both read (an
			// input attachment, on chip) and written back, then resolved into the
			// target as the first subpass did before
			VkAttachmentReference gradeColorRef = {0, VK_IMAGE_LAYOUT_GENERAL};
			VkSubpassDescription& gradeSubpass = subpasses[1];
			gradeSubpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
			gradeSubpass.inputAttachmentCount = 1;
			gradeSubpass.pInputAttachments = &gradeColorRef;
			gradeSubpass.colorAttachmentCount = 1;
			gradeSubpass.pColorAttachments = &gradeColorRef;
			gradeSubpass.pResolveAttachments = &resolveAttachmentRef;

			// This pass's attachments are reused every frame: the previous frame
			// wrote them via storeOp, post-process passes sampled them, and
			// barriers/blits moved them between layouts. The dependency has to
			// make all of those available, not just order execution against
			// them. A srcAccessMask of 0 orders the stages but leaves the prior
			// writes unavailable, which validation reports as WRITE_AFTER_WRITE
			// against this pass's own layout transition.
			VkSubpassDependency dependency = {};
			dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
			dependency.dstSubpass = 0;
			dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
			                          VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
			                          VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
			                          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
			                          VK_PIPELINE_STAGE_TRANSFER_BIT;
			dependency.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
			                           VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
			                           VK_ACCESS_SHADER_READ_BIT |
			                           VK_ACCESS_TRANSFER_READ_BIT |
			                           VK_ACCESS_TRANSFER_WRITE_BIT;
			dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
			                          VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
			                          VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
			dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
			                           VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
			                           VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
			                           VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;

			// The scene's colour, written by the first subpass, read by the grade's,
			// pixel for pixel
			VkSubpassDependency gradeDependency = {};
			gradeDependency.srcSubpass = 0;
			gradeDependency.dstSubpass = 1;
			gradeDependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			gradeDependency.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
			gradeDependency.dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
			                               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			gradeDependency.dstAccessMask = VK_ACCESS_INPUT_ATTACHMENT_READ_BIT |
			                                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
			gradeDependency.dependencyFlags =
			  VK_DEPENDENCY_BY_REGION_BIT | (viewCount > 1 ? VK_DEPENDENCY_VIEW_LOCAL_BIT : 0);
			const VkSubpassDependency dependencies[2] = {dependency, gradeDependency};
			const uint32_t subpassCount = gradeInPass ? 2 : 1;

			// Foveation: the density map, read by every scene pass, never written
			VkAttachmentDescription densityAttachment = {};
			densityAttachment.format = VK_FORMAT_R8G8_UNORM;
			densityAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
			densityAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
			densityAttachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
			densityAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
			densityAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
			densityAttachment.initialLayout = VK_IMAGE_LAYOUT_FRAGMENT_DENSITY_MAP_OPTIMAL_EXT;
			densityAttachment.finalLayout = VK_IMAGE_LAYOUT_FRAGMENT_DENSITY_MAP_OPTIMAL_EXT;
			const uint32_t densityCount = densityMapImage ? 1 : 0;
			// Then the resolve, when the pass has one, and the density map last
			VkAttachmentDescription attachments[4] = {colorAttachment, depthAttachment};
			uint32_t attachmentCount = 2;
			if (resolveInPass)
				attachments[attachmentCount++] = resolveAttachment;
			const uint32_t densityIndex = attachmentCount;
			if (densityMapImage)
				attachments[attachmentCount++] = densityAttachment;

			// Multiview: both eyes in each subpass, drawn from one set of commands;
			// the shaders pick their eye with gl_ViewIndex. The correlation mask
			// says the views are near each other, which lets a tiled GPU share work.
			const uint32_t viewMask = viewCount > 1 ? 0x3U : 0U;
			const uint32_t viewMasks[2] = {viewMask, viewMask};
			VkRenderPassMultiviewCreateInfo multiviewInfo = {};
			multiviewInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO;
			multiviewInfo.subpassCount = subpassCount;
			multiviewInfo.pViewMasks = viewMasks;
			multiviewInfo.correlationMaskCount = 1;
			multiviewInfo.pCorrelationMasks = &viewMask;

			VkRenderPassFragmentDensityMapCreateInfoEXT densityInfo = {};
			densityInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_FRAGMENT_DENSITY_MAP_CREATE_INFO_EXT;
			densityInfo.pNext = viewCount > 1 ? &multiviewInfo : nullptr;
			densityInfo.fragmentDensityMapAttachment = {
			  densityIndex, VK_IMAGE_LAYOUT_FRAGMENT_DENSITY_MAP_OPTIMAL_EXT};
			const void* passNext = densityMapImage ? static_cast<const void*>(&densityInfo)
			                       : viewCount > 1 ? static_cast<const void*>(&multiviewInfo)
			                                       : nullptr;

			VkRenderPassCreateInfo renderPassInfo = {};
			renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
			renderPassInfo.pNext = passNext;
			renderPassInfo.attachmentCount = attachmentCount;
			renderPassInfo.pAttachments = attachments;
			renderPassInfo.subpassCount = subpassCount;
			renderPassInfo.pSubpasses = subpasses;
			renderPassInfo.dependencyCount = subpassCount;
			renderPassInfo.pDependencies = dependencies;

			VkDevice vkDevice = device->GetDevice();
			if (vkCreateRenderPass(vkDevice, &renderPassInfo, nullptr, &renderPass) != VK_SUCCESS) {
				SPRaise("Failed to create Vulkan render pass");
			}

			// The continue pass: the scene pass again, loading what is in its targets
			// instead of clearing them. The water's, and the lit pass's after a depth
			// pre-pass. Only load ops and layouts differ, so it stays compatible.
			VkAttachmentDescription continueColorAttachment = colorAttachment;
			continueColorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
			continueColorAttachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

			VkAttachmentDescription continueDepthAttachment = depthAttachment;
			continueDepthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
			// Keep the world marks the scene pass stamped: the x-ray pass runs at the
			// end of this pass whenever water is enabled.
			continueDepthAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
			continueDepthAttachment.initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

			VkAttachmentDescription continueAttachments[4] = {
			  continueColorAttachment, continueDepthAttachment, attachments[2], attachments[3]};

			VkRenderPassCreateInfo continueRenderPassInfo = renderPassInfo;
			continueRenderPassInfo.pAttachments = continueAttachments;

			if (vkCreateRenderPass(vkDevice, &continueRenderPassInfo, nullptr, &continueRenderPass) !=
			    VK_SUCCESS) {
				SPRaise("Failed to create the Vulkan scene continue render pass");
			}

			// The mirror's: its depth pre-pass, and the same two, with neither
			// loading nor storing stencil, which only the main view's x-ray reveal
			// reads (the mirror's pipelines only stamp it, comparing nothing), and
			// the lit pass storing depth only where the water reads it. Only load
			// and store ops differ, so they stay compatible with the mirror
			// framebuffer and the scene pipelines.
			const VkAttachmentStoreOp mirrorDepthStore =
			  mirrorDepthRead ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
			VkRenderPassCreateInfo mirrorRenderPassInfo = renderPassInfo;
			VkAttachmentDescription mirrorAttachments[4];
			mirrorAttachments[2] = attachments[2];
			mirrorAttachments[3] = attachments[3];
			mirrorRenderPassInfo.pAttachments = mirrorAttachments;
			const VkAttachmentDescription* sources[3] = {attachments, attachments,
			                                             continueAttachments};
			VkRenderPass* passes[3] = {&mirrorPrepassRenderPass, &mirrorRenderPass,
			                           &mirrorContinueRenderPass};
			for (int i = 0; i < 3; i++) {
				mirrorAttachments[0] = sources[i][0];
				mirrorAttachments[1] = sources[i][1];
				// The pre-pass's depth is the lit pass's to continue from
				if (passes[i] != &mirrorPrepassRenderPass)
					mirrorAttachments[1].storeOp = mirrorDepthStore;
				mirrorAttachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
				mirrorAttachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
				if (vkCreateRenderPass(vkDevice, &mirrorRenderPassInfo, nullptr, passes[i]) !=
				    VK_SUCCESS) {
					SPRaise("Failed to create the Vulkan mirror render pass");
				}
			}

			// Create sprite render pass (color-only, no depth attachment) for soft sprite rendering
			VkAttachmentDescription spriteColorAttachment = colorAttachment;
			spriteColorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
			spriteColorAttachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

			VkSubpassDescription spriteSubpass = {};
			spriteSubpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
			spriteSubpass.colorAttachmentCount = 1;
			spriteSubpass.pColorAttachments = &colorAttachmentRef;
			spriteSubpass.pDepthStencilAttachment = nullptr;

			VkSubpassDependency spriteDependency = {};
			spriteDependency.srcSubpass = VK_SUBPASS_EXTERNAL;
			spriteDependency.dstSubpass = 0;
			spriteDependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			spriteDependency.srcAccessMask = 0;
			spriteDependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			spriteDependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

			VkAttachmentDescription spriteAttachments[] = {spriteColorAttachment, densityAttachment};
			// Its one subpass's view mask (the scene's passes may have two)
			VkRenderPassMultiviewCreateInfo spriteMultiviewInfo = multiviewInfo;
			spriteMultiviewInfo.subpassCount = 1;
			VkRenderPassFragmentDensityMapCreateInfoEXT spriteDensityInfo = densityInfo;
			spriteDensityInfo.pNext = viewCount > 1 ? &spriteMultiviewInfo : nullptr;
			spriteDensityInfo.fragmentDensityMapAttachment.attachment = 1;

			VkRenderPassCreateInfo spriteRenderPassInfo = {};
			spriteRenderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
			spriteRenderPassInfo.pNext = densityMapImage ? static_cast<const void*>(&spriteDensityInfo)
			                             : viewCount > 1 ? static_cast<const void*>(&spriteMultiviewInfo)
			                                             : nullptr;
			spriteRenderPassInfo.attachmentCount = 1 + densityCount;
			spriteRenderPassInfo.pAttachments = spriteAttachments;
			spriteRenderPassInfo.subpassCount = 1;
			spriteRenderPassInfo.pSubpasses = &spriteSubpass;
			spriteRenderPassInfo.dependencyCount = 1;
			spriteRenderPassInfo.pDependencies = &spriteDependency;

			if (vkCreateRenderPass(vkDevice, &spriteRenderPassInfo, nullptr, &spriteRenderPass) != VK_SUCCESS) {
				SPRaise("Failed to create Vulkan sprite render pass");
			}
		}

		void VulkanFramebufferManager::DestroyDirectTargets() {
			VkDevice vkDevice = device->GetDevice();
			for (DirectTarget& t : directTargets) {
				if (t.framebuffer != VK_NULL_HANDLE)
					vkDestroyFramebuffer(vkDevice, t.framebuffer, nullptr);
				if (t.density != VK_NULL_HANDLE)
					vkDestroyImageView(vkDevice, t.density, nullptr);
			}
			directTargets.clear();
			directIndex = -1;
		}

		bool VulkanFramebufferManager::SetDirectTargets(const std::vector<VkImage>& images,
		                                                const std::vector<VkImage>& densityImages,
		                                                uint32_t width, uint32_t height,
		                                                uint32_t generation) {
			SPADES_MARK_FUNCTION();
			DestroyDirectTargets();
			directGeneration = generation;
			const bool foveated = densityMapImage;
			if (!resolveInPass || viewCount != 2 || images.empty() ||
			    width != static_cast<uint32_t>(renderWidth) ||
			    height != static_cast<uint32_t>(renderHeight) ||
			    (foveated && densityImages.size() != images.size()))
				return false;
			VkDevice vkDevice = device->GetDevice();
			for (size_t i = 0; i < images.size(); i++) {
				DirectTarget t;
				t.color = Handle<VulkanImage>(
				  new VulkanImage(device, images[i], width, height, fbColorFormat, viewCount), false);
				VkImageView views[4] = {renderColorImage->GetImageView(),
				                        renderDepthImage->GetAttachmentImageView(),
				                        t.color->GetImageView()};
				uint32_t count = 3;
				if (foveated) {
					// The runtime's map, a layer an eye as the image is
					VkImageViewCreateInfo vi{};
					vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
					vi.image = densityImages[i];
					vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
					vi.format = VK_FORMAT_R8G8_UNORM;
					vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, viewCount};
					if (vkCreateImageView(vkDevice, &vi, nullptr, &t.density) != VK_SUCCESS) {
						SPLog("Direct eyes: the runtime's density map has no view; not used");
						directTargets.push_back(t);
						DestroyDirectTargets();
						return false;
					}
					views[count++] = t.density;
				}
				VkFramebufferCreateInfo fi{};
				fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
				fi.renderPass = renderPass;
				fi.attachmentCount = count;
				fi.pAttachments = views;
				fi.width = width;
				fi.height = height;
				fi.layers = 1;
				const VkResult r = vkCreateFramebuffer(vkDevice, &fi, nullptr, &t.framebuffer);
				directTargets.push_back(t);
				if (r != VK_SUCCESS) {
					SPLog("Direct eyes: no framebuffer onto an eye image (%d); not used",
					      static_cast<int>(r));
					DestroyDirectTargets();
					return false;
				}
			}
			SPLog("Direct eyes: the scene resolves into the headset's %zu eye images%s",
			      directTargets.size(), foveated ? ", foveated by the runtime" : "");
			return true;
		}

		void VulkanFramebufferManager::CreateDensityMap(int foveation) {
			if (foveation <= 0 || !device->HasFragmentDensityMap())
				return;
			const VkExtent2D texel = device->GetFragmentDensityTexelSize();
			if (texel.width == 0 || texel.height == 0)
				return;
			// A texel for each texel-sized block of the targets, at the smallest
			// texel the device uses (GetFragmentDensityTexelSize)
			const uint32_t w = (static_cast<uint32_t>(renderWidth) + texel.width - 1) / texel.width;
			const uint32_t h =
			  (static_cast<uint32_t>(renderHeight) + texel.height - 1) / texel.height;
			densityMapImage = Handle<VulkanImage>::New(
			  device, w, h, VK_FORMAT_R8G8_UNORM, VK_IMAGE_TILING_OPTIMAL,
			  VK_IMAGE_USAGE_FRAGMENT_DENSITY_MAP_BIT_EXT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
			  VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_SAMPLE_COUNT_1_BIT, viewCount);
			densityMapImage->CreateImageView(VK_IMAGE_ASPECT_COLOR_BIT);

			// Full density everywhere: the manager's own targets are drawn into
			// only when the headset's images cannot be (the eyes scaled down, or a
			// filter after the scene), and are not foveated
			std::vector<uint8_t> texels(static_cast<size_t>(w) * h * 2 * viewCount, 255);
			// The scope's (2): drawn into both layers at once (multiview), of
			// which only the first is shown, and that only inside its round
			// lens. The rest at the coarsest density (a quarter each way, or
			// the device's coarsest): the scope cost 1.4 ms of a Quest 3's GPU,
			// half of it a picture no one sees.
			if (foveation == 2)
				for (uint32_t layer = 0; layer < viewCount; layer++)
					for (uint32_t y = 0; y < h; y++)
						for (uint32_t x = 0; x < w; x++) {
							const float u = (x + 0.5F) / w - 0.5F, v = (y + 0.5F) / h - 0.5F;
							const bool seen = layer == 0 && u * u + v * v < 0.53F * 0.53F;
							uint8_t* t = &texels[((static_cast<size_t>(layer) * h + y) * w + x) * 2];
							t[0] = t[1] = seen ? 255 : 64;
						}
			densityMapUpload = Handle<VulkanBuffer>::New(
			  device, texels.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
			  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
			densityMapUpload->UpdateData(texels.data(), texels.size());

			// Its contents go up now, in a submission of their own, waited for:
			// never in a frame that also draws with it. Every Quest 2 crash
			// (Adreno 650, in vkEndCommandBuffer: October, and with foveation on,
			// the scope and the menus' frames) was the first frame to use a new
			// map, uploaded in that same command buffer.
			{
				VkDevice vkDevice = device->GetDevice();
				VkCommandBufferAllocateInfo ai{};
				ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
				ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
				ai.commandPool = device->GetCommandPool();
				ai.commandBufferCount = 1;
				VkCommandBuffer cb = VK_NULL_HANDLE;
				if (vkAllocateCommandBuffers(vkDevice, &ai, &cb) == VK_SUCCESS) {
					VkCommandBufferBeginInfo bi{};
					bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
					bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
					if (vkBeginCommandBuffer(cb, &bi) == VK_SUCCESS) {
						RecordDensityMapUpload(cb);
						vkEndCommandBuffer(cb);
						VkSubmitInfo si{};
						si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
						si.commandBufferCount = 1;
						si.pCommandBuffers = &cb;
						if (vkQueueSubmit(device->GetGraphicsQueue(), 1, &si, VK_NULL_HANDLE) ==
						    VK_SUCCESS)
							vkQueueWaitIdle(device->GetGraphicsQueue());
						else
							densityMapUploaded = false; // the first frame does it, then
					}
					vkFreeCommandBuffers(vkDevice, device->GetCommandPool(), 1, &cb);
				}
			}
			SPLog("Foveation: the scene passes read a density map (own: %ux%u, %ux%u pixels a "
			      "texel)",
			      w, h, texel.width, texel.height);
		}

		void VulkanFramebufferManager::RecordDensityMapUpload(VkCommandBuffer commandBuffer) {
			if (!densityMapImage || densityMapUploaded)
				return;
			densityMapUploaded = true;
			VkImageMemoryBarrier b{};
			b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			b.image = densityMapImage->GetImage();
			b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, viewCount};
			b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
			                     VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
			VkBufferImageCopy copy{};
			copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, viewCount};
			copy.imageExtent = {densityMapImage->GetWidth(), densityMapImage->GetHeight(), 1};
			vkCmdCopyBufferToImage(commandBuffer, densityMapUpload->GetBuffer(),
			                       densityMapImage->GetImage(),
			                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
			b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			b.newLayout = VK_IMAGE_LAYOUT_FRAGMENT_DENSITY_MAP_OPTIMAL_EXT;
			b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			b.dstAccessMask = VK_ACCESS_FRAGMENT_DENSITY_MAP_READ_BIT_EXT;
			vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
			                     VK_PIPELINE_STAGE_FRAGMENT_DENSITY_PROCESS_BIT_EXT, 0, 0, nullptr,
			                     0, nullptr, 1, &b);
		}

		void VulkanFramebufferManager::ExtractView(VkCommandBuffer cmd, int view, bool withColor) {
			SPADES_MARK_FUNCTION();
			// The resolved scene: under MSAA the resolve targets, otherwise the
			// colour attachment and the sampled depth copy.
			VulkanImage* srcDepth = useMSAA ? renderDepthResolveImage.GetPointerOrNull()
			                                : sceneDepthSampleImage.GetPointerOrNull();
			VulkanImage* srcColor = useMSAA ? renderColorResolveImage.GetPointerOrNull()
			                                : renderColorImage.GetPointerOrNull();
			if (viewCount < 2 || !postColorImage || !srcDepth || !srcColor)
				return;
			const uint32_t layer = static_cast<uint32_t>(view);
			struct Pair {
				VkImage src, dst;
			} pairs[2] = {{srcDepth->GetImage(), postDepthImage->GetImage()},
			              {srcColor->GetImage(), postColorImage->GetImage()}};
			int count = withColor ? 2 : 1;
			// A pass resolved in itself has no depth to copy (nothing reads it)
			if (resolveInPass) {
				extractedView = view;
				if (!withColor)
					return;
				pairs[0] = pairs[1];
				count = 1;
			}
			VkImageMemoryBarrier pre[4] = {};
			for (int i = 0; i < count; i++) {
				VkImageMemoryBarrier& a = pre[i * 2];
				a.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
				a.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
				a.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
				a.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT |
				                  VK_ACCESS_TRANSFER_WRITE_BIT;
				a.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
				a.srcQueueFamilyIndex = a.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				a.image = pairs[i].src;
				a.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
				VkImageMemoryBarrier& b = pre[i * 2 + 1];
				b = a;
				// Last read by the previous eye's chain, or last frame's.
				b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
				b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
				b.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
				b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
				b.image = pairs[i].dst;
			}
			vkCmdPipelineBarrier(cmd,
			                     VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
			                       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
			                     VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, count * 2, pre);
			for (int i = 0; i < count; i++) {
				VkImageCopy region{};
				region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
				region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
				region.extent = {static_cast<uint32_t>(renderWidth), static_cast<uint32_t>(renderHeight), 1};
				vkCmdCopyImage(cmd, pairs[i].src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, pairs[i].dst,
				               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
			}
			VkImageMemoryBarrier post[4] = {};
			for (int i = 0; i < count; i++) {
				VkImageMemoryBarrier& a = post[i * 2];
				a.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
				a.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
				a.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
				a.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
				a.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
				a.srcQueueFamilyIndex = a.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				a.image = pairs[i].src;
				a.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
				VkImageMemoryBarrier& b = post[i * 2 + 1];
				b = a;
				b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
				b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
				b.image = pairs[i].dst;
			}
			vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
			                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
			                     0, 0, nullptr, 0, nullptr, count * 2, post);
			extractedView = view;
		}

		VkImageView VulkanFramebufferManager::GetResolvedStencilView() {
			VulkanImage& stencil = *GetResolvedStencilImage();
			return extractedView >= 0 ? stencil.GetLayerView(static_cast<uint32_t>(extractedView))
			                          : stencil.GetImageView();
		}

		void VulkanFramebufferManager::PrepareSceneRendering(VkCommandBuffer commandBuffer) {
			SPADES_MARK_FUNCTION();
			doingPostProcessing = false;

			// Begin render pass
			VkRenderPassBeginInfo renderPassInfo = {};
			renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
			renderPassInfo.renderPass = renderPass;
			renderPassInfo.framebuffer = renderFramebuffer;
			renderPassInfo.renderArea.offset = {0, 0};
			renderPassInfo.renderArea.extent = {(uint32_t)renderWidth, (uint32_t)renderHeight};

			VkClearValue clearValues[2];
			clearValues[0].color = {{0.0f, 0.0f, 0.0f, 1.0f}};
			clearValues[1].depthStencil = {1.0f, 0};

			renderPassInfo.clearValueCount = 2;
			renderPassInfo.pClearValues = clearValues;

			vkCmdBeginRenderPass(commandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
		}

		VulkanFramebufferManager::BufferHandle
		VulkanFramebufferManager::PrepareForWaterRendering(VkCommandBuffer commandBuffer) {
			SPADES_MARK_FUNCTION();

			// Create or reuse a buffer for water rendering
			BufferHandle handle = CreateBufferHandle(-1, -1, true);

			// Copy current render target to the water buffer
			// This will be used as input for water rendering
			// (Implementation depends on how water rendering works)

			return handle;
		}

		void VulkanFramebufferManager::ResolveScene(VkCommandBuffer commandBuffer,
		                                            VkImageLayout currentColorLayout) {
			SPADES_MARK_FUNCTION();

			if (!useMSAA)
				return; // single-sample: post-process reads renderColorImage directly

			VkImage msColor = renderColorImage->GetImage();
			VkImage resolved = GetResolvedColorImage()->GetImage();

			if (resolveInPass) {
				// The pass resolved it, leaving it SHADER_READ_ONLY: only make the
				// resolve's writes visible to the chain (its reads and its copies)
				VkImageMemoryBarrier visible{};
				visible.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
				visible.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
				visible.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
				visible.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				visible.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				visible.image = resolved;
				visible.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0,
				                            VK_REMAINING_ARRAY_LAYERS};
				visible.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
				visible.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
				vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
				                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
				                       VK_PIPELINE_STAGE_TRANSFER_BIT,
				                     0, 0, nullptr, 0, nullptr, 1, &visible);
				return;
			}

			// Multisampled colour: currentColorLayout -> TRANSFER_SRC.
			VkImageMemoryBarrier toSrc{};
			toSrc.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			toSrc.oldLayout = currentColorLayout;
			toSrc.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			toSrc.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toSrc.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toSrc.image = msColor;
			toSrc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
			toSrc.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
			toSrc.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

			// Resolve destination: UNDEFINED -> TRANSFER_DST (previous contents unneeded).
			VkImageMemoryBarrier toDst{};
			toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			toDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toDst.image = resolved;
			toDst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
			toDst.srcAccessMask = 0;
			toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

			VkImageMemoryBarrier pre[2] = {toSrc, toDst};
			vkCmdPipelineBarrier(commandBuffer,
				VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				VK_PIPELINE_STAGE_TRANSFER_BIT,
				0, 0, nullptr, 0, nullptr, 2, pre);

			VkImageResolve region{};
			region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, viewCount};
			region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, viewCount};
			region.extent = {(uint32_t)renderWidth, (uint32_t)renderHeight, 1};
			vkCmdResolveImage(commandBuffer,
				msColor, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				resolved, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				1, &region);

			// Resolved colour: TRANSFER_DST -> SHADER_READ_ONLY for the post-process chain.
			VkImageMemoryBarrier toRead{};
			toRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			toRead.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			toRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			toRead.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toRead.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toRead.image = resolved;
			toRead.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
			toRead.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			toRead.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			vkCmdPipelineBarrier(commandBuffer,
				VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				0, 0, nullptr, 0, nullptr, 1, &toRead);

			// Leave renderColorImage in TRANSFER_SRC; the renderer's image-state
			// tracking treats the resolved image as the post-process input from here.
		}

		void VulkanFramebufferManager::ResolveMirrorColor(VkCommandBuffer commandBuffer,
		                                                  VkImageLayout currentColorLayout) {
			SPADES_MARK_FUNCTION();

			if (!useMSAA)
				return;

			VkImage msColor = mirrorColorImage->GetImage();
			VkImage resolved = mirrorColorResolveImage->GetImage();

			VkImageMemoryBarrier pre[2]{};
			pre[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			pre[0].oldLayout = currentColorLayout;
			pre[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			pre[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			pre[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			pre[0].image = msColor;
			pre[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
			pre[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
			pre[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

			pre[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			pre[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			pre[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			pre[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			pre[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			pre[1].image = resolved;
			pre[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
			pre[1].srcAccessMask = 0;
			pre[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

			vkCmdPipelineBarrier(commandBuffer,
				VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				VK_PIPELINE_STAGE_TRANSFER_BIT,
				0, 0, nullptr, 0, nullptr, 2, pre);

			VkImageResolve region{};
			region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, viewCount};
			region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, viewCount};
			region.extent = {(uint32_t)renderWidth, (uint32_t)renderHeight, 1};
			vkCmdResolveImage(commandBuffer,
				msColor, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				resolved, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

			VkImageMemoryBarrier toRead{};
			toRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			toRead.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			toRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			toRead.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toRead.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toRead.image = resolved;
			toRead.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
			toRead.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			toRead.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			vkCmdPipelineBarrier(commandBuffer,
				VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				0, 0, nullptr, 0, nullptr, 1, &toRead);
		}

		void VulkanFramebufferManager::CopySceneForWaterSampling(VkCommandBuffer commandBuffer) {
			SPADES_MARK_FUNCTION();

			if (useMSAA) {
				// MSAA: resolve the multisampled scene colour into the single-sample
				// screen copy for refraction. The depth behind the water is the scene
				// depth before the water pass, which is already resolved into
				// renderDepthResolveImage (GetWaterRefractionDepthImage()), so no depth
				// copy happens here. Layouts on exit match the 1x path: the screen copy
				// is SHADER_READ for sampling and the scene colour is back in
				// SHADER_READ for the water pass's COLOR_ATTACHMENT transition.
				VkImage srcColor = renderColorImage->GetImage();    // multisampled, SHADER_READ
				VkImage dstColor = screenCopyColorImage->GetImage(); // single-sample

				VkImageMemoryBarrier pre[2]{};
				pre[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
				pre[0].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
				pre[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
				pre[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				pre[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				pre[0].image = srcColor;
				pre[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
				pre[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
				pre[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

				pre[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
				pre[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
				pre[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
				pre[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				pre[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				pre[1].image = dstColor;
				pre[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
				pre[1].srcAccessMask = 0;
				pre[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

				vkCmdPipelineBarrier(commandBuffer,
					VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
					0, 0, nullptr, 0, nullptr, 2, pre);

				VkImageResolve region{};
				region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, viewCount};
				region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, viewCount};
				region.extent = {(uint32_t)renderWidth, (uint32_t)renderHeight, 1};
				vkCmdResolveImage(commandBuffer,
					srcColor, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
					dstColor, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

				VkImageMemoryBarrier post[2]{};
				post[0] = pre[1];
				post[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
				post[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
				post[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
				post[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

				post[1] = pre[0];
				post[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
				post[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
				post[1].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
				post[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

				vkCmdPipelineBarrier(commandBuffer,
					VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
					0, 0, nullptr, 0, nullptr, 2, post);
				return;
			}

			// Transition source images to TRANSFER_SRC_OPTIMAL
			VkImageMemoryBarrier srcBarriers[2]{};
			srcBarriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			srcBarriers[0].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			srcBarriers[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			srcBarriers[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			srcBarriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			srcBarriers[0].image = renderColorImage->GetImage();
			srcBarriers[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
			srcBarriers[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
			srcBarriers[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

			srcBarriers[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			srcBarriers[1].oldLayout = useMSAA ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
			                                   : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
			srcBarriers[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			srcBarriers[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			srcBarriers[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			srcBarriers[1].image = renderDepthImage->GetImage();
			srcBarriers[1].subresourceRange = {DepthStencilBarrierAspects(fbDepthFormat), 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
			srcBarriers[1].srcAccessMask = useMSAA ? VK_ACCESS_SHADER_READ_BIT
			                                       : VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
			srcBarriers[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

			// Transition destination images to TRANSFER_DST_OPTIMAL
			VkImageMemoryBarrier dstBarriers[2]{};
			dstBarriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			dstBarriers[0].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			dstBarriers[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			dstBarriers[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			dstBarriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			dstBarriers[0].image = screenCopyColorImage->GetImage();
			dstBarriers[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
			dstBarriers[0].srcAccessMask = 0;
			dstBarriers[0].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

			dstBarriers[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			dstBarriers[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			dstBarriers[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			dstBarriers[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			dstBarriers[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			dstBarriers[1].image = screenCopyDepthImage->GetImage();
			dstBarriers[1].subresourceRange = {DepthStencilBarrierAspects(fbDepthFormat), 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
			dstBarriers[1].srcAccessMask = 0;
			dstBarriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

			VkImageMemoryBarrier allBarriers[4] = {srcBarriers[0], srcBarriers[1], dstBarriers[0], dstBarriers[1]};
			vkCmdPipelineBarrier(commandBuffer,
				VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
				VK_PIPELINE_STAGE_TRANSFER_BIT,
				0, 0, nullptr, 0, nullptr, 4, allBarriers);

			// Copy color
			VkImageCopy colorCopy = {};
			colorCopy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, viewCount};
			colorCopy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, viewCount};
			colorCopy.extent = {(uint32_t)renderWidth, (uint32_t)renderHeight, 1};
			vkCmdCopyImage(commandBuffer,
			               renderColorImage->GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			               screenCopyColorImage->GetImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			               1, &colorCopy);

			// Copy depth
			VkImageCopy depthCopy = {};
			depthCopy.srcSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, viewCount};
			depthCopy.dstSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, viewCount};
			depthCopy.extent = {(uint32_t)renderWidth, (uint32_t)renderHeight, 1};
			vkCmdCopyImage(commandBuffer,
			               renderDepthImage->GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			               screenCopyDepthImage->GetImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			               1, &depthCopy);

			// Transition screen copies to SHADER_READ_ONLY and source back to SHADER_READ_ONLY
			VkImageMemoryBarrier postBarriers[4]{};
			postBarriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			postBarriers[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			postBarriers[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			postBarriers[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			postBarriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			postBarriers[0].image = renderColorImage->GetImage();
			postBarriers[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
			postBarriers[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			postBarriers[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

			postBarriers[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			postBarriers[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			postBarriers[1].newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
			postBarriers[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			postBarriers[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			postBarriers[1].image = renderDepthImage->GetImage();
			postBarriers[1].subresourceRange = {DepthStencilBarrierAspects(fbDepthFormat), 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
			postBarriers[1].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			postBarriers[1].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

			postBarriers[2].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			postBarriers[2].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			postBarriers[2].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			postBarriers[2].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			postBarriers[2].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			postBarriers[2].image = screenCopyColorImage->GetImage();
			postBarriers[2].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
			postBarriers[2].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			postBarriers[2].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

			postBarriers[3].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			postBarriers[3].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			postBarriers[3].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			postBarriers[3].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			postBarriers[3].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			postBarriers[3].image = screenCopyDepthImage->GetImage();
			postBarriers[3].subresourceRange = {DepthStencilBarrierAspects(fbDepthFormat), 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
			postBarriers[3].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			postBarriers[3].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

			vkCmdPipelineBarrier(commandBuffer,
				VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				0, 0, nullptr, 0, nullptr, 4, postBarriers);
		}

		void VulkanFramebufferManager::InvalidateDepthSamples() {
			sceneDepthSampleCurrent = false;
			mirrorDepthSampleCurrent = false;
		}

		void VulkanFramebufferManager::CopySceneDepthForSampling(VkCommandBuffer commandBuffer) {
			SPADES_MARK_FUNCTION();
			// Copied once a frame unless the depth changed since: the ambient
			// occlusion's copy after the pre-pass serves the post filters too
			if (useMSAA || sceneDepthSampleCurrent)
				return;
			CopyDepthForSampling(commandBuffer, *renderDepthImage, VK_IMAGE_ASPECT_DEPTH_BIT,
			                     *sceneDepthSampleImage);
			sceneDepthSampleCurrent = true;
		}

		void VulkanFramebufferManager::CopySceneStencilForSampling(VkCommandBuffer commandBuffer) {
			SPADES_MARK_FUNCTION();
			if (useMSAA)
				return;
			CopyDepthForSampling(commandBuffer, *renderDepthImage, VK_IMAGE_ASPECT_STENCIL_BIT,
			                     *sceneStencilSampleImage);
		}

		void VulkanFramebufferManager::CopyMirrorDepthForSampling(VkCommandBuffer commandBuffer) {
			SPADES_MARK_FUNCTION();
			SPAssert(mirrorDepthSampleImage);
			if (mirrorDepthSampleCurrent)
				return;
			CopyDepthForSampling(commandBuffer, *mirrorDepthImage, VK_IMAGE_ASPECT_DEPTH_BIT,
			                     *mirrorDepthSampleImage);
			mirrorDepthSampleCurrent = true;
		}

		void VulkanFramebufferManager::CopyDepthForSampling(VkCommandBuffer commandBuffer,
		                                                    VulkanImage& depth,
		                                                    VkImageAspectFlagBits aspect,
		                                                    VulkanImage& sample) {
			// The target was last read by a fragment shader or compute (the ambient
			// occlusion), and is read by either after
			VkImageMemoryBarrier pre[2]{};
			pre[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			pre[0].oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
			pre[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			pre[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			pre[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			pre[0].image = depth.GetImage();
			pre[0].subresourceRange = {DepthStencilBarrierAspects(fbDepthFormat), 0, 1, 0, viewCount};
			pre[0].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
			pre[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

			pre[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			pre[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			pre[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			pre[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			pre[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			pre[1].image = sample.GetImage();
			// R32F or R8_UINT color target (not D32 depth) — see the sample images'
			// creation.
			pre[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, viewCount};
			pre[1].srcAccessMask = 0;
			pre[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

			// TRANSFER as a source too: the buffer may still be read by the last
			// copy through it, which this one is not to overwrite
			vkCmdPipelineBarrier(commandBuffer,
				VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
				  VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_PIPELINE_STAGE_TRANSFER_BIT,
				0, 0, nullptr, 0, nullptr, 2, pre);

			// The aspect into the buffer, tightly packed from its start: the depth a
			// 32-bit float a texel for D32_SFLOAT_S8_UINT, the stencil a byte; then
			// the buffer, bit for bit, into the R32F or R8_UINT image. Multiview: every
			// eye's layer, one after another.
			VkBufferImageCopy depthCopy{};
			depthCopy.imageSubresource = {static_cast<VkImageAspectFlags>(aspect), 0, 0, viewCount};
			depthCopy.imageExtent = {(uint32_t)renderWidth, (uint32_t)renderHeight, 1};
			vkCmdCopyImageToBuffer(commandBuffer, depth.GetImage(),
			                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			                       depthCopyBuffer->GetBuffer(), 1, &depthCopy);

			VkBufferMemoryBarrier copied{};
			copied.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
			copied.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			copied.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			copied.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			copied.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			copied.buffer = depthCopyBuffer->GetBuffer();
			copied.offset = 0;
			copied.size = VK_WHOLE_SIZE;
			vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
			                     VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1, &copied, 0,
			                     nullptr);

			depthCopy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			vkCmdCopyBufferToImage(commandBuffer, depthCopyBuffer->GetBuffer(), sample.GetImage(),
			                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &depthCopy);

			VkImageMemoryBarrier post[2]{};
			post[0] = pre[0];
			post[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			post[0].newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
			post[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			post[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
			                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

			post[1] = pre[1];
			post[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			post[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			post[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			post[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

			vkCmdPipelineBarrier(commandBuffer,
				VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
				  VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
				0, 0, nullptr, 0, nullptr, 2, post);
		}

		VulkanFramebufferManager::BufferHandle VulkanFramebufferManager::StartPostProcessing() {
			SPADES_MARK_FUNCTION();
			doingPostProcessing = true;

			// Return the main render buffer for post-processing
			return BufferHandle(this, 0);
		}

		void VulkanFramebufferManager::MakeSureAllBuffersReleased() {
			SPADES_MARK_FUNCTION();

			for (size_t i = 0; i < buffers.size(); i++) {
				SPAssert(buffers[i].refCount == 0);
			}
		}

		VulkanFramebufferManager::BufferHandle
		VulkanFramebufferManager::CreateBufferHandle(int w, int h, bool alpha) {
			VkFormat format;
			if (alpha) {
				format = useSRGB ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
			} else {
				format = fbColorFormat;
			}
			return CreateBufferHandle(w, h, format);
		}

		VulkanFramebufferManager::BufferHandle
		VulkanFramebufferManager::CreateBufferHandle(int w, int h, VkFormat colorFormat) {
			SPADES_MARK_FUNCTION();

			if (w < 0)
				w = renderWidth;
			if (h < 0)
				h = renderHeight;

			// During the main rendering pass the first buffer is allocated to the render target
			// and cannot be allocated for pre/postprocessing pass
			for (size_t i = doingPostProcessing ? 0 : 1; i < buffers.size(); i++) {
				Buffer& b = buffers[i];
				if (b.refCount > 0)
					continue;
				if (b.w != w || b.h != h)
					continue;
				if (b.colorFormat != colorFormat)
					continue;
				return BufferHandle(this, i);
			}

			if (buffers.size() > 128) {
				SPRaise("Maximum number of framebuffers exceeded");
			}

			SPLog("New VulkanColorBuffer requested (w = %d, h = %d, format = %d)", w, h,
			      (int)colorFormat);

			// Create new buffer
			Handle<VulkanImage> colorImage = Handle<VulkanImage>::New(
			    device, w, h, colorFormat,
			    VK_IMAGE_TILING_OPTIMAL,
			    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
			        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
			    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
			colorImage->CreateImageView(VK_IMAGE_ASPECT_COLOR_BIT);
			colorImage->CreateSampler(VK_FILTER_LINEAR, VK_FILTER_LINEAR,
			                          VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

			Handle<VulkanImage> depthImage = Handle<VulkanImage>::New(
			    device, w, h, fbDepthFormat,
			    VK_IMAGE_TILING_OPTIMAL,
			    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
			    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
			depthImage->CreateImageView(VK_IMAGE_ASPECT_DEPTH_BIT);
			depthImage->CreateAttachmentImageView();

			VkImageView attachments[] = {
			    colorImage->GetImageView(),
			    depthImage->GetAttachmentImageView(),
			    densityMapImage ? densityMapImage->GetImageView() : VK_NULL_HANDLE
			};

			VkFramebufferCreateInfo fbInfo = {};
			fbInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
			fbInfo.renderPass = renderPass;
			fbInfo.attachmentCount = densityMapImage ? 3 : 2;
			fbInfo.pAttachments = attachments;
			fbInfo.width = w;
			fbInfo.height = h;
			fbInfo.layers = 1;

			VkFramebuffer framebuffer;
			VkDevice vkDevice = device->GetDevice();
			if (vkCreateFramebuffer(vkDevice, &fbInfo, nullptr, &framebuffer) != VK_SUCCESS) {
				SPRaise("Failed to create Vulkan framebuffer");
			}
			SPLog("Framebuffer created");

			Buffer buf;
			buf.framebuffer = framebuffer;
			buf.colorImage = colorImage;
			buf.depthImage = depthImage;
			buf.refCount = 0;
			buf.w = w;
			buf.h = h;
			buf.colorFormat = colorFormat;
			buffers.push_back(buf);
			return BufferHandle(this, buffers.size() - 1);
		}

#pragma mark - BufferHandle

		VulkanFramebufferManager::BufferHandle::BufferHandle()
		    : manager(nullptr), bufferIndex(0), valid(false) {}

		VulkanFramebufferManager::BufferHandle::BufferHandle(VulkanFramebufferManager* m, size_t index)
		    : manager(m), bufferIndex(index), valid(true) {
			SPAssert(bufferIndex < manager->buffers.size());
			Buffer& b = manager->buffers[bufferIndex];
			b.refCount++;
		}

		VulkanFramebufferManager::BufferHandle::BufferHandle(const BufferHandle& other)
		    : manager(other.manager), bufferIndex(other.bufferIndex), valid(other.valid) {
			if (valid) {
				Buffer& b = manager->buffers[bufferIndex];
				b.refCount++;
			}
		}

		VulkanFramebufferManager::BufferHandle::~BufferHandle() {
			Release();
		}

		void VulkanFramebufferManager::BufferHandle::operator=(const BufferHandle& other) {
			if (valid)
				manager->buffers[bufferIndex].refCount--;
			manager = other.manager;
			bufferIndex = other.bufferIndex;
			valid = other.valid;
			if (valid)
				manager->buffers[bufferIndex].refCount++;
		}

		void VulkanFramebufferManager::BufferHandle::Release() {
			if (valid) {
				Buffer& b = manager->buffers[bufferIndex];
				SPAssert(b.refCount > 0);
				b.refCount--;
				valid = false;
			}
		}

		VkFramebuffer VulkanFramebufferManager::BufferHandle::GetFramebuffer() {
			SPAssert(valid);
			Buffer& b = manager->buffers[bufferIndex];
			return b.framebuffer;
		}

		Handle<VulkanImage> VulkanFramebufferManager::BufferHandle::GetColorImage() {
			SPAssert(valid);
			Buffer& b = manager->buffers[bufferIndex];
			return b.colorImage;
		}

		Handle<VulkanImage> VulkanFramebufferManager::BufferHandle::GetDepthImage() {
			SPAssert(valid);
			Buffer& b = manager->buffers[bufferIndex];
			return b.depthImage;
		}

		int VulkanFramebufferManager::BufferHandle::GetWidth() {
			SPAssert(valid);
			Buffer& b = manager->buffers[bufferIndex];
			return b.w;
		}

		int VulkanFramebufferManager::BufferHandle::GetHeight() {
			SPAssert(valid);
			Buffer& b = manager->buffers[bufferIndex];
			return b.h;
		}

		VkFormat VulkanFramebufferManager::BufferHandle::GetColorFormat() {
			SPAssert(valid);
			Buffer& b = manager->buffers[bufferIndex];
			return b.colorFormat;
		}

	} // namespace draw
} // namespace spades
