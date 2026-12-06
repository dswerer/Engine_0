#pragma once

#include "Transform.h"

#include <memory>
#include <utility>

namespace dEngine {

	struct Mesh;

	// 多个对象可共享一份几何，各自持有独立的变换。
	class Object {
	public:
		explicit Object(std::shared_ptr<const Mesh> mesh, Transform transform = {})
			: m_mesh(std::move(mesh)), m_transform(transform) {}

		const std::shared_ptr<const Mesh>& GetMesh() const { return m_mesh; }
		Transform& GetTransform() { return m_transform; }
		const Transform& GetTransform() const { return m_transform; }
		glm::mat4 GetModelMatrix() const { return m_transform.GetModelMatrix(); }

	private:
		std::shared_ptr<const Mesh> m_mesh;
		Transform m_transform;
	};

}
