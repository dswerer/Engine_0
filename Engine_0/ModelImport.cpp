#include "ModelImport.h"

#include <assimp/Importer.hpp>
#include <assimp/config.h>
#include <assimp/material.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <utility>

namespace dEngine {

	namespace {
		glm::mat4 ToGlm(const aiMatrix4x4& matrix) {
			// aiMatrix4x4 行主序存储、数学上按 M*v 使用，平移在 a4/b4/c4。
			return glm::transpose(glm::make_mat4(&matrix.a1));
		}

		std::string Utf8Path(const std::filesystem::path& path) {
			const std::u8string narrow = path.u8string();
			return std::string(reinterpret_cast<const char*>(narrow.c_str()), narrow.size());
		}

		std::string SchemeOf(std::string_view path) {
			return path.substr(0, 5) == "pack:" ? "pack:" : "";
		}

		std::string BodyOf(std::string_view path) {
			return std::string(path.substr(SchemeOf(path).size()));
		}

		std::string ExtensionOf(std::string_view body) {
			const size_t dot = body.find_last_of('.');
			const size_t slash = body.find_last_of('/');
			if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash))
				return {};
			return std::string(body.substr(dot + 1));
		}

		// 目录 + 相对路径；".." 在逻辑根内折叠，越界或绝对路径返回空串。
		std::string JoinLogical(std::string_view directory, std::string_view relative) {
			std::string rel(relative);
			std::replace(rel.begin(), rel.end(), '\\', '/');
			if (rel.empty()) return {};
			if (rel.front() == '/' || (rel.size() > 1 && rel[1] == ':')) return {};

			std::vector<std::string> parts;
			auto append = [&parts](std::string_view text) {
				size_t start = 0;
				while (start <= text.size()) {
					const size_t end = text.find('/', start);
					const std::string_view piece = text.substr(start,
						end == std::string_view::npos ? std::string_view::npos : end - start);
					if (piece.empty() || piece == ".") {
					}
					else if (piece == "..") {
						if (!parts.empty()) parts.pop_back();
					}
					else {
						parts.emplace_back(piece);
					}
					if (end == std::string_view::npos) break;
					start = end + 1;
				}
			};
			append(directory);
			append(rel);

			std::string joined;
			for (const std::string& part : parts) {
				if (!joined.empty()) joined += '/';
				joined += part;
			}
			return joined;
		}

		std::string StemOf(std::string_view logical) {
			const size_t slash = logical.find_last_of('/');
			std::string_view name = slash == std::string_view::npos ? logical : logical.substr(slash + 1);
			const size_t dot = name.find_last_of('.');
			if (dot != std::string_view::npos) name = name.substr(0, dot);
			return std::string(name);
		}

		float SignOfDot(const glm::vec3& normal, const glm::vec3& tangent, const glm::vec3& bitangent) {
			const float value = glm::dot(glm::cross(normal, tangent), bitangent);
			if (!std::isfinite(value) || std::abs(value) < 1e-8f) return 0.0f;
			return value < 0.0f ? -1.0f : 1.0f;
		}

		class TextureCollector {
		public:
			TextureCollector(ModelImportResult& result, const ContentResolver& resolver,
				const aiScene& scene, std::string scheme, std::string directory)
				: m_result(result), m_resolver(resolver), m_scene(scene),
				  m_scheme(std::move(scheme)), m_directory(std::move(directory)) {}

			uint32_t FromMaterialPath(const aiString& path, ModelTextureRole role) {
				const std::string raw = path.C_Str();
				if (raw.empty()) return kModelMaterialNone;
				if (raw.front() == '*') {
					const long index = std::strtol(raw.c_str() + 1, nullptr, 10);
					if (index < 0 || static_cast<size_t>(index) >= m_scene.mNumTextures)
						return WarnNone("材质引用的内嵌贴图下标越界：" + raw);
					return FromEmbedded(static_cast<uint32_t>(index), role);
				}
				return FromExternal(raw, role);
			}

		private:
			ModelImportResult& m_result;
			const ContentResolver& m_resolver;
			const aiScene& m_scene;
			std::string m_scheme;
			std::string m_directory;
			std::map<uint32_t, uint32_t> m_embedded; // 场景贴图下标 → Model::textures 下标

			uint32_t WarnNone(std::string message) {
				m_result.warnings.push_back(std::move(message));
				return kModelMaterialNone;
			}

			uint32_t FromEmbedded(uint32_t sceneIndex, ModelTextureRole role) {
				const auto found = m_embedded.find(sceneIndex);
				if (found != m_embedded.end()) return found->second;

				const aiTexture& texture = *m_scene.mTextures[sceneIndex];
				if (texture.mHeight != 0) {
					return WarnNone("内嵌未压缩贴图（" + std::to_string(texture.mWidth) + "x"
						+ std::to_string(texture.mHeight) + "）v1 不支持，已忽略");
				}
				const uint32_t modelIndex = static_cast<uint32_t>(m_result.model.textures.size());
				ModelTexture entry;
				entry.name = texture.mFilename.length != 0
					? texture.mFilename.C_Str()
					: "embedded_" + std::to_string(sceneIndex);
				entry.ref.embeddedIndex = static_cast<int32_t>(modelIndex);
				entry.role = role;

				ModelEncodedTexture encoded;
				encoded.index = modelIndex;
				const auto* bytes = reinterpret_cast<const std::byte*>(texture.pcData);
				encoded.encoded.assign(bytes, bytes + texture.mWidth);
				m_result.encodedTextures.push_back(std::move(encoded));
				m_result.model.textures.push_back(std::move(entry));
				m_embedded.emplace(sceneIndex, modelIndex);
				return modelIndex;
			}

			uint32_t FromExternal(const std::string& relative, ModelTextureRole role) {
				const std::string joined = JoinLogical(m_directory, relative);
				if (joined.empty())
					return WarnNone("贴图路径无法在逻辑根内表达，已忽略：" + relative);
				const std::string logical = ContentResolver::NormalizePath(m_scheme + joined);
				if (logical.empty())
					return WarnNone("贴图路径非法，已忽略：" + relative);
				if (!m_resolver.Exists(logical))
					return WarnNone("找不到贴图，已忽略：" + logical);

				for (size_t i = 0; i < m_result.model.textures.size(); ++i) {
					if (!m_result.model.textures[i].ref.IsEmbedded()
						&& m_result.model.textures[i].ref.logicalPath == logical)
						return static_cast<uint32_t>(i);
				}
				const uint32_t modelIndex = static_cast<uint32_t>(m_result.model.textures.size());
				ModelTexture entry;
				entry.name = StemOf(logical);
				entry.ref.logicalPath = logical;
				entry.role = role;
				m_result.model.textures.push_back(std::move(entry));
				return modelIndex;
			}
		};

		std::optional<aiString> FirstTexture(const aiMaterial& material, aiTextureType type) {
			if (material.GetTextureCount(type) == 0) return std::nullopt;
			aiString path;
			if (material.GetTexture(type, 0, &path) != AI_SUCCESS || path.length == 0)
				return std::nullopt;
			return path;
		}

		void AssignTexture(ModelMaterial& out, ModelTextureRole role, uint32_t index) {
			out.textures[static_cast<size_t>(role)] = index;
		}

		ModelMaterial ConvertMaterial(const aiMaterial& source, TextureCollector& textures) {
			ModelMaterial material;
			material.name = source.GetName().C_Str();

			aiColor4D baseColor;
			if (source.Get(AI_MATKEY_BASE_COLOR, baseColor) != AI_SUCCESS
				&& source.Get(AI_MATKEY_COLOR_DIFFUSE, baseColor) != AI_SUCCESS)
				baseColor = aiColor4D(1.0f, 1.0f, 1.0f, 1.0f);
			material.baseColorFactor = glm::vec4(baseColor.r, baseColor.g, baseColor.b, baseColor.a);

			ai_real value = 1.0f;
			if (source.Get(AI_MATKEY_METALLIC_FACTOR, value) == AI_SUCCESS)
				material.metallicFactor = static_cast<float>(value);
			if (source.Get(AI_MATKEY_ROUGHNESS_FACTOR, value) == AI_SUCCESS)
				material.roughnessFactor = static_cast<float>(value);

			aiColor3D emissive;
			if (source.Get(AI_MATKEY_COLOR_EMISSIVE, emissive) == AI_SUCCESS)
				material.emissiveFactor = glm::vec3(emissive.r, emissive.g, emissive.b);

			if (const auto path = FirstTexture(source, aiTextureType_BASE_COLOR))
				AssignTexture(material, ModelTextureRole::BaseColor,
					textures.FromMaterialPath(*path, ModelTextureRole::BaseColor));
			else if (const auto diffuse = FirstTexture(source, aiTextureType_DIFFUSE))
				AssignTexture(material, ModelTextureRole::BaseColor,
					textures.FromMaterialPath(*diffuse, ModelTextureRole::BaseColor));

			// glTF 的 metallicRoughness 在这几个类型间因 Assimp 版本而异，按优先级取第一个。
			if (const auto path = FirstTexture(source, aiTextureType_METALNESS))
				AssignTexture(material, ModelTextureRole::MetallicRoughness,
					textures.FromMaterialPath(*path, ModelTextureRole::MetallicRoughness));
			else if (const auto path = FirstTexture(source, aiTextureType_DIFFUSE_ROUGHNESS))
				AssignTexture(material, ModelTextureRole::MetallicRoughness,
					textures.FromMaterialPath(*path, ModelTextureRole::MetallicRoughness));
			else if (const auto path = FirstTexture(source, aiTextureType_UNKNOWN))
				AssignTexture(material, ModelTextureRole::MetallicRoughness,
					textures.FromMaterialPath(*path, ModelTextureRole::MetallicRoughness));

			if (const auto path = FirstTexture(source, aiTextureType_NORMAL_CAMERA))
				AssignTexture(material, ModelTextureRole::Normal,
					textures.FromMaterialPath(*path, ModelTextureRole::Normal));
			else if (const auto path = FirstTexture(source, aiTextureType_NORMALS))
				AssignTexture(material, ModelTextureRole::Normal,
					textures.FromMaterialPath(*path, ModelTextureRole::Normal));

			if (const auto path = FirstTexture(source, aiTextureType_AMBIENT_OCCLUSION))
				AssignTexture(material, ModelTextureRole::Occlusion,
					textures.FromMaterialPath(*path, ModelTextureRole::Occlusion));

			if (const auto path = FirstTexture(source, aiTextureType_EMISSION_COLOR))
				AssignTexture(material, ModelTextureRole::Emissive,
					textures.FromMaterialPath(*path, ModelTextureRole::Emissive));
			else if (const auto path = FirstTexture(source, aiTextureType_EMISSIVE))
				AssignTexture(material, ModelTextureRole::Emissive,
					textures.FromMaterialPath(*path, ModelTextureRole::Emissive));

			return material;
		}

		// 一个 aiMesh → 单流交错 Mesh；失败时 error 说明原因。
		bool BuildMesh(const aiMesh& source, const ModelImportOptions& options,
			std::vector<std::string>& warnings, std::string& error, ModelMesh& out) {
			const bool hasNormals = source.mNormals != nullptr;
			const bool hasTangents = source.mTangents != nullptr && hasNormals;
			const bool hasBitangents = hasTangents && source.mBitangents != nullptr;
			const bool hasUV = source.mTextureCoords[0] != nullptr && source.mNumUVComponents[0] >= 2;
			const uint32_t uvComponents = hasUV ? std::min<uint32_t>(3, source.mNumUVComponents[0]) : 0;
			const bool hasColor = source.mColors[0] != nullptr;

			if (!hasNormals)
				warnings.push_back("网格[" + std::string(source.mName.C_Str()) + "] 缺少法线，已填 (0,1,0)");
			for (unsigned int channel = 1; channel < AI_MAX_NUMBER_OF_TEXTURECOORDS; ++channel) {
				if (source.mTextureCoords[channel] != nullptr) {
					warnings.push_back("网格[" + std::string(source.mName.C_Str())
						+ "] 只导入 TexCoord0，其余通道被忽略");
					break;
				}
			}

			uint32_t stride = 12;
			if (hasNormals) stride += 12;
			if (hasTangents) stride += 16;
			if (hasUV) stride += 4 * uvComponents;
			if (hasColor) stride += 16;

			std::vector<float> vertices;
			vertices.reserve(static_cast<size_t>(source.mNumVertices) * (stride / 4));
			for (unsigned int v = 0; v < source.mNumVertices; ++v) {
				const aiVector3D& position = source.mVertices[v];
				const float x = position.x * options.unitScale;
				const float y = position.y * options.unitScale;
				const float z = position.z * options.unitScale;
				if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
					error = "网格[" + std::string(source.mName.C_Str()) + "] 的位置包含 NaN 或无穷大，顶点 "
						+ std::to_string(v);
					return false;
				}
				vertices.push_back(x);
				vertices.push_back(y);
				vertices.push_back(z);

				glm::vec3 normal(0.0f, 1.0f, 0.0f);
				if (hasNormals) {
					const aiVector3D& n = source.mNormals[v];
					normal = glm::vec3(n.x, n.y, n.z);
					const float length = glm::length(normal);
					normal = length > 1e-8f ? normal / length : glm::vec3(0.0f, 1.0f, 0.0f);
				}
				vertices.push_back(normal.x);
				vertices.push_back(normal.y);
				vertices.push_back(normal.z);

				if (hasTangents) {
					const aiVector3D& t = source.mTangents[v];
					glm::vec3 tangent(t.x, t.y, t.z);
					const float length = glm::length(tangent);
					tangent = length > 1e-8f ? tangent / length : glm::vec3(1.0f, 0.0f, 0.0f);
					float w = 1.0f;
					if (hasBitangents) {
						const aiVector3D& b = source.mBitangents[v];
						const float sign = SignOfDot(normal, tangent, glm::vec3(b.x, b.y, b.z));
						if (sign == 0.0f) {
							warnings.push_back("网格[" + std::string(source.mName.C_Str())
								+ "] 的法线/切线退化，切线 w 取 +1");
						}
						else {
							w = sign;
						}
					}
					vertices.push_back(tangent.x);
					vertices.push_back(tangent.y);
					vertices.push_back(tangent.z);
					vertices.push_back(w);
				}

				if (hasUV) {
					const aiVector3D& uv = source.mTextureCoords[0][v];
					for (uint32_t c = 0; c < uvComponents; ++c) {
						const float value = c == 0 ? uv.x : (c == 1 ? uv.y : uv.z);
						if (!std::isfinite(value)) {
							error = "网格[" + std::string(source.mName.C_Str()) + "] 的 UV 包含 NaN 或无穷大";
							return false;
						}
						vertices.push_back(value);
					}
				}

				if (hasColor) {
					const aiColor4D& color = source.mColors[0][v];
					vertices.push_back(color.r);
					vertices.push_back(color.g);
					vertices.push_back(color.b);
					vertices.push_back(color.a);
				}
			}

			std::vector<uint32_t> indices;
			indices.reserve(static_cast<size_t>(source.mNumFaces) * 3);
			for (unsigned int f = 0; f < source.mNumFaces; ++f) {
				const aiFace& face = source.mFaces[f];
				if (face.mNumIndices != 3) {
					error = "网格[" + std::string(source.mName.C_Str()) + "] 的面不是三角形（"
						+ std::to_string(face.mNumIndices) + " 个索引），请启用 Triangulate";
					return false;
				}
				uint32_t triangle[3] = { face.mIndices[0], face.mIndices[1], face.mIndices[2] };
				if (options.flipWinding) std::swap(triangle[1], triangle[2]);
				for (uint32_t index : triangle) {
					if (index >= source.mNumVertices) {
						error = "网格[" + std::string(source.mName.C_Str()) + "] 的索引越界：" + std::to_string(index);
						return false;
					}
					indices.push_back(index);
				}
			}

			Mesh mesh;
			mesh.name = source.mName.length != 0 ? source.mName.C_Str() : "mesh";
			mesh.vertexCount = source.mNumVertices;
			mesh.layout.bindings = {{0, stride, rhi::VertexInputRate::PerVertex}};

			uint32_t offset = 0;
			mesh.layout.attributes.push_back({VertexSemantic::Position, 0, 0, rhi::VertexFormat::Float3, offset});
			offset += 12;
			if (hasNormals) {
				mesh.layout.attributes.push_back({VertexSemantic::Normal, 0, 0, rhi::VertexFormat::Float3, offset});
				offset += 12;
			}
			if (hasTangents) {
				mesh.layout.attributes.push_back({VertexSemantic::Tangent, 0, 0, rhi::VertexFormat::Float4, offset});
				offset += 16;
			}
			if (hasUV) {
				mesh.layout.attributes.push_back({VertexSemantic::TexCoord, 0, 0,
					uvComponents == 3 ? rhi::VertexFormat::Float3 : rhi::VertexFormat::Float2, offset});
				offset += 4 * uvComponents;
			}
			if (hasColor) {
				mesh.layout.attributes.push_back({VertexSemantic::Color, 0, 0, rhi::VertexFormat::Float4, offset});
			}

			std::vector<std::byte> vertexBytes(vertices.size() * sizeof(float));
			std::memcpy(vertexBytes.data(), vertices.data(), vertexBytes.size());
			mesh.vertexStreams = {{0, std::move(vertexBytes)}};

			IndexData indexData;
			indexData.type = rhi::IndexType::UInt32;
			indexData.bytes.resize(indices.size() * sizeof(uint32_t));
			std::memcpy(indexData.bytes.data(), indices.data(), indexData.bytes.size());
			mesh.indices = std::move(indexData);

			Submesh submesh;
			submesh.name = mesh.name;
			submesh.topology = options.patchControlPoints == 0
				? rhi::PrimitiveTopology::TriangleList
				: rhi::PrimitiveTopology::PatchList;
			submesh.patchControlPoints = options.patchControlPoints == 0 ? 3 : options.patchControlPoints;
			submesh.range = IndexedRange{0, static_cast<uint32_t>(indices.size()), 0};
			submesh.materialSlot = 0;
			mesh.submeshes = {submesh};

			if (!mesh.RecalculateBounds(&error)) return false;

			out.mesh = std::move(mesh);
			return true;
		}

		// Assimp 的 glTF 导入器会补一个空默认材质；按实际引用压缩材质表，避免
		// 模型里出现无人引用的空材质，同时保持 materialSlots 的语义不变。
		void CompactMaterials(Model& model) {
			std::vector<uint32_t> remap(model.materials.size(), kModelMaterialNone);
			std::vector<ModelMaterial> kept;
			for (ModelMesh& mesh : model.meshes) {
				for (uint32_t& slot : mesh.materialSlots) {
					if (slot == kModelMaterialNone) continue;
					if (slot >= model.materials.size()) {
						slot = kModelMaterialNone;
						continue;
					}
					if (remap[slot] == kModelMaterialNone) {
						remap[slot] = static_cast<uint32_t>(kept.size());
						kept.push_back(std::move(model.materials[slot]));
					}
					slot = remap[slot];
				}
			}
			model.materials = std::move(kept);
		}

		void ExpandBounds(const glm::mat4& transform, const Aabb& local, Aabb& bounds) {
			if (!local.IsValid()) return;
			for (int corner = 0; corner < 8; ++corner) {
				const glm::vec3 point(
					(corner & 1) ? local.max.x : local.min.x,
					(corner & 2) ? local.max.y : local.min.y,
					(corner & 4) ? local.max.z : local.min.z);
				const glm::vec4 world = transform * glm::vec4(point, 1.0f);
				bounds.Expand(glm::vec3(world));
			}
		}
	}

	std::optional<ModelImportResult> ImportModel(const ContentResolver& resolver,
		std::string_view logicalPath, const ModelImportOptions& options, std::string* error) {
		auto fail = [&](std::string message) -> std::optional<ModelImportResult> {
			if (error) *error = std::move(message);
			return std::nullopt;
		};

		if (!std::isfinite(options.unitScale) || options.unitScale <= 0.0f)
			return fail("unitScale 必须是有限正数");

		auto resolved = resolver.Resolve(logicalPath, error);
		if (!resolved) return std::nullopt;

		Assimp::Importer importer;
		// 点/线图元没有可表达的 Mesh 语义，直接在导入期移除（不静默变成退化三角形）。
		importer.SetPropertyInteger(AI_CONFIG_PP_SBP_REMOVE, aiPrimitiveType_POINT | aiPrimitiveType_LINE);

		unsigned int flags = aiProcess_Triangulate | aiProcess_SortByPType | aiProcess_FindInvalidData;
		if (options.generateSmoothNormals) flags |= aiProcess_GenSmoothNormals;
		if (options.calculateTangentSpace) flags |= aiProcess_CalcTangentSpace;
		if (options.flipUVs) flags |= aiProcess_FlipUVs;
		if (options.flipWinding) flags |= aiProcess_FlipWindingOrder;

		const aiScene* scene = nullptr;
		if (resolved->kind == ContentResolver::Resolved::Kind::File) {
			if (!resolved->absolutePath) return fail("文件源缺少绝对路径");
			const std::string path = Utf8Path(*resolved->absolutePath);
			scene = importer.ReadFile(path.c_str(), flags);
		}
		else {
			auto bytes = resolver.ReadBinary(logicalPath, error);
			if (!bytes) return std::nullopt;
			const std::string hint = ExtensionOf(BodyOf(logicalPath));
			scene = importer.ReadFileFromMemory(bytes->data(), bytes->size(), flags, hint.c_str());
		}
		if (scene == nullptr)
			return fail("Assimp 导入失败：" + std::string(importer.GetErrorString()));

		ModelImportResult result;
		result.model.name = StemOf(BodyOf(logicalPath));
		const std::string scheme = SchemeOf(logicalPath);
		const std::string body = BodyOf(logicalPath);
		const size_t slash = body.find_last_of('/');
		const std::string directory = slash == std::string::npos ? std::string() : body.substr(0, slash);

		TextureCollector textures(result, resolver, *scene, scheme, directory);

		result.model.materials.reserve(scene->mNumMaterials);
		for (unsigned int i = 0; i < scene->mNumMaterials; ++i)
			result.model.materials.push_back(ConvertMaterial(*scene->mMaterials[i], textures));

		std::vector<int32_t> sceneToModel(scene->mNumMeshes, -1);
		for (unsigned int i = 0; i < scene->mNumMeshes; ++i) {
			const aiMesh& source = *scene->mMeshes[i];
			const std::string label = source.mName.length != 0 ? source.mName.C_Str() : std::to_string(i);

			if (source.mNumBones > 0)
				return fail("网格[" + label + "] 含骨骼，v1 不支持蒙皮");
			if (source.mNumAnimMeshes > 0)
				return fail("网格[" + label + "] 含 Morph 目标，v1 不支持");
			if (source.mNumVertices == 0 || source.mNumFaces == 0) {
				result.warnings.push_back("网格[" + label + "] 没有三角形，已跳过");
				continue;
			}

			ModelMesh modelMesh;
			std::string meshError;
			if (!BuildMesh(source, options, result.warnings, meshError, modelMesh))
				return fail(meshError);

			uint32_t materialIndex = kModelMaterialNone;
			if (scene->mNumMaterials > 0) {
				materialIndex = source.mMaterialIndex < scene->mNumMaterials
					? source.mMaterialIndex
					: 0;
				if (source.mMaterialIndex >= scene->mNumMaterials)
					result.warnings.push_back("网格[" + label + "] 的材质下标越界，回退到材质 0");
			}
			modelMesh.materialSlots = {materialIndex};

			sceneToModel[i] = static_cast<int32_t>(result.model.meshes.size());
			result.model.meshes.push_back(std::move(modelMesh));
		}

		if (result.model.meshes.empty())
			result.warnings.push_back("模型没有可导入的三角形网格");

		// 节点树：DFS 前序扁平化，根固定为 0，children 保序。
		struct NodeBuilder {
			Model& model;
			const std::vector<int32_t>& mapping;
			float unitScale;

			uint32_t Add(const aiNode& node) {
				const uint32_t index = static_cast<uint32_t>(model.nodes.size());
				ModelNode out;
				out.name = node.mName.length != 0 ? node.mName.C_Str() : "node";
				out.localTransform = ToGlm(node.mTransformation);
				out.localTransform[3].x *= unitScale;
				out.localTransform[3].y *= unitScale;
				out.localTransform[3].z *= unitScale;
				model.nodes.push_back(std::move(out));

				for (unsigned int i = 0; i < node.mNumMeshes; ++i) {
					const unsigned int sceneMesh = node.mMeshes[i];
					if (sceneMesh >= mapping.size() || mapping[sceneMesh] < 0) continue;
					model.nodes[index].draws.push_back(
						{ static_cast<uint32_t>(mapping[sceneMesh]), 0u });
				}
				for (unsigned int i = 0; i < node.mNumChildren; ++i) {
					const uint32_t child = Add(*node.mChildren[i]);
					model.nodes[index].children.push_back(child);
				}
				return index;
			}
		};

		if (scene->mRootNode == nullptr) return fail("Assimp 场景没有根节点");
		NodeBuilder builder{result.model, sceneToModel, options.unitScale};
		builder.Add(*scene->mRootNode);
		CompactMaterials(result.model);

		if (scene->mNumAnimations > 0)
			result.warnings.push_back("动画未导入（v1 不支持），共 "
				+ std::to_string(scene->mNumAnimations) + " 段");
		if (scene->mNumCameras > 0)
			result.warnings.push_back("相机未导入");
		if (scene->mNumLights > 0)
			result.warnings.push_back("灯光未导入");

		std::vector<glm::mat4> worlds;
		std::vector<std::string> worldErrors;
		if (!result.model.ComputeWorldTransforms(worlds, &worldErrors))
			return fail("节点树无效：" + worldErrors.front());

		Aabb bounds;
		for (size_t n = 0; n < result.model.nodes.size(); ++n) {
			for (const ModelDraw& draw : result.model.nodes[n].draws) {
				const ModelMesh& modelMesh = result.model.meshes[draw.meshIndex];
				ExpandBounds(worlds[n], modelMesh.mesh.localBounds, bounds);
			}
		}
		result.model.bounds = bounds;

		std::vector<std::string> validationErrors;
		if (!result.model.Validate(&validationErrors)) {
			std::string joined;
			for (const std::string& message : validationErrors) {
				if (!joined.empty()) joined += "; ";
				joined += message;
			}
			return fail("导入结果未通过校验：" + joined);
		}

		return result;
	}

}
