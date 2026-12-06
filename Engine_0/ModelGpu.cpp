#include "ModelGpu.h"

#include "ContentResolver.h"
#include "ImageUpload.h"
#include "rhi/RHI.h"

#include <utility>

namespace dEngine {

	namespace {
		void SetError(std::string* error, std::string message) {
			if (error) *error = std::move(message);
		}

		// 颜色数据走 sRGB，法线/金属粗糙度/遮蔽是线性数据。
		rhi::ImageFormat FormatOf(ModelTextureRole role) {
			switch (role) {
			case ModelTextureRole::BaseColor:
			case ModelTextureRole::Emissive: return rhi::ImageFormat::RGBA8Srgb;
			default:                         return rhi::ImageFormat::RGBA8;
			}
		}

		void AddWarning(std::vector<std::string>* warnings, std::string message) {
			if (warnings) warnings->push_back(std::move(message));
		}
	}

	ModelGpu::ModelGpu() = default;
	ModelGpu::~ModelGpu() = default;

	std::unique_ptr<ModelGpu> ModelGpu::Upload(rhi::Device& device, ModelImportResult&& result,
		std::string* error) {
		return Upload(device, std::move(result), nullptr, nullptr, error);
	}

	std::unique_ptr<ModelGpu> ModelGpu::Upload(rhi::Device& device, ModelImportResult&& result,
		const ContentResolver* resolver, std::vector<std::string>* warnings, std::string* error) {
		if (!result.model.Validate()) {
			SetError(error, "模型数据未通过校验，拒绝上传");
			return nullptr;
		}

		auto uploaded = std::unique_ptr<ModelGpu>(new ModelGpu());
		uploaded->m_model = std::move(result.model);

		uploaded->m_meshes.reserve(uploaded->m_model.meshes.size());
		for (size_t i = 0; i < uploaded->m_model.meshes.size(); ++i) {
			std::string meshError;
			auto mesh = UploadMesh(device, uploaded->m_model.meshes[i].mesh, &meshError);
			if (!mesh) {
				SetError(error, "网格[" + std::to_string(i) + "] 上传失败: " + meshError);
				return nullptr;
			}
			uploaded->m_meshes.push_back(std::move(mesh));
		}

		uploaded->m_textures.resize(uploaded->m_model.textures.size());
		for (size_t i = 0; i < uploaded->m_model.textures.size(); ++i) {
			const ModelTexture& texture = uploaded->m_model.textures[i];
			const std::string label = texture.name.empty()
				? uploaded->m_model.name + "#tex" + std::to_string(i)
				: texture.name;

			std::span<const std::uint8_t> encoded;
			std::vector<std::uint8_t> externalBytes;
			if (texture.ref.IsEmbedded()) {
				const uint32_t index = static_cast<uint32_t>(texture.ref.embeddedIndex);
				const ModelEncodedTexture* found = nullptr;
				for (const ModelEncodedTexture& candidate : result.encodedTextures) {
					if (candidate.index == index) { found = &candidate; break; }
				}
				if (found == nullptr) {
					AddWarning(warnings, "贴图[" + label + "] 缺少内嵌字节，已跳过");
					continue;
				}
				encoded = std::span<const std::uint8_t>(
					reinterpret_cast<const std::uint8_t*>(found->encoded.data()), found->encoded.size());
			}
			else {
				if (resolver == nullptr) {
					AddWarning(warnings, "贴图[" + label + "] 需要 ContentResolver 读取外部文件，已跳过");
					continue;
				}
				std::string readError;
				auto bytes = resolver->ReadBinary(texture.ref.logicalPath, &readError);
				if (!bytes) {
					AddWarning(warnings, "贴图[" + label + "] 读取失败: " + readError);
					continue;
				}
				externalBytes = std::move(*bytes);
				encoded = std::span<const std::uint8_t>(externalBytes.data(), externalBytes.size());
			}

			EncodedImageUpload desc;
			desc.format = FormatOf(texture.role);
			desc.usage = rhi::ImageUsage::Sampled;
			desc.finalLayout = rhi::ImageLayout::ShaderReadOnly;
			desc.flipY = false;

			std::string uploadError;
			auto image = UploadEncodedImage(device, encoded, desc, label, &uploadError);
			if (!image) {
				AddWarning(warnings, "贴图[" + label + "] 上传失败: " + uploadError);
				continue;
			}
			uploaded->m_textures[i] = std::move(image->image);
		}

		// 编码字节的生命周期到此结束：ModelGpu 只持有设备侧图像。
		result.encodedTextures.clear();
		result.encodedTextures.shrink_to_fit();

		const size_t materialCount = uploaded->m_model.materials.size();
		uploaded->m_materialTextures.assign(materialCount * static_cast<size_t>(ModelTextureRole::Count), -1);
		const int32_t textureCount = static_cast<int32_t>(uploaded->m_textures.size());
		for (size_t material = 0; material < materialCount; ++material) {
			const ModelMaterial& source = uploaded->m_model.materials[material];
			for (size_t role = 0; role < static_cast<size_t>(ModelTextureRole::Count); ++role) {
				const uint32_t index = source.textures[role];
				if (index >= static_cast<uint32_t>(textureCount)) continue;
				if (uploaded->m_textures[index] == nullptr) continue;
				uploaded->m_materialTextures[material * static_cast<size_t>(ModelTextureRole::Count) + role]
					= static_cast<int32_t>(index);
			}
		}

		return uploaded;
	}

	const rhi::Image* ModelGpu::Texture(uint32_t index) const {
		if (index >= m_textures.size()) return nullptr;
		return m_textures[index].get();
	}

	const rhi::Image* ModelGpu::MaterialTexture(uint32_t material, ModelTextureRole role) const {
		const size_t roleIndex = static_cast<size_t>(role);
		if (roleIndex >= static_cast<size_t>(ModelTextureRole::Count)) return nullptr;
		const size_t slot = static_cast<size_t>(material) * static_cast<size_t>(ModelTextureRole::Count) + roleIndex;
		if (slot >= m_materialTextures.size()) return nullptr;
		const int32_t index = m_materialTextures[slot];
		if (index < 0) return nullptr;
		return m_textures[static_cast<size_t>(index)].get();
	}
}
