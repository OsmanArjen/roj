#pragma once
#include <cstdint>
#include <glm/glm.hpp>
#include <entt/entity/fwd.hpp>
#include <gfx/resource/material.h>
#include <gfx/resource/mesh.h>// GfxPbrMaterial -- adjust to your actual filename

namespace roj {

	// -------------------------------------------------------------------------
	// Shape generators: pure CPU-side, no registry involved.
	//
	// Every shape is centered on the origin, has outward normals and CCW front
	// faces, and uses the same interleaved vertex layout (24 bytes / vertex):
	//     Position (Float x3), Normal (Float x3)
	// No UVs / tangents: shapes are meant to be colored through GfxPbrMaterial::baseColor.
	// -------------------------------------------------------------------------
	namespace shapes {

		// XZ plane, normal +Y.
		GfxMeshData plane(float width = 1.f, float depth = 1.f, uint32_t segX = 1, uint32_t segZ = 1);

		// XY quad, normal +Z.
		GfxMeshData quad(float width = 1.f, float height = 1.f);

		// XZ disc, normal +Y.
		GfxMeshData circle(float radius = 0.5f, uint32_t segments = 32);

		GfxMeshData box(glm::vec3 size = glm::vec3(1.f));
		GfxMeshData cube(float size = 1.f);

		GfxMeshData sphere(float radius = 0.5f, uint32_t slices = 32, uint32_t stacks = 16);

		// Y axis.
		GfxMeshData cylinder(float radius = 0.5f, float height = 1.f, uint32_t slices = 32, bool caps = true);

		// Y axis, apex at +height/2.
		GfxMeshData cone(float radius = 0.5f, float height = 1.f, uint32_t slices = 32, bool cap = true);

		// Y axis. Total height = cylinderHeight + 2 * radius.
		GfxMeshData capsule(float radius = 0.25f, float cylinderHeight = 0.5f, uint32_t slices = 24, uint32_t hemiStacks = 8);

		// Ring in the XZ plane, tube around it.
		GfxMeshData torus(float majorRadius = 0.5f, float minorRadius = 0.2f, uint32_t majorSegments = 32, uint32_t minorSegments = 16);

		// Swaps the winding of every triangle (use if your pipeline culls the other way).
		void flipWinding(GfxMeshData& mesh);
	}

	// -------------------------------------------------------------------------
	// Registry helpers
	//
	//   mesh entity      : GfxMeshData  (+ GfxMeshHandle, added by the renderer)
	//   material entity  : GfxPbrMaterial
	//   renderable entity: GfxMeshInstance{ meshEntity } + GfxMaterialInstance{ materialEntity }
	//
	// Components are emplaced fully built, so on_construct uploads exactly once.
	// Many renderables can share one mesh entity and/or one material entity.
	// Add your own transform component to the renderable entity.
	// -------------------------------------------------------------------------

	// Opaque unless color.a < 1, in which case the alpha mode becomes Blend.
	GfxPbrMaterial makeColorMaterial(glm::vec4 color, float metallic = 0.f, float roughness = 0.6f);

	entt::entity createMesh(entt::registry& reg, GfxMeshData mesh);
	entt::entity createMaterial(entt::registry& reg, const GfxPbrMaterial& material);
	entt::entity createRenderable(entt::registry& reg, entt::entity meshEntity, entt::entity materialEntity);

	// Creates the mesh, material and renderable entities in one go; returns the renderable.
	entt::entity spawn(entt::registry& reg, GfxMeshData mesh, const GfxPbrMaterial& material);
}
