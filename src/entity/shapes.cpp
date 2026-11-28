#include <entity/shapes.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

#include <entt/entity/registry.hpp>

namespace roj {

	namespace {

		using vec3 = glm::vec3;

		constexpr float kPi = 3.14159265358979323846f;
		constexpr float kTwoPi = 2.0f * kPi;

		struct Vertex {
			vec3 position;
			vec3 normal;
		};
		static_assert(sizeof(Vertex) == 6 * sizeof(float),
			"glm::vec3 must be tightly packed (GLM_FORCE_DEFAULT_ALIGNED_GENTYPES breaks this)");

		class MeshBuilder {
		public:
			uint32_t vertex(const vec3& p, const vec3& n) {
				const uint32_t idx = static_cast<uint32_t>(verts_.size());
				verts_.push_back({ p, n });
				return idx;
			}

			uint32_t count() const { return static_cast<uint32_t>(verts_.size()); }

			void triangle(uint32_t a, uint32_t b, uint32_t c) {
				indices_.push_back(a);
				indices_.push_back(b);
				indices_.push_back(c);
			}

			GfxMeshData build() {
				// Position(3) Normal(3) TexCoord0(2) Tangent(3) Bitangent(3), all Float: 56 bytes / vertex.
				struct PbrVertex {
					vec3 position;
					vec3 normal;
					glm::vec2 uv;
					vec3 tangent;
					vec3 bitangent;
				};
				static_assert(sizeof(PbrVertex) == 14 * sizeof(float), "PbrVertex must be tightly packed");

				std::vector<PbrVertex> out;
				out.reserve(verts_.size());
				for (const Vertex& v : verts_) {
					const vec3& p = v.position;
					const vec3& n = v.normal;

					// Planar UVs along the dominant normal axis: fine for solid colors, will seam on textures.
					const vec3 an = glm::abs(n);
					glm::vec2 uv;
					if (an.x >= an.y && an.x >= an.z) uv = { p.z, p.y };
					else if (an.y >= an.z)            uv = { p.x, p.z };
					else                              uv = { p.x, p.y };

					const vec3 helper = an.y < 0.99f ? vec3(0.f, 1.f, 0.f) : vec3(1.f, 0.f, 0.f);
					const vec3 t = glm::normalize(glm::cross(helper, n));
					const vec3 bt = glm::cross(n, t);
					out.push_back({ p, n, uv, t, bt });
				}

				GfxMeshData m;
				m.layout = {
					{ GfxVertexSemantic::Position,  GfxVertexFormat::Float, 3, false },
					{ GfxVertexSemantic::Normal,    GfxVertexFormat::Float, 3, false },
					{ GfxVertexSemantic::TexCoord0, GfxVertexFormat::Float, 2, false },
					{ GfxVertexSemantic::Tangent,   GfxVertexFormat::Float, 3, false },
					{ GfxVertexSemantic::Bitangent, GfxVertexFormat::Float, 3, false },
				};
				m.vertices.resize(out.size() * sizeof(PbrVertex));
				std::memcpy(m.vertices.data(), out.data(), m.vertices.size());
				m.indices = std::move(indices_);
				return m;
			}

		private:
			std::vector<Vertex> verts_;
			std::vector<uint32_t> indices_;
		};

		// (segU x segV) grid spanning origin .. origin + u + v, flat normal.
		// The winding is chosen automatically so the front face points along `normal`.
		void addGridFace(MeshBuilder& b, const vec3& origin, const vec3& u, const vec3& v,
			const vec3& normal, uint32_t segU, uint32_t segV)
		{
			const bool flip = glm::dot(glm::cross(u, v), normal) < 0.f;
			const uint32_t base = b.count();
			const uint32_t stride = segU + 1;

			for (uint32_t j = 0; j <= segV; ++j) {
				for (uint32_t i = 0; i <= segU; ++i) {
					b.vertex(origin + u * (float(i) / float(segU)) + v * (float(j) / float(segV)), normal);
				}
			}

			for (uint32_t j = 0; j < segV; ++j) {
				for (uint32_t i = 0; i < segU; ++i) {
					const uint32_t v00 = base + j * stride + i;
					const uint32_t v10 = v00 + 1;
					const uint32_t v01 = v00 + stride;
					const uint32_t v11 = v01 + 1;
					if (!flip) {
						b.triangle(v00, v10, v11);
						b.triangle(v00, v11, v01);
					}
					else {
						b.triangle(v00, v11, v10);
						b.triangle(v00, v01, v11);
					}
				}
			}
		}

		// Triangle-fan disc in the XZ plane at height y.
		void addDisc(MeshBuilder& b, float y, float radius, uint32_t slices, bool facesUp) {
			const vec3 n(0.f, facesUp ? 1.f : -1.f, 0.f);
			const uint32_t center = b.vertex(vec3(0.f, y, 0.f), n);
			const uint32_t ring = b.count();

			for (uint32_t j = 0; j <= slices; ++j) {
				const float t = kTwoPi * float(j) / float(slices);
				b.vertex(vec3(radius * std::cos(t), y, radius * std::sin(t)), n);
			}
			for (uint32_t j = 0; j < slices; ++j) {
				const uint32_t a = ring + j;
				const uint32_t c = ring + j + 1;
				if (facesUp) b.triangle(center, c, a);
				else         b.triangle(center, a, c);
			}
		}

		// A ring of a surface of revolution around Y. Rings are listed top to bottom.
		struct Ring {
			float y;
			float radius;    // 0 => pole (collapses to a point, its triangles are skipped)
			float nRadial;   // normal = (nRadial * cos, nY, nRadial * sin), must be normalized
			float nY;
		};

		void addLathe(MeshBuilder& b, const std::vector<Ring>& rings, uint32_t slices) {
			const uint32_t base = b.count();
			const uint32_t stride = slices + 1;   // seam vertex is duplicated to keep the index math simple

			for (const Ring& r : rings) {
				for (uint32_t j = 0; j <= slices; ++j) {
					const float t = kTwoPi * float(j) / float(slices);
					const float c = std::cos(t);
					const float s = std::sin(t);
					b.vertex(vec3(r.radius * c, r.y, r.radius * s),
						vec3(r.nRadial * c, r.nY, r.nRadial * s));
				}
			}

			for (uint32_t i = 0; i + 1 < rings.size(); ++i) {
				for (uint32_t j = 0; j < slices; ++j) {
					const uint32_t a  = base + i * stride + j;
					const uint32_t a1 = a + 1;
					const uint32_t d  = a + stride;
					const uint32_t d1 = d + 1;
					if (rings[i].radius > 0.f)     b.triangle(a, a1, d);
					if (rings[i + 1].radius > 0.f) b.triangle(a1, d1, d);
				}
			}
		}
	}

	namespace shapes {

		GfxMeshData plane(float width, float depth, uint32_t segX, uint32_t segZ) {
			MeshBuilder b;
			addGridFace(b,
				vec3(-width * 0.5f, 0.f, -depth * 0.5f),
				vec3(width, 0.f, 0.f), vec3(0.f, 0.f, depth),
				vec3(0.f, 1.f, 0.f),
				std::max(segX, 1u), std::max(segZ, 1u));
			return b.build();
		}

		GfxMeshData quad(float width, float height) {
			MeshBuilder b;
			addGridFace(b,
				vec3(-width * 0.5f, -height * 0.5f, 0.f),
				vec3(width, 0.f, 0.f), vec3(0.f, height, 0.f),
				vec3(0.f, 0.f, 1.f), 1, 1);
			return b.build();
		}

		GfxMeshData circle(float radius, uint32_t segments) {
			MeshBuilder b;
			addDisc(b, 0.f, radius, std::max(segments, 3u), true);
			return b.build();
		}

		GfxMeshData box(glm::vec3 size) {
			const vec3 h = size * 0.5f;
			const vec3 X(size.x, 0.f, 0.f);
			const vec3 Y(0.f, size.y, 0.f);
			const vec3 Z(0.f, 0.f, size.z);

			MeshBuilder b;
			addGridFace(b, vec3(+h.x, -h.y, -h.z), Z, Y, vec3(+1.f, 0.f, 0.f), 1, 1);   // +X
			addGridFace(b, vec3(-h.x, -h.y, -h.z), Z, Y, vec3(-1.f, 0.f, 0.f), 1, 1);   // -X
			addGridFace(b, vec3(-h.x, +h.y, -h.z), X, Z, vec3(0.f, +1.f, 0.f), 1, 1);   // +Y
			addGridFace(b, vec3(-h.x, -h.y, -h.z), X, Z, vec3(0.f, -1.f, 0.f), 1, 1);   // -Y
			addGridFace(b, vec3(-h.x, -h.y, +h.z), X, Y, vec3(0.f, 0.f, +1.f), 1, 1);   // +Z
			addGridFace(b, vec3(-h.x, -h.y, -h.z), X, Y, vec3(0.f, 0.f, -1.f), 1, 1);   // -Z
			return b.build();
		}

		GfxMeshData cube(float size) {
			return box(vec3(size));
		}

		GfxMeshData sphere(float radius, uint32_t slices, uint32_t stacks) {
			slices = std::max(slices, 3u);
			stacks = std::max(stacks, 2u);

			std::vector<Ring> rings;
			rings.reserve(stacks + 1);
			for (uint32_t i = 0; i <= stacks; ++i) {
				const float phi = kPi * float(i) / float(stacks);
				const float s = std::sin(phi);
				const float c = std::cos(phi);
				const bool pole = (i == 0 || i == stacks);
				rings.push_back({ radius * c, pole ? 0.f : radius * s, s, c });
			}

			MeshBuilder b;
			addLathe(b, rings, slices);
			return b.build();
		}

		GfxMeshData cylinder(float radius, float height, uint32_t slices, bool caps) {
			slices = std::max(slices, 3u);
			const float h = height * 0.5f;

			MeshBuilder b;
			addLathe(b, { { +h, radius, 1.f, 0.f }, { -h, radius, 1.f, 0.f } }, slices);
			if (caps) {
				addDisc(b, +h, radius, slices, true);
				addDisc(b, -h, radius, slices, false);
			}
			return b.build();
		}

		GfxMeshData cone(float radius, float height, uint32_t slices, bool cap) {
			slices = std::max(slices, 3u);
			const float h = height * 0.5f;
			const float len = std::sqrt(height * height + radius * radius);
			const float nr = height / len;   // slanted side normal
			const float ny = radius / len;

			MeshBuilder b;
			addLathe(b, { { +h, 0.f, nr, ny }, { -h, radius, nr, ny } }, slices);
			if (cap) addDisc(b, -h, radius, slices, false);
			return b.build();
		}

		GfxMeshData capsule(float radius, float cylinderHeight, uint32_t slices, uint32_t hemiStacks) {
			slices = std::max(slices, 3u);
			hemiStacks = std::max(hemiStacks, 1u);
			const float half = cylinderHeight * 0.5f;

			std::vector<Ring> rings;
			rings.reserve(2 * (hemiStacks + 1));

			// top hemisphere: pole -> equator
			for (uint32_t i = 0; i <= hemiStacks; ++i) {
				const float phi = 0.5f * kPi * (float(i) / float(hemiStacks));
				const float s = std::sin(phi);
				const float c = std::cos(phi);
				rings.push_back({ half + radius * c, i == 0 ? 0.f : radius * s, s, c });
			}
			// bottom hemisphere: equator -> pole
			for (uint32_t i = 0; i <= hemiStacks; ++i) {
				const float phi = 0.5f * kPi * (1.f + float(i) / float(hemiStacks));
				const float s = std::sin(phi);
				const float c = std::cos(phi);
				rings.push_back({ -half + radius * c, i == hemiStacks ? 0.f : radius * s, s, c });
			}

			MeshBuilder b;
			addLathe(b, rings, slices);
			return b.build();
		}

		GfxMeshData torus(float majorRadius, float minorRadius, uint32_t majorSegments, uint32_t minorSegments) {
			majorSegments = std::max(majorSegments, 3u);
			minorSegments = std::max(minorSegments, 3u);

			MeshBuilder b;
			for (uint32_t i = 0; i <= majorSegments; ++i) {
				const float theta = kTwoPi * float(i) / float(majorSegments);
				const float ct = std::cos(theta);
				const float st = std::sin(theta);
				for (uint32_t j = 0; j <= minorSegments; ++j) {
					const float phi = kTwoPi * float(j) / float(minorSegments);
					const float cp = std::cos(phi);
					const float sp = std::sin(phi);
					const vec3 n(cp * ct, sp, cp * st);
					const vec3 center(majorRadius * ct, 0.f, majorRadius * st);
					b.vertex(center + n * minorRadius, n);
				}
			}

			const uint32_t stride = minorSegments + 1;
			for (uint32_t i = 0; i < majorSegments; ++i) {
				for (uint32_t j = 0; j < minorSegments; ++j) {
					const uint32_t v00 = i * stride + j;
					const uint32_t v01 = v00 + 1;
					const uint32_t v10 = v00 + stride;
					const uint32_t v11 = v10 + 1;
					b.triangle(v00, v11, v10);
					b.triangle(v00, v01, v11);
				}
			}
			return b.build();
		}

		void flipWinding(GfxMeshData& mesh) {
			for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
				std::swap(mesh.indices[i + 1], mesh.indices[i + 2]);
			}
		}
	}

	// ---------------------------------------------------------------------
	// Registry helpers
	// ---------------------------------------------------------------------

	GfxPbrMaterial makeColorMaterial(glm::vec4 color, float metallic, float roughness) {
		GfxPbrMaterial m;
		m.baseColor = color;
		m.metallicFactor = metallic;
		m.roughnessFactor = roughness;
		m.alphaMode = color.a < 1.f ? GfxAlphaMode::Blend : GfxAlphaMode::Opaque;
		return m;
	}

	entt::entity createMesh(entt::registry& reg, GfxMeshData mesh) {
		const entt::entity e = reg.create();
		roj::shapes::flipWinding(mesh);
		reg.emplace<GfxMeshData>(e, std::move(mesh));   // on_construct uploads
		return e;
	}

	entt::entity createMaterial(entt::registry& reg, const GfxPbrMaterial& material) {
		const entt::entity e = reg.create();
		reg.emplace<GfxPbrMaterial>(e, material);
		return e;
	}

	entt::entity createRenderable(entt::registry& reg, entt::entity meshEntity, entt::entity materialEntity) {
		const entt::entity e = reg.create();
		reg.emplace<GfxMeshInstance>(e, GfxMeshInstance{ meshEntity });
		reg.emplace<GfxPbrMaterial>(e, reg.get<GfxPbrMaterial>( materialEntity ));
		return e;
	}

	entt::entity spawn(entt::registry& reg, GfxMeshData mesh, const GfxPbrMaterial& material) {
		const entt::entity meshEntity = createMesh(reg, std::move(mesh));
		const entt::entity materialEntity = createMaterial(reg, material);
		return createRenderable(reg, meshEntity, materialEntity);
	}
}
