#pragma once

#include "rhi/RHI.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace dEngine {

	// 内存中编码图像（PNG/JPEG 等）的上传描述。
	// format 必须是解码后可直接写入的 8 位格式；sRGB 语义由调用方选择格式后传入。
	struct EncodedImageUpload {
		rhi::ImageFormat format = rhi::ImageFormat::RGBA8;
		rhi::ImageUsage usage = rhi::ImageUsage::Sampled;
		rhi::ImageLayout finalLayout = rhi::ImageLayout::ShaderReadOnly;
		bool flipY = false;
		uint32_t expectedWidth = 0;   // 0 = 以解码结果为准
		uint32_t expectedHeight = 0;
	};

	struct UploadedImage {
		std::unique_ptr<rhi::Image> image;
		rhi::ImageCreateInfo info;
	};

	// 解码并上传一张编码图像。只支持 Dim2D 单层、mipLevels=1；BGRA 交换 R/B 通道。
	// 失败时返回 nullopt 并写入 error；label 只用于错误信息。
	std::optional<UploadedImage> UploadEncodedImage(rhi::Device& device,
		std::span<const std::uint8_t> encoded, const EncodedImageUpload& desc,
		std::string_view label, std::string* error);
}
