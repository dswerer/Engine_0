#pragma once

#include "MeshGpu.h"
#include "Model.h"
#include "ModelImport.h"

#include <memory>
#include <span>
#include <string>
#include <vector>

namespace dEngine {

	class ContentResolver;

	// 模型资产的 GPU 侧：几何走 MeshGpu，贴图按角色选 sRGB/线性格式。
	// 上传消费 ModelImportResult（encodedTextures 在返回前释放），Source() 仍可读 Model 数据。
	class ModelGpu {
	public:
		~ModelGpu();
		ModelGpu(const ModelGpu&) = delete;
		ModelGpu& operator=(const ModelGpu&) = delete;

		// 无外部贴图来源时用这个重载；有外部贴图（OBJ/gltf 的 .png 引用）传 resolver。
		static std::unique_ptr<ModelGpu> Upload(rhi::Device& device, ModelImportResult&& result,
			std::string* error);
		static std::unique_ptr<ModelGpu> Upload(rhi::Device& device, ModelImportResult&& result,
			const ContentResolver* resolver, std::vector<std::string>* warnings, std::string* error);

		const Model& Source() const { return m_model; }
		std::span<const std::unique_ptr<MeshGpu>> Meshes() const { return m_meshes; }
		const rhi::Image* Texture(uint32_t index) const;
		// 材质某个角色对应的贴图；没有或上传失败时返回 nullptr。
		const rhi::Image* MaterialTexture(uint32_t material, ModelTextureRole role) const;

	private:
		ModelGpu();

		Model m_model;
		std::vector<std::unique_ptr<MeshGpu>> m_meshes;
		std::vector<std::unique_ptr<rhi::Image>> m_textures;
		// materials.size() * ModelTextureRole::Count，值为 m_textures 下标或 -1。
		std::vector<int32_t> m_materialTextures;
	};
}
