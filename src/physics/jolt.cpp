#include <physics/jolt.h>

#include <algorithm>
#include <thread>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <utility>
#include <vector>


#include <Jolt/Core/Factory.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/RegisterTypes.h>
#include <gfx/resource.h>
#include <entity/transform.h>

namespace roj {
    namespace {
        glm::vec3 toGlm(JPH::Vec3Arg v) { return { v.GetX(), v.GetY(), v.GetZ() }; }
        uint32_t attributeBytes(const GfxVertexAttribute& a) {
            switch (a.format) {
            case GfxVertexFormat::Int8:
            case GfxVertexFormat::Uint8:  return a.component;
            case GfxVertexFormat::Uint10: return 4;
            case GfxVertexFormat::Int16:
            case GfxVertexFormat::Uint16:
            case GfxVertexFormat::Half:   return 2u * a.component;
            default:                      return 4u * a.component;  // Float, Int32, Uint32
            }
        }

        struct StaticMeshBuilder {
            JPH::VertexList                            vertices;
            JPH::IndexedTriangleList                   triangles;
            std::map<std::array<int32_t, 3>, uint32_t> weld;  // 1 mm grid cell -> index in `vertices`
        };

        uint32_t weldVertex(StaticMeshBuilder& out, const glm::vec3& p) {
            const std::array<int32_t, 3> cell{ int32_t(std::lround(p.x * 1000.0f)),
                                               int32_t(std::lround(p.y * 1000.0f)),
                                               int32_t(std::lround(p.z * 1000.0f)) };
            const auto [it, inserted] = out.weld.try_emplace(cell, uint32_t(out.vertices.size()));
            if (inserted) out.vertices.push_back(JPH::Float3(p.x, p.y, p.z));
            return it->second;
        }

        // Bakes one mesh instance into world space. False if the CPU copy is missing or not decodable.
        bool appendMesh(StaticMeshBuilder& out, const GfxMeshData& mesh, const glm::mat4& world) {
            uint32_t stride = 0, posOffset = UINT32_MAX;
            for (const GfxVertexAttribute& a : mesh.layout) {
                if (a.type == GfxVertexSemantic::Position) {
                    if (a.format != GfxVertexFormat::Float || a.component < 3) return false;
                    posOffset = stride;
                }
                stride += attributeBytes(a);
            }
            if (posOffset == UINT32_MAX || stride == 0 || mesh.vertices.size() % stride != 0) return false;

            const uint32_t count = uint32_t(mesh.vertices.size() / stride);
            std::vector<uint32_t> remap(count);
            for (uint32_t i = 0; i < count; ++i) {
                glm::vec3 p;
                std::memcpy(&p, mesh.vertices.data() + std::size_t(i) * stride + posOffset, sizeof p);
                remap[i] = weldVertex(out, glm::vec3(world * glm::vec4(p, 1.0f)));
            }

            // A mirroring matrix (negative determinant) swaps which side of a triangle is "front".
            // Swapping two indices compensates, which is what glTF asks renderers to do as well.
            const bool mirrored = glm::determinant(glm::mat3(world)) < 0.0f;
            for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
                const uint32_t i0 = mesh.indices[i], i1 = mesh.indices[i + 1], i2 = mesh.indices[i + 2];
                if (i0 >= count || i1 >= count || i2 >= count) continue;
                uint32_t v0 = remap[i0], v1 = remap[i1], v2 = remap[i2];
                if (mirrored) std::swap(v1, v2);
                if (v0 == v1 || v1 == v2 || v0 == v2) continue;  // collapsed by welding
                out.triangles.push_back(JPH::IndexedTriangle(v0, v1, v2));
            }
            return true;
        }
    }

    void physicsInit(entt::registry& reg) {
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();

        auto& w = reg.ctx().emplace<PhysicsWorld>();
        const unsigned hw = std::max(2u, std::thread::hardware_concurrency());
        w.layers = std::make_unique<PhysicsLayers>();
        w.temp = std::make_unique<JPH::TempAllocatorImpl>(16 * 1024 * 1024);
        w.jobs = std::make_unique<JPH::JobSystemThreadPool>(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, int(hw) - 1);
        w.system = std::make_unique<JPH::PhysicsSystem>();
        w.system->Init(1024, 0, 1024, 1024, w.layers->broad, w.layers->objVsBroad, w.layers->pair);

        /*
        // Ground plane at the origin: a big slab whose top face sits exactly on y = 0.
        JPH::ShapeRefC slab(new JPH::BoxShape(JPH::Vec3(100.0f, 0.5f, 100.0f)));
        w.system->GetBodyInterface().CreateAndAddBody(
            JPH::BodyCreationSettings(slab, JPH::RVec3(0.0f, -0.5f, 0.0f), JPH::Quat::sIdentity(),
                JPH::EMotionType::Static, kLayerStatic),
            JPH::EActivation::DontActivate);
        */
    }

    void physicsShutdown(entt::registry& reg) {
        reg.clear<PhysicsCharacter>();          // characters must die before the system they live in
        reg.ctx().erase<PhysicsWorld>();
        JPH::UnregisterTypes();
        delete JPH::Factory::sInstance;
        JPH::Factory::sInstance = nullptr;
    }

    void physicsStep(entt::registry& reg, float dt) {
        auto& w = reg.ctx().get<PhysicsWorld>();
        w.system->Update(dt, 1, w.temp.get(), w.jobs.get());
    }

    void physicsAddCharacter(entt::registry& reg, entt::entity e, const CharacterDesc& d) {
        auto& w = reg.ctx().get<PhysicsWorld>();

        // Capsule shifted up by half its height, so the character's origin is at the FEET,
        // which is where your model's origin is.
        const float cylinder = d.height - 2.0f * d.radius;
        JPH::RefConst<JPH::Shape> shape = JPH::RotatedTranslatedShapeSettings(
            JPH::Vec3(0.0f, 0.5f * d.height, 0.0f), JPH::Quat::sIdentity(),
            new JPH::CapsuleShape(0.5f * cylinder, d.radius)).Create().Get();

        JPH::Ref<JPH::CharacterVirtualSettings> s = new JPH::CharacterVirtualSettings();
        s->mShape = shape;
        s->mUp = JPH::Vec3::sAxisY();
        s->mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -d.radius);  // only the lower hemisphere can "stand"
        s->mMaxSlopeAngle = JPH::DegreesToRadians(d.maxSlopeDeg);
        s->mMass = d.mass;

        const glm::vec3 p = reg.get<Transform>(e).position;
        auto& c = reg.emplace<PhysicsCharacter>(e);
        c.jumpSpeed = d.jumpSpeed;
        c.body = new JPH::CharacterVirtual(s, JPH::RVec3(p.x, p.y, p.z), JPH::Quat::sIdentity(), w.system.get());
    }

    void physicsCharacterMove(entt::registry& reg, entt::entity e, const glm::vec3& velocity, bool jump, float dt) {
        auto& w = reg.ctx().get<PhysicsWorld>();
        auto& pc = reg.get<PhysicsCharacter>(e);
        JPH::CharacterVirtual& c = *pc.body;

        const JPH::Vec3 gravity = w.system->GetGravity();
        const float vy = c.GetLinearVelocity().GetY();
        const bool  onGround = c.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;

        // Vertical velocity is ours to integrate. Standing and not already rising => rest or jump.
        float vertical = vy;
        if (onGround && vy < 0.1f)
            vertical = jump ? pc.jumpSpeed : 0.0f;
        vertical += gravity.GetY() * dt;

        c.SetLinearVelocity(JPH::Vec3(velocity.x, vertical, velocity.z));

        JPH::CharacterVirtual::ExtendedUpdateSettings ext;  // defaults: stick to floor, walk small stairs
        c.ExtendedUpdate(dt, gravity, ext,
            w.system->GetDefaultBroadPhaseLayerFilter(kLayerMoving),
            w.system->GetDefaultLayerFilter(kLayerMoving),
            {}, {}, *w.temp);
    }

    glm::vec3 physicsCharacterPosition(const entt::registry& reg, entt::entity e) {
        return toGlm(reg.get<PhysicsCharacter>(e).body->GetPosition());
    }

    std::size_t physicsBuildStaticColliders(entt::registry& reg) {
        auto& w = reg.ctx().get<PhysicsWorld>();
        const auto pending = reg.view<StaticMeshCollider, GfxMeshInstance, Transform::GlobalMatrix>();

        StaticMeshBuilder out;
        std::vector<entt::entity> consumed;
        for (auto&& [e, meshInstance, global] : pending.each()) {
            consumed.push_back(e);
            const GfxMeshData* mesh = reg.try_get<GfxMeshData>(meshInstance.id);
            if (mesh) appendMesh(out, *mesh, glm::mat4(global));
        }
        for (const entt::entity e : consumed) reg.remove<StaticMeshCollider>(e);  // a request is answered once
        if (out.triangles.empty()) return 0;

        const std::size_t triangleCount = out.triangles.size();
        JPH::MeshShapeSettings settings(std::move(out.vertices), std::move(out.triangles));
        settings.SetEmbedded();  // stack-allocated ref-counted object, same as Jolt's HelloWorld
        const auto result = settings.Create();
        if (result.HasError()) return 0;

        const JPH::ShapeRefC shape = result.Get();
        w.system->GetBodyInterface().CreateAndAddBody(
            JPH::BodyCreationSettings(shape, JPH::RVec3::sZero(), JPH::Quat::sIdentity(),
                JPH::EMotionType::Static, kLayerStatic),
            JPH::EActivation::DontActivate);
        return triangleCount;
    }

    float physicsCameraProbe(void* user, const glm::vec3& from, const glm::vec3& to) {
        auto& reg = *static_cast<entt::registry*>(user);
        auto& w = reg.ctx().get<PhysicsWorld>();

        const glm::vec3 delta = to - from;
        if (glm::dot(delta, delta) < 1e-8f) return 1.0f;  // nothing to sweep

        // A camera is a lens with a near plane, not a point. A ray would let the near plane poke through
        // walls at corners, so sweep a small sphere that covers the near-plane corners.
        JPH::SphereShape sphere(0.25f);
        sphere.SetEmbedded();  // stack-allocated ref-counted object, as with the mesh settings earlier

        const JPH::RShapeCast cast = JPH::RShapeCast::sFromWorldTransform(
            &sphere, JPH::Vec3::sReplicate(1.0f),
            JPH::RMat44::sTranslation(JPH::RVec3(from.x, from.y, from.z)),
            JPH::Vec3(delta.x, delta.y, delta.z));

        JPH::ShapeCastSettings settings;
        JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> hit;
        w.system->GetNarrowPhaseQuery().CastShape(cast, settings, JPH::RVec3::sZero(), hit,
            w.system->GetDefaultBroadPhaseLayerFilter(kLayerMoving),
            w.system->GetDefaultLayerFilter(kLayerMoving));

        return (hit.HadHit() ? hit.mHit.mFraction : 1.0f) * glm::length(to - from);
    }

}  // namespace roj