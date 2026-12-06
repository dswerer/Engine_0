#pragma once

#include "Camera.h"

#include <glm/vec2.hpp>
#include <optional>

namespace dEngine {

	// 默认鼠标回调。窗口层转发光标、滚轮和焦点事件。
	class CameraInput {
	public:
		explicit CameraInput(Camera& camera, float scrollStep = 0.5f)
			: m_camera(camera), m_scrollStep(scrollStep) {}

		Camera& GetCamera() const { return m_camera; }

		void OnCursorPosition(double x, double y) {
			const glm::dvec2 cursor(x, y);
			if (m_previousCursor) {
				const glm::dvec2 delta = cursor - *m_previousCursor;
				m_camera.Rotate(glm::radians(-0.1f * static_cast<float>(delta.x)),
					glm::radians(-0.1f * static_cast<float>(delta.y)));
			}
			m_previousCursor = cursor;
		}

		void OnScroll(double yOffset) {
			m_camera.MoveForward(m_scrollStep * static_cast<float>(yOffset));
		}

		void ResetCursor() { m_previousCursor.reset(); }

	private:
		Camera& m_camera;
		float m_scrollStep;
		std::optional<glm::dvec2> m_previousCursor;
	};

}
