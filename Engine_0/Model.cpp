#include "Model.h"

#include <functional>
#include <utility>

namespace dEngine {

	namespace {
		bool InRange(uint32_t index, size_t size) {
			return static_cast<size_t>(index) < size;
		}

		// Mesh::Validate 直接往 errors 追加；统一加上所属网格前缀，方便定位导入产物。
		void PrefixMeshErrors(std::vector<std::string>* errors, size_t meshIndex, size_t first) {
			if (!errors) return;
			const std::string prefix = "网格[" + std::to_string(meshIndex) + "]: ";
			for (size_t i = first; i < errors->size(); ++i)
				(*errors)[i] = prefix + (*errors)[i];
		}
	}

	bool Model::Validate(std::vector<std::string>* errors) const {
		bool ok = true;
		auto fail = [&](std::string message) {
			ok = false;
			if (errors) errors->push_back(std::move(message));
		};

		if (nodes.empty())
			fail("模型没有节点");
		else if (!InRange(rootNode, nodes.size()))
			fail("根节点下标越界：" + std::to_string(rootNode));

		for (size_t i = 0; i < nodes.size(); ++i) {
			const ModelNode& node = nodes[i];
			for (uint32_t child : node.children) {
				if (!InRange(child, nodes.size()))
					fail("节点[" + std::to_string(i) + "] 的子节点下标越界：" + std::to_string(child));
			}
			for (const ModelDraw& draw : node.draws) {
				if (!InRange(draw.meshIndex, meshes.size())) {
					fail("节点[" + std::to_string(i) + "] 的绘制引用了越界网格："
						+ std::to_string(draw.meshIndex));
					continue;
				}
				const ModelMesh& modelMesh = meshes[draw.meshIndex];
				if (!InRange(draw.submeshIndex, modelMesh.mesh.submeshes.size()))
					fail("节点[" + std::to_string(i) + "] 的绘制引用了越界 submesh："
						+ std::to_string(draw.submeshIndex));
			}
		}

		// 从每个未访问节点出发染色，任何节点构成的环都能被发现（不要求全部可达）。
		std::vector<uint8_t> state(nodes.size(), 0);
		std::function<void(size_t)> visit = [&](size_t index) {
			if (state[index] == 1) {
				fail("节点[" + std::to_string(index) + "] 参与了环");
				return;
			}
			if (state[index] == 2) return;
			state[index] = 1;
			for (uint32_t child : nodes[index].children) {
				if (InRange(child, nodes.size()))
					visit(static_cast<size_t>(child));
			}
			state[index] = 2;
		};
		for (size_t i = 0; i < nodes.size(); ++i) {
			if (state[i] == 0) visit(i);
		}

		for (size_t i = 0; i < meshes.size(); ++i) {
			const ModelMesh& modelMesh = meshes[i];
			if (modelMesh.materialSlots.size() != modelMesh.mesh.submeshes.size())
				fail("网格[" + std::to_string(i) + "] 的材质槽数量与 submesh 数量不一致");

			for (size_t s = 0; s < modelMesh.materialSlots.size()
				&& s < modelMesh.mesh.submeshes.size(); ++s) {
				if (modelMesh.mesh.submeshes[s].materialSlot != s)
					fail("网格[" + std::to_string(i) + "] 的 submesh[" + std::to_string(s)
						+ "] 槽号与其材质槽表位置不一致");
				const uint32_t slot = modelMesh.materialSlots[s];
				if (slot != kModelMaterialNone && !InRange(slot, materials.size()))
					fail("网格[" + std::to_string(i) + "] 的材质槽[" + std::to_string(s)
						+ "] 越界：" + std::to_string(slot));
			}

			const size_t first = errors ? errors->size() : 0;
			if (!modelMesh.mesh.Validate(errors)) {
				ok = false;
				PrefixMeshErrors(errors, i, first);
			}
		}

		for (size_t i = 0; i < materials.size(); ++i) {
			const ModelMaterial& material = materials[i];
			for (size_t role = 0; role < material.textures.size(); ++role) {
				const uint32_t texture = material.textures[role];
				if (texture != kModelMaterialNone && !InRange(texture, textures.size()))
					fail("材质[" + std::to_string(i) + "] 的贴图槽[" + std::to_string(role)
						+ "] 越界：" + std::to_string(texture));
			}
		}

		return ok;
	}

	bool Model::ComputeWorldTransforms(std::vector<glm::mat4>& out,
		std::vector<std::string>* errors) const {
		out.assign(nodes.size(), glm::mat4(1.0f));
		if (nodes.empty() || !InRange(rootNode, nodes.size())) {
			if (errors) errors->push_back("模型没有可用的根节点");
			return false;
		}

		std::vector<uint8_t> state(nodes.size(), 0);
		bool ok = true;
		std::function<void(uint32_t, const glm::mat4&)> visit =
			[&](uint32_t index, const glm::mat4& parent) {
				if (state[index] == 1) {
					ok = false;
					if (errors) errors->push_back("节点[" + std::to_string(index) + "] 参与了环");
					return;
				}
				if (state[index] == 2) return;
				state[index] = 1;
				out[index] = parent * nodes[index].localTransform;
				for (uint32_t child : nodes[index].children) {
					if (InRange(child, nodes.size()))
						visit(child, out[index]);
				}
				state[index] = 2;
			};
		visit(rootNode, glm::mat4(1.0f));
		return ok;
	}

	std::vector<RenderObject> Model::BuildRenderObjects(const glm::mat4& parent) const {
		std::vector<RenderObject> objects;
		if (nodes.empty() || !InRange(rootNode, nodes.size()))
			return objects;

		std::vector<uint8_t> state(nodes.size(), 0);
		std::function<void(uint32_t, const glm::mat4&)> visit =
			[&](uint32_t index, const glm::mat4& parentTransform) {
				if (state[index] != 0) return; // 环或重复引用：Validate 已报错，这里只保证不死循环
				state[index] = 1;
				const glm::mat4 world = parentTransform * nodes[index].localTransform;
				for (const ModelDraw& draw : nodes[index].draws) {
					if (!InRange(draw.meshIndex, meshes.size())) continue;
					const ModelMesh& modelMesh = meshes[draw.meshIndex];
					if (!InRange(draw.submeshIndex, modelMesh.mesh.submeshes.size())) continue;
					RenderObject object;
					object.worldTransform = world;
					object.meshIndex = draw.meshIndex;
					object.submeshIndex = draw.submeshIndex;
					object.materialIndex = InRange(draw.submeshIndex, modelMesh.materialSlots.size())
						? modelMesh.materialSlots[draw.submeshIndex]
						: kModelMaterialNone;
					objects.push_back(std::move(object));
				}
				for (uint32_t child : nodes[index].children) {
					if (InRange(child, nodes.size()))
						visit(child, world);
				}
			};
		visit(rootNode, parent);
		return objects;
	}

}
