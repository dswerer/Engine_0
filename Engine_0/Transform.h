#pragma once

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace dEngine {

	struct Transform {
		glm::vec3 position{0.0f};
		glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f}; // 单位四元数 (w, x, y, z)
		glm::vec3 scale{1.0f};

		// 列向量依次经过缩放、旋转和平移。
		glm::mat4 GetModelMatrix() const {
			return glm::scale(glm::translate(glm::mat4(1.0f), position)
				* glm::mat4_cast(rotation), scale);
		}
	};

}
