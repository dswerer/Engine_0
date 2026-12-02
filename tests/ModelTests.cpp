#include "Model.h"

#include <glm/gtc/matrix_transform.hpp>

#include <cstring>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

using namespace dEngine;

namespace {
	int checks = 0;
	void Check(bool result, const char* message) {
		if (!result) throw std::runtime_error(message);
		++checks;
	}

	bool Near(float a, float b) { return std::abs(a - b) < 1e-5f; }

	template<class T, size_t N>
	std::vector<std::byte> Bytes(const T (&data)[N]) {
		const auto bytes = std::as_bytes(std::span(data));
		return { bytes.begin(), bytes.end() };
	}

	// 单位四边形：位置 Float3、单流 binding 0、UInt32 索引、1 个 TriangleList submesh。
	Mesh MakeQuad() {
		const float positions[][3] = {
			{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}
		};
		const uint32_t indices[] = {0, 1, 2, 0, 2, 3};
		Mesh mesh;
		mesh.name = "quad";
		mesh.vertexCount = 4;
		mesh.layout.bindings = {{0, 12, rhi::VertexInputRate::PerVertex}};
		mesh.layout.attributes = {{VertexSemantic::Position, 0, 0, rhi::VertexFormat::Float3, 0}};
		mesh.vertexStreams = {{0, Bytes(positions)}};
		mesh.indices = IndexData{rhi::IndexType::UInt32, Bytes(indices)};
		Submesh submesh;
		submesh.name = "quad";
		submesh.topology = rhi::PrimitiveTopology::TriangleList;
		submesh.range = IndexedRange{0, 6, 0};
		submesh.materialSlot = 0;
		mesh.submeshes = {submesh};
		if (!mesh.RecalculateBounds()) throw std::runtime_error("quad bounds");
		return mesh;
	}

	Model MakeModel() {
		Model model;
		model.name = "two-node";
		model.nodes.resize(2);
		model.nodes[0].name = "root";
		model.nodes[1].name = "child";
		model.nodes[1].localTransform = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 2.0f, 3.0f));
		model.nodes[0].children = {1};
		model.nodes[0].draws = {{0, 0}};
		model.nodes[1].draws = {{0, 0}};
		model.rootNode = 0;

		ModelMesh modelMesh;
		modelMesh.mesh = MakeQuad();
		modelMesh.materialSlots = {2};
		model.meshes = {std::move(modelMesh)};
		model.materials.resize(3);
		model.materials[2].name = "red";
		model.bounds = model.meshes[0].mesh.localBounds;
		return model;
	}

	bool HasError(const std::vector<std::string>& errors, const char* needle) {
		for (const std::string& error : errors) {
			if (error.find(needle) != std::string::npos) return true;
		}
		return false;
	}
}

int main() {
	try {
		Model model = MakeModel();
		Check(model.Validate(), "valid two-node model");

		std::vector<glm::mat4> worlds;
		Check(model.ComputeWorldTransforms(worlds), "world transforms");
		Check(worlds.size() == 2, "one matrix per node");
		Check(Near(worlds[0][3].x, 0.0f) && Near(worlds[0][3].y, 0.0f), "root stays at origin");
		Check(Near(worlds[1][3].x, 1.0f) && Near(worlds[1][3].y, 2.0f) && Near(worlds[1][3].z, 3.0f),
			"child world translation");

		// 父矩阵参与累乘，便于场景层挂到任意父级下。
		Check(model.ComputeWorldTransforms(worlds, nullptr), "world transforms with parent");
		{
			const glm::mat4 parent = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 10.0f, 0.0f));
			const std::vector<RenderObject> objects = model.BuildRenderObjects(parent);
			Check(objects.size() == 2, "one render object per draw");
			Check(Near(objects[0].worldTransform[3].y, 10.0f), "root inherits parent transform");
			Check(Near(objects[1].worldTransform[3].y, 12.0f), "child accumulates parent and local");
			Check(objects[1].materialIndex == 2, "material slot resolves through ModelMesh");
		}

		const std::vector<RenderObject> objects = model.BuildRenderObjects();
		Check(objects.size() == 2, "render object count");
		Check(objects[0].meshIndex == 0 && objects[0].submeshIndex == 0, "draw keeps indices");
		Check(objects[1].materialIndex == 2, "material index from slot table");

		// 空材质槽：submesh 没有材质，展平后保持 none。
		{
			Model none = MakeModel();
			none.meshes[0].materialSlots = {kModelMaterialNone};
			Check(none.Validate(), "none material slot is valid");
			const std::vector<RenderObject> flat = none.BuildRenderObjects();
			Check(flat.size() == 2 && flat[0].materialIndex == kModelMaterialNone,
				"none material maps to kModelMaterialNone");
		}

		// 拒绝：网格下标越界。
		{
			Model bad = MakeModel();
			bad.nodes[0].draws[0].meshIndex = 7;
			std::vector<std::string> errors;
			Check(!bad.Validate(&errors), "out-of-range mesh index rejected");
			Check(HasError(errors, "越界网格"), "mesh index error message");
		}

		// 拒绝：submesh 下标越界。
		{
			Model bad = MakeModel();
			bad.nodes[0].draws[0].submeshIndex = 1;
			Check(!bad.Validate(), "out-of-range submesh index rejected");
		}

		// 拒绝：材质槽数量与 submesh 数量不一致。
		{
			Model bad = MakeModel();
			bad.meshes[0].materialSlots = {0, 1};
			Check(!bad.Validate(), "material slot count mismatch rejected");
		}

		// 拒绝：材质槽下标越界。
		{
			Model bad = MakeModel();
			bad.meshes[0].materialSlots = {3};
			Check(!bad.Validate(), "out-of-range material slot rejected");
		}

		// 拒绝：节点环。
		{
			Model bad = MakeModel();
			bad.nodes[1].children = {0};
			std::vector<std::string> errors;
			Check(!bad.Validate(&errors), "cycle rejected");
			Check(HasError(errors, "环"), "cycle error message");
			std::vector<glm::mat4> ignored;
			Check(!bad.ComputeWorldTransforms(ignored), "cycle rejected by transforms");
		}

		// 拒绝：子节点下标越界。
		{
			Model bad = MakeModel();
			bad.nodes[0].children = {5};
			Check(!bad.Validate(), "out-of-range child rejected");
		}

		// 拒绝：根节点越界。
		{
			Model bad = MakeModel();
			bad.rootNode = 9;
			Check(!bad.Validate(), "out-of-range root rejected");
		}

		// 拒绝：空模型。
		{
			Model empty;
			Check(!empty.Validate(), "empty model rejected");
			Check(empty.BuildRenderObjects().empty(), "empty model has no render objects");
		}

		// 拒绝：贴图下标越界、网格自身非法。
		{
			Model bad = MakeModel();
			bad.materials[0].textures[0] = 0;
			Check(!bad.Validate(), "out-of-range material texture rejected");
		}
		{
			Model bad = MakeModel();
			bad.meshes[0].mesh.submeshes[0].materialSlot = 1; // 与材质量表位置不一致
			Check(!bad.Validate(), "submesh slot and slot table must agree");
		}
		{
			Model bad = MakeModel();
			bad.meshes[0].mesh.layout.attributes.clear(); // 缺少 Position0，交给 Mesh::Validate
			std::vector<std::string> errors;
			Check(!bad.Validate(&errors), "invalid mesh rejected through Model::Validate");
			Check(HasError(errors, "网格[0]"), "mesh errors carry mesh prefix");
		}

		// 材质槽为空时的直接绘制（无索引）也可展平。
		{
			Model model2 = MakeModel();
			model2.meshes[0].mesh.indices.reset();
			model2.meshes[0].mesh.submeshes[0].range = VertexRange{0, 3}; // 一个三角形
			Check(model2.Validate(), "non-indexed mesh validates");
		}

		std::cout << "model.cpu: " << checks << " checks passed\n";
		return 0;
	} catch (const std::exception& error) {
		std::cerr << "model.cpu failed: " << error.what() << "\n";
		return 1;
	}
}
