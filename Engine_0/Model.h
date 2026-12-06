#pragma once
#include "Mesh.h"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dEngine {

	// 材质槽为空：该 submesh 没有绑定材质。
	inline constexpr uint32_t kModelMaterialNone = 0xFFFFFFFFu;
	// PN 三角形细分使用的 patch 控制点数；只影响 Submesh::topology，导入器本身不做细分。
	inline constexpr uint32_t kPnTrianglePatchControlPoints = 3;

	enum class ModelTextureRole : uint32_t {
		BaseColor, MetallicRoughness, Normal, Occlusion, Emissive, Count
	};

	// 贴图来源：外部文件用逻辑路径（模型目录 + 相对路径，保留 pack: 前缀），
	// glb/gltf 内嵌贴图用场景缓冲下标；两者互斥，embeddedIndex >= 0 时逻辑路径为空。
	struct ModelTextureRef {
		std::string logicalPath;
		int32_t     embeddedIndex = -1;

		bool IsEmbedded() const { return embeddedIndex >= 0; }
	};

	struct ModelTexture {
		std::string      name;
		ModelTextureRef  ref;
		ModelTextureRole role = ModelTextureRole::BaseColor;
	};

	// 材质是纯数据：只描述 PBR 因子与贴图引用，不持有设备对象或采样器。
	struct ModelMaterial {
		std::string name;
		glm::vec4   baseColorFactor { 1.0f, 1.0f, 1.0f, 1.0f };
		float       metallicFactor  = 1.0f;
		float       roughnessFactor = 1.0f;
		glm::vec3   emissiveFactor  { 0.0f, 0.0f, 0.0f };
		float       normalScale     = 1.0f;
		// 角色 → Model::textures 下标；kModelMaterialNone 表示该角色没有贴图。
		std::array<uint32_t, static_cast<size_t>(ModelTextureRole::Count)> textures =
			{ kModelMaterialNone, kModelMaterialNone, kModelMaterialNone,
			  kModelMaterialNone, kModelMaterialNone };
	};

	// 一个可绘制网格及其自身的「槽 → 材质」表；v1 恒为 1 个 submesh。
	// materialSlots 与 Submesh::materialSlot 一一对应，是槽到材质的唯一权威。
	struct ModelMesh {
		Mesh                  mesh;
		std::vector<uint32_t> materialSlots;
	};

	// 节点引用的绘制单元（节点, submesh）；材质由 ModelMesh::materialSlots 解出，不在此重复存储。
	struct ModelDraw {
		uint32_t meshIndex    = 0;
		uint32_t submeshIndex = 0;
	};

	// 节点用扁平数组 + 子节点下标：id 稳定，便于后续动画与序列化。
	struct ModelNode {
		std::string           name;
		glm::mat4             localTransform { 1.0f };
		std::vector<uint32_t> children;
		std::vector<ModelDraw> draws;
	};

	// 场景层的绘制实例：由 Model 展平而来，每帧可随对象变换；不进 Model 本身。
	struct RenderObject {
		glm::mat4 worldTransform { 1.0f };
		uint32_t  meshIndex     = 0;
		uint32_t  submeshIndex  = 0;
		uint32_t  materialIndex = kModelMaterialNone;
	};

	// 无设备模型资产：节点树 + 网格 + 材质 + 贴图引用。
	struct Model {
		std::string                name;
		std::vector<ModelNode>     nodes;
		uint32_t                   rootNode = 0;
		std::vector<ModelMesh>     meshes;
		std::vector<ModelMaterial> materials;
		std::vector<ModelTexture>  textures;
		Aabb                       bounds; // 节点变换后的模型空间包围盒（由导入器填充）

		// 创建或上传前校验：根节点与各下标在界内、children 无环、材质槽与 submesh 对齐、
		// 每个网格自身通过 Mesh::Validate。errors 非空时追加诊断，不清空已有内容。
		bool Validate(std::vector<std::string>* errors = nullptr) const;

		// 从根节点 DFS 累乘出每个节点的世界变换；出现越界或环时返回 false。
		bool ComputeWorldTransforms(std::vector<glm::mat4>& out,
			std::vector<std::string>* errors = nullptr) const;

		// 展平为绘制实例（节点, submesh）；顺序为 DFS 前序，同一节点的 draws 保持声明顺序。
		std::vector<RenderObject> BuildRenderObjects(const glm::mat4& parent = glm::mat4(1.0f)) const;
	};

}
