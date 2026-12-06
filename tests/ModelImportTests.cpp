#include "ContentResolver.h"
#include "ModelImport.h"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

using namespace dEngine;

namespace {
	int checks = 0;
	void Check(bool result, const char* message) {
		if (!result) throw std::runtime_error(message);
		++checks;
	}

	bool Near(float a, float b, float tolerance = 1e-4f) {
		return std::fabs(a - b) <= tolerance;
	}

	ContentResolver MakeResolver(const char* fixture) {
		const std::filesystem::path path = std::filesystem::path(fixture);
		ContentResolver resolver;
		resolver.Mount("assets", path.parent_path());
		return resolver;
	}

	bool HasTexture(const Model& model, ModelTextureRole role) {
		for (const ModelTexture& texture : model.textures) {
			if (texture.role == role) return true;
		}
		return false;
	}
}

int main() {
	try {
		ContentResolver resolver = MakeResolver(ENGINE0_FISH_GLB);

		ModelImportOptions options;
		std::string error;
		auto imported = ImportModel(resolver, "assets/lowpoly_fish.glb", options, &error);
		if (!imported) throw std::runtime_error("fixture import failed: " + error);
		ModelImportResult& result = *imported;
		const Model& model = result.model;

		Check(model.Validate(), "imported model validates");
		Check(model.meshes.size() == 1, "one ModelMesh");
		Check(model.nodes.size() == 5, "five nodes from glb hierarchy");
		Check(model.rootNode == 0, "root is index 0");
		Check(model.materials.size() == 1, "one material");
		Check(model.textures.size() == 3, "three embedded textures");
		Check(result.encodedTextures.size() == 3, "encoded bytes for every embedded texture");
		Check(HasTexture(model, ModelTextureRole::BaseColor), "base color texture role");
		Check(HasTexture(model, ModelTextureRole::MetallicRoughness), "metallic roughness texture role");
		Check(HasTexture(model, ModelTextureRole::Normal), "normal texture role");
		for (const ModelEncodedTexture& texture : result.encodedTextures) {
			Check(texture.index < model.textures.size(), "encoded texture index maps into Model::textures");
			Check(model.textures[texture.index].ref.IsEmbedded(), "encoded texture is embedded");
			Check(!texture.encoded.empty(), "encoded texture bytes are non-empty");
		}
		Check(Near(model.materials[0].metallicFactor, 0.0f), "metallic factor from glb");

		const ModelMesh& modelMesh = model.meshes[0];
		Check(modelMesh.materialSlots.size() == 1, "one material slot");
		Check(modelMesh.materialSlots[0] == 0, "slot maps to material 0");
		Check(modelMesh.mesh.submeshes.size() == 1, "one submesh");
		Check(modelMesh.mesh.submeshes[0].topology == rhi::PrimitiveTopology::TriangleList,
			"default topology is TriangleList");
		Check(modelMesh.mesh.FindAttribute(VertexSemantic::Position) != nullptr, "Position0 present");
		Check(modelMesh.mesh.FindAttribute(VertexSemantic::Normal) != nullptr, "Normal0 present");
		Check(modelMesh.mesh.FindAttribute(VertexSemantic::TexCoord) != nullptr, "TexCoord0 present");
		Check(modelMesh.mesh.FindAttribute(VertexSemantic::Tangent) != nullptr, "Tangent0 present");

		Check(model.bounds.IsValid(), "model bounds valid");
		Check(std::isfinite(model.bounds.min.x) && std::isfinite(model.bounds.max.y), "bounds finite");
		Check(model.bounds.min.x <= model.bounds.max.x, "bounds ordered");

		// 节点矩阵：平移必须落在 mat[3]，且 5 个节点按父子顺序进入数组。
		for (const ModelNode& node : model.nodes) {
			Check(node.localTransform[3].w == 1.0f, "node transform stays affine");
		}
		Check(model.nodes[0].children.size() == 1, "root has one child");
		Check(model.nodes[1].children.size() == 1, "chain keeps depth");

		// 无 draw 的中间节点（fish.fbx、RootNode、pCube1）不产生绘制实例。
		const std::vector<RenderObject> objects = model.BuildRenderObjects();
		Check(objects.size() == 1, "exactly one render object");
		Check(objects[0].materialIndex == 0, "render object material index");

		// PatchList 只改拓扑与 patch 大小，不改变索引数量。
		{
			ModelImportOptions patchOptions;
			patchOptions.patchControlPoints = 3;
			std::string patchError;
			auto patched = ImportModel(resolver, "assets/lowpoly_fish.glb", patchOptions, &patchError);
			if (!patched) throw std::runtime_error("patch import failed: " + patchError);
			const Submesh& submesh = patched->model.meshes[0].mesh.submeshes[0];
			Check(submesh.topology == rhi::PrimitiveTopology::PatchList, "patch topology");
			Check(submesh.patchControlPoints == 3, "patch control points");
			const auto* range = std::get_if<IndexedRange>(&submesh.range);
			Check(range != nullptr && range->indexCount % 3 == 0, "patch index count divisible by 3");
			Check(range != nullptr && range->indexCount == modelMesh.mesh.indices->IndexCount(),
				"patch option does not change index count");
		}

		// 单位缩放同时作用于顶点与节点平移：包围盒应整体缩到 1/20。
		{
			ModelImportOptions scaledOptions;
			scaledOptions.unitScale = 0.05f;
			std::string scaledError;
			auto scaled = ImportModel(resolver, "assets/lowpoly_fish.glb", scaledOptions, &scaledError);
			if (!scaled) throw std::runtime_error("scaled import failed: " + scaledError);
			const Aabb& base = model.bounds;
			const Aabb& small = scaled->model.bounds;
			Check(small.IsValid(), "scaled bounds valid");
			Check(Near(small.min.x, base.min.x * 0.05f, 1e-3f), "unit scale applies to min x");
			Check(Near(small.max.y, base.max.y * 0.05f, 1e-3f), "unit scale applies to max y");
		}

		// 错误路径：不存在的逻辑路径。
		{
			std::string missingError;
			auto missing = ImportModel(resolver, "assets/not_here.glb", options, &missingError);
			Check(!missing, "missing file rejected");
			Check(!missingError.empty(), "missing file reports error");
		}

		// 非法 unitScale。
		{
			ModelImportOptions badOptions;
			badOptions.unitScale = 0.0f;
			std::string badError;
			Check(!ImportModel(resolver, "assets/lowpoly_fish.glb", badOptions, &badError),
				"zero unit scale rejected");
			Check(!badError.empty(), "zero unit scale reports error");
		}

		std::cout << "model.import: " << checks << " checks passed\n";
		return 0;
	} catch (const std::exception& failure) {
		std::cerr << "model.import failed: " << failure.what() << "\n";
		return 1;
	}
}
