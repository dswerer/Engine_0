#include "Camera.h"
#include "CameraInput.h"
#include "Mesh.h"
#include "Object.h"

#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>

using namespace dEngine;

namespace {
	void Check(bool result, const char* message) {
		if (!result) throw std::runtime_error(message);
	}

	bool Near(const glm::vec3& actual, const glm::vec3& expected) {
		return glm::length(actual - expected) < 0.0001f;
	}

	glm::vec3 ToNdc(const glm::mat4& transform, const glm::vec3& position) {
		const glm::vec4 clip = transform * glm::vec4(position, 1.0f);
		return glm::vec3(clip) / clip.w;
	}

	void CheckObjectTransform() {
		auto mesh = std::make_shared<Mesh>();
		Object first(mesh);
		const Object second(mesh);
		mesh.reset();
		Check(first.GetMesh() && first.GetMesh() == second.GetMesh(), "objects share mesh ownership");

		auto& transform = first.GetTransform();
		transform.position = {5.0f, -2.0f, 3.0f};
		transform.rotation = glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 0.0f, 1.0f));
		transform.scale = {2.0f, 3.0f, 4.0f};
		const glm::vec4 point(1.0f);
		Check(Near(glm::vec3(first.GetModelMatrix() * point), {2.0f, 0.0f, 7.0f}),
			"model applies nonuniform scale, rotation and translation in order");
		Check(Near(glm::vec3(second.GetModelMatrix() * point), glm::vec3(point)),
			"the other object's transform is independent");
	}

	void CheckProjectionAndMvp() {
		Camera camera;
		Check(camera.SetPosition({2.0f, 3.0f, 5.0f})
			&& camera.LookAt({2.0f, 3.0f, 0.0f}), "camera pose");
		Check(Near(glm::vec3(camera.GetViewMatrix() * glm::vec4(camera.GetPosition(), 1.0f)),
			glm::vec3(0.0f)), "view places the eye at the origin");
		Check(camera.SetViewportSize(800, 400)
			&& camera.SetPerspective(glm::radians(90.0f), 1.0f, 11.0f), "perspective settings");

		const glm::mat4 perspective = camera.GetProjectionMatrix();
		Check(Near(ToNdc(perspective, {2.0f, 1.0f, -1.0f}), {1.0f, -1.0f, 0.0f}),
			"perspective aspect, Y flip and Vulkan near plane");
		Check(Near(ToNdc(perspective, {0.0f, 0.0f, -11.0f}), {0.0f, 0.0f, 1.0f}),
			"perspective Vulkan far plane");

		Transform transform;
		transform.position = {2.0f, 3.0f, 1.0f};
		const Object object(std::make_shared<Mesh>(), transform);
		const glm::mat4 mvp = camera.GetViewProjectionMatrix() * object.GetModelMatrix();
		Check(Near(ToNdc(mvp, {2.0f, 1.0f, 0.0f}), {0.25f, -0.25f, 0.825f}),
			"MVP maps a local point through model, view and clip space");

		Check(camera.SetOrthographic(4.0f, 1.0f, 11.0f)
			&& camera.GetProjectionMode() == Camera::ProjectionMode::Orthographic, "orthographic settings");
		const glm::mat4 orthographic = camera.GetProjectionMatrix();
		Check(Near(ToNdc(orthographic, {4.0f, 2.0f, -1.0f}), {1.0f, -1.0f, 0.0f})
			&& Near(ToNdc(orthographic, {4.0f, 2.0f, -11.0f}), {1.0f, -1.0f, 1.0f}),
			"orthographic size stays constant with depth and uses Vulkan clip space");
		Check(!camera.SetViewportSize(0, 400)
			&& !camera.SetPerspective(0.0f, 1.0f, 11.0f)
			&& !camera.SetOrthographic(4.0f, 11.0f, 1.0f)
			&& Near(ToNdc(camera.GetProjectionMatrix(), {4.0f, 2.0f, -11.0f}), {1.0f, -1.0f, 1.0f}),
			"invalid settings leave the projection intact");
	}

	void CheckCameraInput() {
		Camera camera;
		const glm::vec3 initialForward = camera.GetForward();
		CameraInput input(camera, 2.0f);
		input.OnCursorPosition(100.0, 100.0);
		Check(Near(camera.GetForward(), initialForward), "the first cursor sample only sets the origin");
		input.OnCursorPosition(110.0, 90.0);
		const glm::vec3 forward = camera.GetForward();
		Check(forward.x > 0.0f && forward.y > 0.0f, "mouse right and up steer right and up");
		input.ResetCursor();
		input.OnCursorPosition(300.0, 300.0);
		Check(Near(camera.GetForward(), forward), "focus reset avoids a camera jump");
		input.OnScroll(1.5);
		Check(Near(camera.GetPosition(), 3.0f * forward), "scroll travels along the camera forward vector");

		const glm::vec3 worldUp(0.0f, 0.0f, 1.0f);
		Check(camera.LookAt(camera.GetPosition() + glm::vec3(0.0f, -1.0f, 0.0f), worldUp)
			&& Near(camera.GetUp(), worldUp), "camera supports a Z-up view");
		Check(!camera.LookAt(camera.GetPosition(), worldUp)
			&& !camera.LookAt(camera.GetPosition() + 2.0f * worldUp, worldUp),
			"look-at rejects a degenerate basis");
		camera.Rotate(0.0f, glm::radians(180.0f));
		Check(std::abs(glm::dot(camera.GetForward(), worldUp) - std::sin(glm::radians(89.0f))) < 0.0001f
			&& std::abs(glm::dot(camera.GetRight(), camera.GetUp())) < 0.0001f,
			"pitch clamps below the pole around the configured world up");
	}
}

int main() {
	try {
		CheckObjectTransform();
		CheckProjectionAndMvp();
		CheckCameraInput();
		std::cout << "Scene transforms PASS\n";
		return 0;
	} catch (const std::exception& error) {
		std::cerr << "Scene transforms FAIL: " << error.what() << '\n';
		return 1;
	}
}
