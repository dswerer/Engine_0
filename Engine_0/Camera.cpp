#include "Camera.h"

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>

namespace dEngine {
	namespace {
		bool ValidClipPlanes(float nearPlane, float farPlane) {
			return nearPlane >= 0.0f && std::isfinite(farPlane) && farPlane > nearPlane;
		}
	}

	bool Camera::SetPosition(const glm::vec3& position) {
		if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
			return false;
		m_position = position;
		return true;
	}

	bool Camera::LookAt(const glm::vec3& target, const glm::vec3& worldUp) {
		const glm::vec3 direction = target - m_position;
		const float directionLength = glm::length(direction);
		const float upLength = glm::length(worldUp);
		if (!std::isfinite(directionLength) || !std::isfinite(upLength)
			|| directionLength <= 0.0f || upLength <= 0.0f)
			return false;

		const glm::vec3 forward = direction / directionLength;
		const glm::vec3 up = worldUp / upLength;
		if (glm::length(glm::cross(forward, up)) < 0.0001f)
			return false;

		m_forward = forward;
		m_worldUp = up;
		return true;
	}

	void Camera::Rotate(float yawRadians, float pitchRadians) {
		if (!std::isfinite(yawRadians) || !std::isfinite(pitchRadians))
			return;

		const float maxPitch = glm::radians(89.0f);
		const glm::vec3 yawedForward = glm::angleAxis(yawRadians, m_worldUp) * m_forward;
		const glm::vec3 right = glm::normalize(glm::cross(yawedForward, m_worldUp));
		const float pitch = glm::asin(glm::clamp(glm::dot(yawedForward, m_worldUp), -1.0f, 1.0f));
		const float nextPitch = glm::clamp(pitch + pitchRadians, -maxPitch, maxPitch);
		m_forward = glm::normalize(glm::angleAxis(nextPitch - pitch, right) * yawedForward);
	}

	void Camera::MoveForward(float distance) {
		SetPosition(m_position + distance * m_forward);
	}

	glm::vec3 Camera::GetRight() const {
		return glm::normalize(glm::cross(m_forward, m_worldUp));
	}

	glm::vec3 Camera::GetUp() const {
		return glm::cross(GetRight(), m_forward);
	}

	bool Camera::SetViewportSize(uint32_t width, uint32_t height) {
		if (width == 0 || height == 0)
			return false;
		m_aspectRatio = static_cast<float>(width) / static_cast<float>(height);
		return true;
	}

	bool Camera::SetPerspective(float verticalFovRadians, float nearPlane, float farPlane) {
		if (!(verticalFovRadians > 0.0f && verticalFovRadians < glm::pi<float>())
			|| nearPlane <= 0.0f || !ValidClipPlanes(nearPlane, farPlane))
			return false;

		m_projectionMode = ProjectionMode::Perspective;
		m_verticalFovRadians = verticalFovRadians;
		m_nearPlane = nearPlane;
		m_farPlane = farPlane;
		return true;
	}

	bool Camera::SetOrthographic(float verticalHeight, float nearPlane, float farPlane) {
		if (!std::isfinite(verticalHeight) || verticalHeight <= 0.0f
			|| !ValidClipPlanes(nearPlane, farPlane))
			return false;

		m_projectionMode = ProjectionMode::Orthographic;
		m_orthographicHeight = verticalHeight;
		m_nearPlane = nearPlane;
		m_farPlane = farPlane;
		return true;
	}

	glm::mat4 Camera::GetViewMatrix() const {
		const glm::mat4 orientation = glm::lookAtRH(glm::vec3(0.0f), m_forward, m_worldUp);
		return glm::translate(orientation, -m_position);
	}

	glm::mat4 Camera::GetProjectionMatrix() const {
		glm::mat4 projection;
		if (m_projectionMode == ProjectionMode::Perspective) {
			projection = glm::perspectiveRH_ZO(m_verticalFovRadians, m_aspectRatio, m_nearPlane, m_farPlane);
		} else {
			const float halfHeight = m_orthographicHeight * 0.5f;
			const float halfWidth = halfHeight * m_aspectRatio;
			projection = glm::orthoRH_ZO(-halfWidth, halfWidth, -halfHeight, halfHeight, m_nearPlane, m_farPlane);
		}
		projection[1][1] = -projection[1][1];
		return projection;
	}

	glm::mat4 Camera::GetViewProjectionMatrix() const {
		return GetProjectionMatrix() * GetViewMatrix();
	}
}
