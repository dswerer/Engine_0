#include "ImageUpload.h"

#include "external/stb_image/stb_image.h"

#include <cstring>
#include <limits>
#include <utility>

namespace dEngine {

	namespace {
		void SetError(std::string* error, std::string message) {
			if (error) *error = std::move(message);
		}

		// 解码支持的格式 -> 每像素通道数（0 = 不支持）
		int ChannelsOf(rhi::ImageFormat format) {
			switch (format) {
			case rhi::ImageFormat::RGBA8:
			case rhi::ImageFormat::RGBA8Srgb:
			case rhi::ImageFormat::BGRA8:
			case rhi::ImageFormat::BGRA8Srgb: return 4;
			case rhi::ImageFormat::RG8:
			case rhi::ImageFormat::RG8Srgb:   return 2;
			case rhi::ImageFormat::R8:
			case rhi::ImageFormat::R8Srgb:    return 1;
			default:                          return 0;
			}
		}
	}

	std::optional<UploadedImage> UploadEncodedImage(rhi::Device& device,
		std::span<const std::uint8_t> encoded, const EncodedImageUpload& desc,
		std::string_view label, std::string* error) {
		const std::string where(label);

		const int channels = ChannelsOf(desc.format);
		if (channels == 0) {
			SetError(error, "加载器暂不支持该格式: " + where);
			return std::nullopt;
		}
		if (encoded.empty()) {
			SetError(error, "图像字节为空: " + where);
			return std::nullopt;
		}
		if (encoded.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
			SetError(error, "图像文件过大: " + where);
			return std::nullopt;
		}

		stbi_set_flip_vertically_on_load(desc.flipY ? 1 : 0);
		int width = 0, height = 0, sourceChannels = 0;
		stbi_uc* pixels = stbi_load_from_memory(encoded.data(),
			static_cast<int>(encoded.size()), &width, &height, &sourceChannels, channels);
		if (pixels == nullptr) {
			SetError(error, "图像解码失败: " + where);
			return std::nullopt;
		}
		if ((desc.expectedWidth != 0 && static_cast<uint32_t>(width) != desc.expectedWidth)
			|| (desc.expectedHeight != 0 && static_cast<uint32_t>(height) != desc.expectedHeight)) {
			stbi_image_free(pixels);
			SetError(error, "解码尺寸与清单不一致: " + where);
			return std::nullopt;
		}

		// BGRA 需要交换 R/B 通道
		if (desc.format == rhi::ImageFormat::BGRA8 || desc.format == rhi::ImageFormat::BGRA8Srgb) {
			const size_t pixelCount = static_cast<size_t>(width) * static_cast<size_t>(height);
			for (size_t i = 0; i < pixelCount; ++i) {
				std::swap(pixels[i * 4 + 0], pixels[i * 4 + 2]);
			}
		}

		rhi::ImageCreateInfo info;
		info.width = static_cast<uint32_t>(width);
		info.height = static_cast<uint32_t>(height);
		info.depth = 1;
		info.arrayLayers = 1;
		info.mipLevels = 1;
		info.samples = rhi::SampleCount::X1;
		info.format = desc.format;
		info.viewType = rhi::ImageViewType::Dim2D;
		info.usage = desc.usage;

		const uint64_t byteSize = static_cast<uint64_t>(width) * static_cast<uint64_t>(height)
			* static_cast<uint64_t>(channels);
		auto image = device.UploadImage(pixels, byteSize, info, desc.finalLayout);
		stbi_image_free(pixels);
		if (!image) {
			SetError(error, "图像上传失败: " + where);
			return std::nullopt;
		}

		UploadedImage uploaded;
		uploaded.info = info;
		uploaded.image = std::move(image);
		return uploaded;
	}
}
