#pragma once

#include <cstdint>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/trigonometric.hpp>

namespace dEngine {

	class Camera {
	public:
		enum class ProjectionMode { Perspective, Orthographic };

		bool SetPosition(const glm::vec3& position);
		const glm::vec3& GetPosition() const { return m_position; }

		// 从当前位置朝向目标，worldUp 定义转向时的竖直轴。
		// 目标与位置重合或方向与 worldUp 平行时返回 false。
		bool LookAt(const glm::vec3& target, const glm::vec3& worldUp = {0.0f, 1.0f, 0.0f});
		void Rotate(float yawRadians, float pitchRadians);
		void MoveForward(float distance);
		const glm::vec3& GetForward() const { return m_forward; }
		glm::vec3 GetRight() const;
		glm::vec3 GetUp() const;

		// 无效参数返回 false，并保留当前投影。正交高度使用世界单位。
		bool SetViewportSize(uint32_t width, uint32_t height);
		bool SetPerspective(float verticalFovRadians, float nearPlane, float farPlane);
		bool SetOrthographic(float verticalHeight, float nearPlane, float farPlane);
		ProjectionMode GetProjectionMode() const { return m_projectionMode; }
		float GetVerticalFovRadians() const { return m_verticalFovRadians; }

		glm::mat4 GetViewMatrix() const;
		// 右手视图坐标，Vulkan 深度 [0,1]，投影翻转 Y。
		glm::mat4 GetProjectionMatrix() const;
		glm::mat4 GetViewProjectionMatrix() const;

	private:
		glm::vec3 m_position{0.0f};
		glm::vec3 m_forward{0.0f, 0.0f, -1.0f};
		glm::vec3 m_worldUp{0.0f, 1.0f, 0.0f};
		ProjectionMode m_projectionMode = ProjectionMode::Perspective;
		float m_aspectRatio = 1.0f;
		float m_verticalFovRadians = glm::radians(45.0f);
		float m_orthographicHeight = 10.0f;
		float m_nearPlane = 0.1f;
		float m_farPlane = 100.0f;
	};

}
