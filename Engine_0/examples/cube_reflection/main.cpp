#define NOMINMAX
#define WIN32_LEAN_AND_MEAN

#include "RenderGraphAbstracted.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphNodes.h"
#include "ContentResolver.h"
#include "ShaderLibrary.h"
#include "rhi/RHI.h"
#include "MeshGpu.h"
#include "MeshRenderGraph.h"
#include "CubeMesh.h"
#include "Camera.h"
#include "CameraInput.h"
#include "Object.h"

#include "stb_image/stb_image.h"
#include "stb_image/stb_image_write.h"

#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>
#undef CreateSemaphore

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#ifndef CUBE_REFLECTION_SHADER_DIR
#define CUBE_REFLECTION_SHADER_DIR "cube_reflection_shaders"
#endif
#ifndef CUBE_REFLECTION_ASSET_DIR
#define CUBE_REFLECTION_ASSET_DIR "../../assets"
#endif

using namespace dEngine;
using namespace std;

namespace {

constexpr uint32_t kWidth = 1280;
constexpr uint32_t kHeight = 720;
constexpr float    kFovY = 45.0f;
constexpr float    kNearPlane = 0.1f;
constexpr float    kFarPlane = 100.0f;
constexpr float    kOrthoHeight = 3.2f;

struct Options {
	bool     smoke = false;
	bool     limitFrames = false;
	bool     orthographic = false;
	uint32_t frames = 30;
};

struct SceneUniforms {
	glm::mat4 viewProj;
	glm::mat4 model;
	glm::vec4 camPosition;
	glm::vec4 camRight;
	glm::vec4 camUp;
	glm::vec4 camForward;
	glm::vec4 resolution; // xy 为像素尺寸，z 为 tan(fov/2)（正交时为 0），w 为正交标志
};
static_assert(sizeof(SceneUniforms) == 208, "SceneUniforms 必须与 GLSL std140 布局一致");

void SetCubeProjection(Camera& camera, bool orthographic) {
	if (orthographic)
		camera.SetOrthographic(kOrthoHeight, kNearPlane, kFarPlane);
	else
		camera.SetPerspective(glm::radians(kFovY), kNearPlane, kFarPlane);
}

// 用一次性 Host + Transfer 通道把全景图上传为 ShaderReadOnly 采样纹理
unique_ptr<rhi::Image> UploadEnvironment(rhi::Device& device, const string& path) {
	int texW = 0, texH = 0, texChannels = 0;
	stbi_uc* pixels = stbi_load(path.c_str(), &texW, &texH, &texChannels, STBI_rgb_alpha);
	if (pixels == nullptr) {
		cerr << "环境贴图加载失败: " << path << "\n";
		return nullptr;
	}
	const uint64_t bytes = static_cast<uint64_t>(texW) * static_cast<uint64_t>(texH) * 4ull;

	rhi::ImageCreateInfo envInfo;
	envInfo.width = static_cast<uint32_t>(texW);
	envInfo.height = static_cast<uint32_t>(texH);
	envInfo.format = rhi::ImageFormat::RGBA8;
	envInfo.usage = rhi::ImageUsage::Sampled;
	auto env = device.UploadImage(pixels, bytes, envInfo);
	stbi_image_free(pixels);
	if (env == nullptr)
		return nullptr;

	cout << "Environment texture uploaded: " << path << " " << texW << "x" << texH
	     << " ch=" << texChannels << "\n";
	return env;
}

bool BuildFrameGraph(RenderGraph& graph, const MeshGpu& cubeMesh,
	const rhi::Image* envTexture, const rhi::Image* backbuffer, bool smoke, bool useHeap) {
	RenderGraphBuilder builder;

	BufferDesc uboDesc;
	uboDesc.size = sizeof(SceneUniforms);
	uboDesc.usage = rhi::BufferUsage::Uniform;
	uboDesc.memory = rhi::BufferMemory::HostVisible;
	builder.DeclareBufferResource("SceneUniforms", uboDesc);

	ImageOptions envOptions;
	envOptions.initialLayout = rhi::ImageLayout::ShaderReadOnly;
	envOptions.crossFrame = true;
	builder.DeclareImageResource("EnvTexture", envTexture, envOptions);

	ImageDesc sceneDesc;
	sceneDesc.width = kWidth;
	sceneDesc.height = kHeight;
	sceneDesc.format = ImageFormat::RGBA8;
	builder.DeclareImageResource("SceneColor", sceneDesc);

	ImageDesc depthDesc;
	depthDesc.width = kWidth;
	depthDesc.height = kHeight;
	depthDesc.format = ImageFormat::D32F;
	builder.DeclareImageResource("Depth", depthDesc);

	if (smoke) {
		ImageDesc backDesc;
		backDesc.width = kWidth;
		backDesc.height = kHeight;
		backDesc.format = ImageFormat::RGBA8;
		builder.DeclareImageResource("Backbuffer", backDesc);
	}
	else {
		ImageOptions backOptions;
		backOptions.initialLayout = rhi::ImageLayout::Undefined;
		builder.DeclareImageResource("Backbuffer", backbuffer, backOptions);
	}

	builder.DeclarePass("UpdateScene", {}, { "SceneUniforms" }, Pass::Host, HostPassDesc{});

	rhi::SamplerDesc envSampler = rhi::SamplerDesc::Linear(rhi::SamplerAddressMode::Repeat);
	envSampler.addressV = rhi::SamplerAddressMode::ClampToEdge;
	envSampler.addressW = rhi::SamplerAddressMode::ClampToEdge;

	// 环境贴图进入静态纹理堆（slot 0），Composite 通过绑定数组采样
	if (useHeap && envTexture != nullptr)
		builder.DeclareStaticTexture("EnvTexture", envTexture, {},
			rhi::ImageFormat::None, envSampler, "skyview");

	RenderPassDesc cubeDesc;
	{
		AttachmentBinding color;
		color.resourceName = "SceneColor";
		color.slot = 0;
		color.load = LoadOp::Clear;
		color.clear.value = std::array<float, 4>{ 0.0f, 0.0f, 0.0f, 0.0f };
		cubeDesc.attachments.push_back(color);

		AttachmentBinding depth;
		depth.resourceName = "Depth";
		depth.usage = Usage::DepthStencilAttachment;
		depth.load = LoadOp::Clear;
		depth.clear.value = DepthStencilValue{ 1.0f, 0 };
		depth.store = StoreOp::DontCare;
		cubeDesc.attachments.push_back(depth);

		cubeDesc.pipeline.shaderRefs = { "cube.vert", "cube.frag" };
		cubeDesc.pipeline.cullMode = CullMode::None;
		cubeDesc.pipeline.depthStencil.depthTestEnable = true;
		cubeDesc.pipeline.depthStencil.depthWriteEnable = true;
		cubeDesc.pipeline.depthStencil.depthCompareOp = CompareOp::LessEqual;

		cubeDesc.shaderBindings = {
			ShaderBinding::Uniform("SceneUniforms"),
			ShaderBinding::Sampled("EnvTexture", envSampler) };
	}
	const vector<MeshShaderInput> cubeInputs = {
		{VertexSemantic::Position, 0, 0, rhi::VertexFormat::Float3},
		{VertexSemantic::Normal, 0, 1, rhi::VertexFormat::Float3}
	};
	string meshError;
	const auto cubeDraw = BindMeshGeometry(builder, cubeDesc, "CubeGeometry", cubeMesh, 0, cubeInputs, &meshError);
	if (!cubeDraw) {
		cerr << meshError << '\n';
		return false;
	}
	// 顶点和索引缓冲的读依赖由绑定描述导出。
	builder.DeclarePass("Cube", Pass::Render, std::move(cubeDesc));

	RenderPassDesc compositeDesc;
	{
		AttachmentBinding color;
		color.resourceName = "Backbuffer";
		color.slot = 0;
		color.load = LoadOp::DontCare;
		color.store = StoreOp::Store;
		compositeDesc.attachments.push_back(color);

		compositeDesc.pipeline.shaderRefs = useHeap
			? std::vector<std::string>{ "fullscreen.vert", "composite_heap.frag" }
			: std::vector<std::string>{ "fullscreen.vert", "composite.frag" };
		compositeDesc.pipeline.cullMode = CullMode::None;
		compositeDesc.pipeline.depthStencil.depthTestEnable = false;
		compositeDesc.bindStaticHeap = useHeap;

		compositeDesc.shaderBindings = {
			ShaderBinding::Uniform("SceneUniforms"),
			ShaderBinding::Sampled("SceneColor", rhi::SamplerDesc::Nearest()) };
		if (!useHeap)
			compositeDesc.shaderBindings.push_back(ShaderBinding::Sampled("EnvTexture", envSampler));
	}
	// 走静态堆时，EnvTexture 的访问不在图的拓扑里（堆状态由声明保证 ShaderReadOnly），
	// 不能把它留在读集中，否则 Usage::Auto 会把它转到 General，与堆描述符布局冲突。
	std::set<std::string> compositeReads = { "SceneUniforms", "SceneColor" };
	if (!useHeap)
		compositeReads.insert("EnvTexture");
	builder.DeclarePass("Composite", compositeReads,
		{ "Backbuffer" }, Pass::Render, compositeDesc);

	if (smoke)
		builder.DeclarePass("Capture", { "Backbuffer", "SceneColor" }, {}, Pass::Host, HostPassDesc{});
	else
		builder.DeclarePass("Present", { "Backbuffer" }, {}, Pass::Present, PresentPassDesc{});

	LowerResult lower;
	if (!builder.Build(graph, &lower)) {
		for (const auto& diagnostic : lower.diagnostics)
			cerr << "RenderGraphBuilder: " << diagnostic.message << "\n";
		return false;
	}
	graph.ProcessRegister();
	graph.GenerateSubmitSequence();
	graph.RealizeAll();

	if (useHeap && envTexture != nullptr) {
		// 重复注册同名条目会返回已有 slot，用于确认 Build 已完成堆注册
		const uint32_t envSlot = graph.RegisterStaticTexture("EnvTexture", *envTexture);
		cout << "Static texture heap ok: slot=" << envSlot << "\n";
	}

	static_cast<RenderPass*>(graph.FindPass("Cube"))->SetDraw(*cubeDraw);
	DrawSource fullscreenDraw;
	fullscreenDraw.count = 3;
	static_cast<RenderPass*>(graph.FindPass("Composite"))->SetDraw(fullscreenDraw);
	return true;
}

} // namespace

int main(int argc, char** argv) {
	Options options;
	for (int i = 1; i < argc; ++i) {
		if (std::strcmp(argv[i], "--smoke") == 0) {
			options.smoke = true;
			options.limitFrames = true;
			if (i + 1 < argc) {
				const int n = std::atoi(argv[i + 1]);
				if (n > 0) {
					options.frames = static_cast<uint32_t>(n);
					++i;
				}
			}
		}
		else if (std::strcmp(argv[i], "--frames") == 0) {
			if (i + 1 >= argc || std::atoi(argv[i + 1]) <= 0) {
				cerr << "--frames 需要正整数\n";
				return 2;
			}
			options.frames = static_cast<uint32_t>(std::atoi(argv[++i]));
			options.limitFrames = true;
		}
		else if (std::strcmp(argv[i], "--orthographic") == 0) {
			options.orthographic = true;
		}
	}

	auto mesh = make_shared<Mesh>(examples::CreateCubeMesh(examples::CubeVertexStreams::Separate));
	string meshError;
	if (!mesh->RecalculateBounds(&meshError)) {
		cerr << meshError << '\n';
		return 1;
	}
	Object cube(std::move(mesh));
	const Mesh& cubeMesh = *cube.GetMesh();

	const string shaderDir = CUBE_REFLECTION_SHADER_DIR;
	const string assetDir = CUBE_REFLECTION_ASSET_DIR;

	GLFWwindow* window = nullptr;
	bool glfwInitialized = false;
	if (!options.smoke) {
		if (!glfwInit()) {
			cerr << "glfwInit 失败\n";
			return 1;
		}
		glfwInitialized = true;
		glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
		glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
		const string title = "Engine_0 Mesh: " + cubeMesh.name + " | " + to_string(cubeMesh.vertexCount)
			+ " vertices | " + to_string(cubeMesh.indices->IndexCount()) + " indices";
		window = glfwCreateWindow(kWidth, kHeight, title.c_str(), nullptr, nullptr);
		if (window == nullptr) {
			cerr << "窗口创建失败\n";
			glfwTerminate();
			return 1;
		}
	}

	rhi::DeviceDesc deviceDesc;
	deviceDesc.enableValidation = true;
	deviceDesc.maxFramesInFlight = 2;
	if (std::getenv("ENGINE_FORCE_FIXED_HEAP") != nullptr)
		deviceDesc.forceFixedArrayHeap = true;
	if (window != nullptr) {
		deviceDesc.nativeWindowHandle = glfwGetWin32Window(window);
		deviceDesc.width = kWidth;
		deviceDesc.height = kHeight;
	}

	auto device = rhi::Device::Create(deviceDesc);
	if (!device) {
		cerr << "Vulkan 设备创建失败\n";
		if (window) glfwDestroyWindow(window);
		if (glfwInitialized) glfwTerminate();
		return 1;
	}
	cout << "Device: " << device->DeviceName() << "\n";
	cout << "Static heap tier: "
	     << (device->GetStaticHeapTier() == rhi::StaticHeapTier::DescriptorIndexing
	         ? "bindless" : "fixed-array") << "\n";
	const bool useHeap = device->GetStaticHeapTier() != rhi::StaticHeapTier::None;

	ContentResolver assets;
	assets.Mount("shaders", shaderDir);
	assets.Mount("assets", assetDir);
	ShaderLibrary shaders(assets);
	{
		std::vector<std::string> shaderWarnings;
		if (!shaders.LoadManifest("shaders/shaders.manifest.json", &shaderWarnings)) {
			for (const auto& warning : shaderWarnings)
				cerr << "[ShaderLibrary] " << warning << "\n";
			cerr << "着色器清单加载失败\n";
			if (window) glfwDestroyWindow(window);
			if (glfwInitialized) glfwTerminate();
			return 1;
		}
	}

	auto envTexture = UploadEnvironment(*device, assetDir + "/skyview.jpg");
	if (!envTexture) {
		if (window) glfwDestroyWindow(window);
		if (glfwInitialized) glfwTerminate();
		return 1;
	}

	const auto cubeGpu = UploadMesh(*device, cubeMesh, &meshError);
	if (!cubeGpu) {
		cerr << meshError << '\n';
		if (window) glfwDestroyWindow(window);
		if (glfwInitialized) glfwTerminate();
		return 1;
	}
	cout << "Mesh: " << cubeMesh.name << " vertices=" << cubeMesh.vertexCount
	     << " indices=" << cubeMesh.indices->IndexCount() << " submeshes=" << cubeMesh.submeshes.size()
	     << " vertexStreams=" << cubeMesh.vertexStreams.size() << " uploaded\n";

	Camera camera;
	camera.SetPosition({0.0f, 3.3f, 2.0f});
	camera.LookAt({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
	camera.SetViewportSize(kWidth, kHeight);
	SetCubeProjection(camera, options.orthographic);

	CameraInput cameraInput(camera);
	if (window != nullptr) {
		glfwSetWindowUserPointer(window, &cameraInput);
		glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
		glfwSetCursorPosCallback(window, [](GLFWwindow* w, double x, double y) {
			static_cast<CameraInput*>(glfwGetWindowUserPointer(w))->OnCursorPosition(x, y);
		});
		glfwSetScrollCallback(window, [](GLFWwindow* w, double, double y) {
			static_cast<CameraInput*>(glfwGetWindowUserPointer(w))->OnScroll(y);
		});
		glfwSetWindowFocusCallback(window, [](GLFWwindow* w, int) {
			static_cast<CameraInput*>(glfwGetWindowUserPointer(w))->ResetCursor();
		});
		glfwSetKeyCallback(window, [](GLFWwindow* w, int key, int, int action, int) {
			if (action != GLFW_PRESS)
				return;
			if (key == GLFW_KEY_ESCAPE) {
				glfwSetWindowShouldClose(w, GLFW_TRUE);
			} else if (key == GLFW_KEY_P) {
				auto& activeCamera = static_cast<CameraInput*>(glfwGetWindowUserPointer(w))->GetCamera();
				SetCubeProjection(activeCamera, activeCamera.GetProjectionMode() == Camera::ProjectionMode::Perspective);
			}
		});
	}

	optional<RenderGraph> graph;
	optional<rhi::Swapchain::Frame> currentFrame;
	auto swapchain = window ? device->CreateSwapchain() : nullptr;

	bool graphReady = false;
	bool captureRequested = false;
	bool captured = false;
	vector<unsigned char> capturedPixels;
	vector<unsigned char> capturedScenePixels;
	uint32_t renderedFrames = 0;

	using Clock = std::chrono::steady_clock;
	const auto startTime = Clock::now();

	while (true) {
		if (options.limitFrames && renderedFrames >= options.frames) break;
		if (window != nullptr) {
			if (glfwWindowShouldClose(window))
				break;
			glfwPollEvents();
			rhi::Swapchain::Frame frame = swapchain->AcquireNextImage();
			if (!frame.acquired)
				continue;
			currentFrame = frame;
		}
		else if (renderedFrames >= options.frames) {
			break;
		}

		if (!graphReady) {
			graph.emplace(device.get(), &shaders);
			if (!BuildFrameGraph(*graph, *cubeGpu,
				envTexture.get(), currentFrame.has_value() ? currentFrame->backbuffer : nullptr,
				options.smoke, useHeap)) {
				return 1;
			}

			if (options.smoke) {
				HostPass* capturePass = static_cast<HostPass*>(graph->FindPass("Capture"));
				capturePass->SetCallback([&](HostContext& ctx) {
					ctx.WaitForGpu();
					if (captureRequested) {
						if (void* px = ctx.ReadImage("Backbuffer")) {
							capturedPixels.resize(static_cast<size_t>(kWidth) * kHeight * 4);
							std::memcpy(capturedPixels.data(), px, capturedPixels.size());
							captured = true;
						}
						if (void* px = ctx.ReadImage("SceneColor")) {
							capturedScenePixels.resize(static_cast<size_t>(kWidth) * kHeight * 4);
							std::memcpy(capturedScenePixels.data(), px, capturedScenePixels.size());
						}
					}
					ctx.SignalGpu();
				});
			}
			graphReady = true;
		}
		else if (currentFrame.has_value()) {
			graph->RetargetBorrowedImage("Backbuffer", currentFrame->backbuffer);
		}

		const float now = options.smoke ? 0.75f : std::chrono::duration<float>(Clock::now() - startTime).count();

		cube.GetTransform().rotation = glm::angleAxis(now * 0.8f, glm::vec3(0.0f, 1.0f, 0.0f))
			* glm::angleAxis(now * 0.45f, glm::vec3(1.0f, 0.0f, 0.0f));

		const bool orthographic = camera.GetProjectionMode() == Camera::ProjectionMode::Orthographic;
		SceneUniforms uniforms;
		uniforms.viewProj = camera.GetViewProjectionMatrix();
		uniforms.model = cube.GetModelMatrix();
		uniforms.camPosition = glm::vec4(camera.GetPosition(), 1.0f);
		uniforms.camRight = glm::vec4(camera.GetRight(), 0.0f);
		uniforms.camUp = glm::vec4(camera.GetUp(), 0.0f);
		uniforms.camForward = glm::vec4(camera.GetForward(), 0.0f);
		uniforms.resolution = glm::vec4(static_cast<float>(kWidth), static_cast<float>(kHeight),
			orthographic ? 0.0f : std::tan(camera.GetVerticalFovRadians() * 0.5f),
			orthographic ? 1.0f : 0.0f);

		HostPass* update = static_cast<HostPass*>(graph->FindPass("UpdateScene"));
		update->SetCallback([uniforms](HostContext& ctx) {
			ctx.WaitForGpu();
			if (rhi::Buffer* b = ctx.WriteBuffer("SceneUniforms"))
				std::memcpy(b->Map(), &uniforms, sizeof(uniforms));
			ctx.SignalGpu();
		});

		if (options.smoke)
			captureRequested = (renderedFrames + 1 == options.frames);

		const uint32_t slot = device->BeginFrame();
		graph->BeginFrame(slot);

		if (currentFrame.has_value()) {
			graph->SubmitGraph(RenderGraph::FrameSync{
				currentFrame->ready, currentFrame->presentReady });
		}
		else {
			graph->SubmitGraph();
		}

		graph->WaitHostPasses();

		if (window != nullptr && currentFrame.has_value()) {
			swapchain->Present();
			currentFrame.reset();
		}
		device->WaitForFrame();

		++renderedFrames;
	}

	bool smokeOk = !options.smoke;
	if (options.smoke) {
		if (!captured || capturedPixels.empty() || capturedScenePixels.empty()) {
			cerr << "Cube reflection smoke FAILED: 未捕获到输出图像\n";
		}
		else {
			int minLuma = 255;
			int maxLuma = 0;
			double sumLuma = 0.0;
			for (size_t i = 0; i + 3 < capturedPixels.size(); i += 4) {
				const int luma = (int(capturedPixels[i]) + int(capturedPixels[i + 1])
					+ int(capturedPixels[i + 2])) / 3;
				minLuma = std::min(minLuma, luma);
				maxLuma = std::max(maxLuma, luma);
				sumLuma += luma;
			}
			const double meanLuma = sumLuma / (static_cast<double>(kWidth) * kHeight);
			size_t cubePixels = 0;
			for (size_t i = 3; i < capturedScenePixels.size(); i += 4)
				if (capturedScenePixels[i] > 127) ++cubePixels;

			std::filesystem::create_directories("out");
			const string outputPath = options.orthographic
				? "out/cube_reflection_orthographic_smoke.png" : "out/cube_reflection_smoke.png";
			const bool written = stbi_write_png(outputPath.c_str(), static_cast<int>(kWidth), static_cast<int>(kHeight),
				4, capturedPixels.data(), static_cast<int>(kWidth) * 4) != 0;
			smokeOk = written && maxLuma > minLuma && cubePixels > 0
				&& cubePixels < static_cast<size_t>(kWidth) * kHeight;

			cout << "Smoke image: min=" << minLuma << " max=" << maxLuma
			     << " mean=" << meanLuma << "\n";
			cout << "Mesh coverage pixels=" << cubePixels << '/' << kWidth * kHeight << '\n';
			cout << "Cube reflection smoke " << (smokeOk ? "PASS" : "FAIL") << ": " << outputPath << "\n";
		}
	}

	if (window != nullptr) {
		device->WaitIdle();
		if (swapchain) swapchain.reset();
		glfwDestroyWindow(window);
		window = nullptr;
	}
	device->WaitIdle();
	if (glfwInitialized) glfwTerminate();
	cout << "Rendered frames=" << renderedFrames << '\n';
	return smokeOk ? 0 : 1;
}
