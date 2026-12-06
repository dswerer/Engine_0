#pragma once
#include "ContentResolver.h"
#include "Model.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dEngine {

	// 导入选项：所有"源数据不明确"的猜测都必须显式打开，默认保留源文件语义。
	struct ModelImportOptions {
		float       unitScale             = 1.0f;  // 乘位置与节点平移；默认不猜单位
		bool        flipUVs               = false; // glTF=false，OBJ=true（与上传侧 flipY 配对）
		bool        generateSmoothNormals = true;
		bool        calculateTangentSpace = true;
		bool        flipWinding           = false;
		uint32_t    patchControlPoints    = 0;     // 0=TriangleList，3=PatchList（retrieve 用）
		std::string textureRoot;                   // 外部贴图根覆盖；空=模型所在目录
	};

	// 内嵌贴图的原始压缩字节；index 是 Model::textures 的下标，上传后即可释放。
	struct ModelEncodedTexture {
		uint32_t               index = 0;
		std::vector<std::byte> encoded;
	};

	struct ModelImportResult {
		Model                            model;
		std::vector<ModelEncodedTexture> encodedTextures;
		std::vector<std::string>         warnings;
	};

	// 全有或全无：无法表达的情况返回 nullopt 并写 error；可降级的写 warnings 继续。
	// 返回前会调用 Model::Validate；不通过时同样返回 nullopt。
	// 文件源用 Assimp 默认 IO 读取同目录副文件；pack: 源用 ReadFileFromMemory，副文件缺口记 warning。
	std::optional<ModelImportResult> ImportModel(const ContentResolver& resolver,
		std::string_view logicalPath,
		const ModelImportOptions& options = {},
		std::string* error = nullptr);

}
