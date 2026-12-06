// 回归：retrieve 用 glb 经 ModelImport 导入后的资产级契约与几何基线。
// 数值来自迁移前 LoadFishMesh 的等价性验证（verts=206 / indices=786 完全一致），
// 旧加载器退役后作为独立基线保留。fixture 路径由 CMake 注入 ENGINE0_FISH_GLB。

#include "ContentResolver.h"
#include "Model.h"
#include "ModelImport.h"

#include <cmath>
#include <cstdio>
#include <string>

namespace {

	int failures = 0;

	void Check(bool condition, const char* what) {
		if (!condition) {
			std::fprintf(stderr, "FAIL: %s\n", what);
			++failures;
		}
	}

	bool Near(float a, float b, float tolerance) {
		return std::fabs(a - b) <= tolerance;
	}

}

int main() {
	const std::string fixture = ENGINE0_FISH_GLB;
	const size_t slash = fixture.find_last_of("/\\");
	const std::string directory = slash == std::string::npos ? std::string(".") : fixture.substr(0, slash);
	const std::string file = slash == std::string::npos ? fixture : fixture.substr(slash + 1);

	dEngine::ContentResolver resolver;
	resolver.Mount("assets", directory);

	dEngine::ModelImportOptions options;
	options.unitScale = 0.05f;
	options.patchControlPoints = 3;
	options.flipUVs = false;

	std::string error;
	auto imported = dEngine::ImportModel(resolver, "assets/" + file, options, &error);
	if (!imported) {
		std::fprintf(stderr, "import failed: %s\n", error.c_str());
		return 1;
	}

	const dEngine::Model& model = imported->model;
	Check(model.nodes.size() == 5, "fish.glb exposes 5 nodes");
	Check(model.rootNode == 0, "root node is index 0");
	Check(model.meshes.size() == 1, "fish.glb exposes 1 mesh");
	Check(model.materials.size() == 1, "fish.glb exposes 1 compacted material");
	if (model.meshes.size() != 1 || model.materials.size() != 1) return 1;

	const dEngine::Mesh& mesh = model.meshes.front().mesh;
	Check(mesh.vertexCount == 206, "vertex count baseline");
	Check(mesh.indices.has_value(), "mesh is indexed");
	if (!mesh.indices) return 1;
	Check(mesh.indices->IndexCount() == 786, "index count baseline");
	Check(mesh.submeshes.size() == 1, "single submesh");
	Check(mesh.submeshes.front().topology == dEngine::rhi::PrimitiveTopology::PatchList, "PatchList topology");
	Check(mesh.submeshes.front().patchControlPoints == 3, "3-control-point patches");
	Check(mesh.FindAttribute(dEngine::VertexSemantic::Position, 0) != nullptr, "Position0 present");
	Check(mesh.FindAttribute(dEngine::VertexSemantic::Normal, 0) != nullptr, "Normal0 present");
	Check(mesh.FindAttribute(dEngine::VertexSemantic::Tangent, 0) != nullptr, "Tangent0 present");
	Check(mesh.FindAttribute(dEngine::VertexSemantic::TexCoord, 0) != nullptr, "TexCoord0 present");

	Check(Near(mesh.localBounds.min.x, -0.199290082f, 1e-5f), "bounds min.x baseline");
	Check(Near(mesh.localBounds.min.y, 0.249842525f, 1e-5f), "bounds min.y baseline");
	Check(Near(mesh.localBounds.min.z, -1.42795753f, 1e-5f), "bounds min.z baseline");
	Check(Near(mesh.localBounds.max.x, 0.199290082f, 1e-5f), "bounds max.x baseline");
	Check(Near(mesh.localBounds.max.y, 1.04817331f, 1e-5f), "bounds max.y baseline");
	Check(Near(mesh.localBounds.max.z, 1.5056262f, 1e-5f), "bounds max.z baseline");

	Check(model.meshes.front().materialSlots.size() == 1, "one material slot");
	Check(model.meshes.front().materialSlots.front() == 0, "slot maps to material 0");
	Check(imported->encodedTextures.size() == 3, "3 embedded textures preserved");
	Check(model.textures.size() == 3, "3 texture references");
	Check(imported->warnings.empty(), "no import warnings for the fixture");

	auto renderObjects = model.BuildRenderObjects();
	Check(renderObjects.size() == 1, "one render object for the single draw");
	if (!renderObjects.empty()) {
		Check(renderObjects.front().materialIndex == 0, "render object resolves material 0");
	}

	if (failures != 0) {
		std::fprintf(stderr, "retrieve.golden: %d checks failed\n", failures);
		return 1;
	}
	std::printf("retrieve.golden: verts=%u indices=%zu checks passed\n",
		mesh.vertexCount, mesh.indices->IndexCount());
	return 0;
}
