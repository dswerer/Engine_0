# cube_reflection 示例：俯视旋转立方体 + 环境贴图镜面反射

add_executable(CubeReflection
	"main.cpp"
	"CubeMesh.h"
	"${CMAKE_CURRENT_SOURCE_DIR}/../../Camera.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/../../Mesh.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/../../MeshDrawData.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/../../MeshGpu.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/../../MeshRenderGraph.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/../../RenderGraph.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/../../RenderGraphBuilder.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/../../RenderGraphNodes.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/../../ContentResolver.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/../../AssetCatalog.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/../../AssetPack.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/../../AssetLoader.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/../../ImageUpload.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/../../StbImageImpl.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/../../ShaderLibrary.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/../../rhi/RHI.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/../../vmaExporter.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/../../external/spv_reflect/spirv_reflect.c")

find_package(Vulkan REQUIRED)
find_package(glfw3 REQUIRED)
find_package(glm REQUIRED)

target_include_directories(CubeReflection PRIVATE
	"${CMAKE_CURRENT_SOURCE_DIR}/../.."
	"${CMAKE_CURRENT_SOURCE_DIR}/../../external")

set_property(TARGET CubeReflection PROPERTY CXX_STANDARD 20)
set_property(TARGET CubeReflection PROPERTY CXX_STANDARD_REQUIRED ON)

# GPU verification is opt-in so ordinary CPU tests do not require a Vulkan device.
option(ENGINE0_ENABLE_GPU_TESTS "Register CubeReflection Vulkan smoke tests with CTest" OFF)
if(BUILD_TESTING AND ENGINE0_ENABLE_GPU_TESTS)
	add_test(NAME mesh.gpu_smoke COMMAND CubeReflection --smoke 3)
	add_test(NAME scene.gpu_orthographic COMMAND CubeReflection --smoke 3 --orthographic)
	set_tests_properties(mesh.gpu_smoke scene.gpu_orthographic PROPERTIES LABELS gpu TIMEOUT 60
		WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")
endif()

if (MSVC)
	target_compile_options(CubeReflection PRIVATE /utf-8)
endif()

target_compile_definitions(CubeReflection PRIVATE
	SPIRV_REFLECT_USE_SYSTEM_SPIRV_H
	CUBE_REFLECTION_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../assets")

target_link_libraries(CubeReflection PRIVATE
	Vulkan::Vulkan
	glfw
	glm::glm)
	if(TARGET Engine0ShaderCompile)
		target_link_libraries(CubeReflection PRIVATE Engine0ShaderCompile)
	endif()

# ---- Shader 编译：GLSL -> SPIR-V（glslc，Vulkan SDK 自带）----
set(CUBE_REFLECTION_SHADER_DIR "${CMAKE_BINARY_DIR}/cube_reflection_shaders")
set(CUBE_REFLECTION_SHADER_SOURCES
	"${CMAKE_CURRENT_SOURCE_DIR}/shaders/fullscreen.vert"
	"${CMAKE_CURRENT_SOURCE_DIR}/shaders/cube.vert"
	"${CMAKE_CURRENT_SOURCE_DIR}/shaders/cube.frag"
	"${CMAKE_CURRENT_SOURCE_DIR}/shaders/composite.frag"
	"${CMAKE_CURRENT_SOURCE_DIR}/shaders/composite_heap.frag")

engine0_write_shader_manifest("${CUBE_REFLECTION_SHADER_DIR}/shaders.manifest.json" ${CUBE_REFLECTION_SHADER_SOURCES})

if (Vulkan_GLSLC_EXECUTABLE)
	set(CUBE_REFLECTION_GLSLC "${Vulkan_GLSLC_EXECUTABLE}")
else()
	find_program(CUBE_REFLECTION_GLSLC glslc HINTS "$ENV{VULKAN_SDK}/Bin")
endif()

if (CUBE_REFLECTION_GLSLC)
	set(CUBE_REFLECTION_SPIRV_OUTPUTS "")
	foreach(src ${CUBE_REFLECTION_SHADER_SOURCES})
		get_filename_component(name "${src}" NAME_WE)
		get_filename_component(ext "${src}" EXT)
		set(out "${CUBE_REFLECTION_SHADER_DIR}/${name}${ext}.spv")
		add_custom_command(
			OUTPUT "${out}"
			COMMAND "${CMAKE_COMMAND}" -E make_directory "${CUBE_REFLECTION_SHADER_DIR}"
			COMMAND "${CUBE_REFLECTION_GLSLC}" --target-env=vulkan1.3 "${src}" -o "${out}"
			DEPENDS "${src}"
			VERBATIM)
		list(APPEND CUBE_REFLECTION_SPIRV_OUTPUTS "${out}")
	endforeach()
	add_custom_target(CubeReflectionShaders ALL DEPENDS ${CUBE_REFLECTION_SPIRV_OUTPUTS})
	add_dependencies(CubeReflection CubeReflectionShaders)
	target_compile_definitions(CubeReflection PRIVATE
		CUBE_REFLECTION_SHADER_DIR="${CUBE_REFLECTION_SHADER_DIR}")
else()
	message(WARNING "未找到 glslc，cube_reflection 示例的着色器不会被编译")
endif()
