#include <physics/jolt.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <thread>
#include <utility>

#include <Jolt/Jolt.h>  // must be the first Jolt include
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <entt/entity/registry.hpp>
#include <entt/signal/dispatcher.hpp>
#include <glm/gtc/quaternion.hpp>

#include <app/log.h>
#include <entity/transform.h>
#include <gfx/resource/mesh.h>

namespace roj {

    namespace {

        // ---- who collides with whom ----------------------------------------------------------------------------------

        template <typename... Layers>
        constexpr uint8_t bits(Layers... layers) { return uint8_t((0u | ... | (1u << unsigned(layers)))); }

        constexpr uint8_t kCollidesWith[] = {
            /* World     */ bits(Layer::Prop, Layer::Character, Layer::Debris),
            /* Prop      */ bits(Layer::World, Layer::Prop, Layer::Character, Layer::Debris, Layer::Trigger),
            /* Character */ bits(Layer::World, Layer::Prop, Layer::Character, Layer::Trigger),
            /* Debris    */ bits(Layer::World, Layer::Prop),
            /* Trigger   */ bits(Layer::Prop, Layer::Character),
        };
        constexpr bool collides(unsigned a, unsigned b) { return kCollidesWith[a] >> b & 1; }
        constexpr bool isTheSameBothWays() {
            for (unsigned a = 0; a < unsigned(Layer::Count); ++a)
                for (unsigned b = 0; b < unsigned(Layer::Count); ++b)
                    if (collides(a, b) != collides(b, a)) return false;
            return true;
        }
        static_assert(std::size(kCollidesWith) == unsigned(Layer::Count) && isTheSameBothWays());

        // Jolt keeps things that rarely move apart from things that do, to search faster.
        constexpr JPH::BroadPhaseLayer kResting{ 0 }, kMoving{ 1 };
        JPH::BroadPhaseLayer broadLayerOf(JPH::ObjectLayer layer) {
            return Layer(layer) == Layer::World || Layer(layer) == Layer::Trigger ? kResting : kMoving;
        }

        // The table above, in the form Jolt wants it.
        struct LayerRules final : JPH::ObjectLayerPairFilter, JPH::BroadPhaseLayerInterface, JPH::ObjectVsBroadPhaseLayerFilter {
            bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override { return collides(a, b); }
            bool ShouldCollide(JPH::ObjectLayer a, JPH::BroadPhaseLayer b) const override {
                for (unsigned layer = 0; layer < unsigned(Layer::Count); ++layer)
                    if (collides(a, layer) && broadLayerOf(JPH::ObjectLayer(layer)) == b) return true;
                return false;
            }
            JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
            JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override { return broadLayerOf(layer); }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
            const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override { return layer == kResting ? "resting" : "moving"; }
#endif
        };

        // ---- small conversions ---------------------------------------------------------------------------------------

        glm::vec3 toGlm(JPH::Vec3Arg v) { return { v.GetX(), v.GetY(), v.GetZ() }; }
        glm::quat toGlm(JPH::QuatArg q) { return glm::quat(q.GetW(), q.GetX(), q.GetY(), q.GetZ()); }
        JPH::Vec3 toJolt(const glm::vec3& v) { return { v.x, v.y, v.z }; }
        JPH::Quat toJolt(const glm::quat& q) { return JPH::Quat(q.x, q.y, q.z, q.w).Normalized(); }

        // A body has 64 bits for us. The lower half is its entity.
        constexpr uint64_t kReportsTouches = uint64_t(1) << 63, kIgnoresOne = uint64_t(1) << 62;
        entt::entity entityOf(uint64_t userData) { return entt::entity(uint32_t(userData)); }
        entt::entity entityOf(const JPH::Body& body) { return entityOf(body.GetUserData()); }

        // Whom this body passes through. Only reads, because Jolt asks from several threads.
        entt::entity ignoredBy(const entt::registry& reg, const JPH::Body& body) {
            if (!(body.GetUserData() & kIgnoresOne)) return entt::null;
            const auto* component = reg.try_get<PhysicsBody>(entityOf(body));
            return component ? component->ignore : entt::entity{ entt::null };
        }

        // ---- private components: what is in Jolt for an entity -------------------------------------------------------
        // Each one frees what it holds. PhysicsBody can't do it: reg.destroy may take the handle away first.

        struct BodyHandle {
            JPH::BodyID id;
            Motion      motion;   // Static also for a trigger: it goes where its Transform is, without pushing

            static void on_destroy(entt::registry& reg, entt::entity e);
        };
        struct CharacterHandle { JPH::Ref<JPH::CharacterVirtual> character; };

        struct Pose {
            glm::vec3 position{ 0.0f };
            glm::quat rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
            bool operator==(const Pose&) const = default;
        };
        // On everything that can move: where it was after the last two ticks, and what physicsShow wrote. If the Transform
        // is no longer what was written, it was you.
        struct Moving { Pose before, now, shown; };

        // On the owner of a collision mesh.
        struct CollisionMesh {
            JPH::ShapeRefC             triangles;
            JPH::ShapeRefC             solid;      // made when the first body needs it
            std::vector<CollisionPart> parts;
        };

        // ---- contacts ------------------------------------------------------------------------------------------------

        // Jolt calls this from its own threads, with everything locked. So it only writes down what happened.
        struct Contacts final : JPH::ContactListener {
            struct Pair { entt::entity a, b; bool isTrigger; int shapes; };   // bodies touch as long as any of their parts do
            using Key = std::pair<uint32_t, uint32_t>;

            const entt::registry* reg = nullptr;
            std::mutex            mutex;
            std::map<Key, Pair>   pairs;      // what touches right now, and somebody wants to know about
            std::vector<Touched>  touched;
            std::vector<Entered>  entered;
            std::vector<Left>     left;

            static bool isCharacter(const JPH::Body& body) { return Layer(body.GetObjectLayer()) == Layer::Character; }
            static Key keyOf(JPH::BodyID a, JPH::BodyID b) {
                const uint32_t x = a.GetIndexAndSequenceNumber(), y = b.GetIndexAndSequenceNumber();
                return { std::min(x, y), std::max(x, y) };
            }

            JPH::ValidateResult OnContactValidate(const JPH::Body& a, const JPH::Body& b, JPH::RVec3Arg, const JPH::CollideShapeResult&) override {
                const bool pass = ((a.GetUserData() | b.GetUserData()) & kIgnoresOne)
                    && (ignoredBy(*reg, a) == entityOf(b) || ignoredBy(*reg, b) == entityOf(a));
                return pass ? JPH::ValidateResult::RejectAllContactsForThisBodyPair : JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
            }

            void OnContactAdded(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold, JPH::ContactSettings&) override {
                const bool isTrigger = a.IsSensor() || b.IsSensor();
                if (!isTrigger && !((a.GetUserData() | b.GetUserData()) & kReportsTouches)) return;
                if (!isTrigger && (isCharacter(a) || isCharacter(b))) return;   // CharacterContacts has it already

                const std::lock_guard lock(mutex);
                const auto [at, isNew] = pairs.try_emplace(keyOf(a.GetID(), b.GetID()), Pair{ entityOf(a), entityOf(b), isTrigger, 0 });
                Pair& pair = at->second;
                ++pair.shapes;
                if (!isNew) return;
                if (isTrigger) {
                    if (b.IsSensor()) std::swap(pair.a, pair.b);   // the trigger comes first
                    entered.push_back({ pair.a, pair.b });
                    return;
                }
                const JPH::RVec3 point = manifold.GetWorldSpaceContactPointOn1(0);
                const float speed = std::abs((a.GetPointVelocity(point) - b.GetPointVelocity(point)).Dot(manifold.mWorldSpaceNormal));
                if (a.GetUserData() & kReportsTouches) touched.push_back({ pair.a, pair.b, toGlm(JPH::Vec3(point)), speed });
                if (b.GetUserData() & kReportsTouches) touched.push_back({ pair.b, pair.a, toGlm(JPH::Vec3(point)), speed });
            }

            void OnContactRemoved(const JPH::SubShapeIDPair& ids) override {
                const std::lock_guard lock(mutex);
                const auto at = pairs.find(keyOf(ids.GetBody1ID(), ids.GetBody2ID()));
                if (at == pairs.end() || --at->second.shapes > 0) return;
                if (at->second.isTrigger) left.push_back({ at->second.a, at->second.b });
                pairs.erase(at);
            }
        };

        // A character steps aside before the bodies are simulated, so what hits it never touches the body inside it. Jolt
        // reports that here instead.
        struct CharacterContacts final : JPH::CharacterContactListener {
            // Whoever is pushed along loses the contact and finds it again in nearly every tick. That is one touch.
            struct Recent { entt::entity entity, other; int ticksAgo; };
            static constexpr int kSameTouch = 6;   // ticks

            std::vector<Recent>  recent;
            std::vector<Touched> touched;

            void nextTick() {
                for (Recent& r : recent) ++r.ticksAgo;
                std::erase_if(recent, [](const Recent& r) { return r.ticksAgo > kSameTouch; });
            }

            bool isNew(const JPH::CharacterVirtual* character, const JPH::CharacterContact& contact) {
                if (contact.mIsSensorB || !(contact.mUserData & kReportsTouches)) return false;
                const entt::entity e = entityOf(contact.mUserData), other = entityOf(character->GetUserData());
                for (Recent& r : recent)
                    if (r.entity == e && r.other == other) { r.ticksAgo = 0; return false; }
                recent.push_back({ e, other, 0 });
                return true;
            }

            void OnContactAdded(const JPH::CharacterVirtual* character, const JPH::CharacterContact& contact, JPH::CharacterContactSettings&) override {
                if (!isNew(character, contact)) return;
                const float speed = std::abs((contact.mLinearVelocity - character->GetLinearVelocity()).Dot(contact.mContactNormal));
                touched.push_back({ entityOf(contact.mUserData), entityOf(character->GetUserData()), toGlm(JPH::Vec3(contact.mPosition)), speed });
            }
            void OnContactPersisted(const JPH::CharacterVirtual* character, const JPH::CharacterContact& contact, JPH::CharacterContactSettings&) override {
                isNew(character, contact);   // still there
            }
        };

        // ---- the world -----------------------------------------------------------------------------------------------

        constexpr uint32_t kMaxBodies = 65536, kMaxBodyPairs = 65536, kMaxContacts = 16384;

        // Registry ctx variable. Jolt keeps pointers into it; that is fine, because EnTT keeps every ctx variable on the heap.
        struct PhysicsWorld {
            LayerRules        rules;
            Contacts          contacts;
            CharacterContacts characterContacts;
            std::unique_ptr<JPH::TempAllocator>       temp;
            std::unique_ptr<JPH::JobSystemThreadPool> jobs;
            std::unique_ptr<JPH::PhysicsSystem>       system;   // declared last => destroyed first

            std::vector<entt::entity> moved;     // bodies whose Transform, or a parent's, changed since the last tick
            std::vector<entt::entity> pushed;    // kinematic bodies that are on their way: they have to be stopped again
            int  added = 0;                      // bodies since the search tree was last put in order
            bool isFull = false;                 // said once, not in every tick
        };

        JPH::BodyInterface& bodies(entt::registry& reg) { return reg.ctx().get<PhysicsWorld>().system->GetBodyInterfaceNoLock(); }

        // Jolt doesn't tell a sleeping crate that the shelf below it is gone.
        void wakeNeighbours(entt::registry& reg, JPH::BodyID id) {
            JPH::AABox box = bodies(reg).GetTransformedShape(id).GetWorldSpaceBounds();
            box.ExpandBy(JPH::Vec3::sReplicate(0.1f));
            bodies(reg).ActivateBodiesInAABox(box, {}, {});
        }

        void BodyHandle::on_destroy(entt::registry& reg, entt::entity e) {
            const JPH::BodyID id = reg.get<BodyHandle>(e).id;
            wakeNeighbours(reg, id);
            bodies(reg).RemoveBody(id);
            bodies(reg).DestroyBody(id);
        }

        // The ChangeFlag is on an entity and everything below it when a Transform changes, but only until the next
        // Transform::propagate. That may come before the next tick, so physics keeps a list of its own.
        void onTransformChanged(entt::registry& reg, entt::entity e) {
            if (reg.all_of<BodyHandle>(e)) reg.ctx().get<PhysicsWorld>().moved.push_back(e);
        }

        // ---- Transforms ----------------------------------------------------------------------------------------------

        // Worked out from the parents, because GlobalMatrix is only right after propagate.
        glm::mat4 worldMatrix(const entt::registry& reg, entt::entity e) {
            glm::mat4 matrix = reg.get<Transform>(e);
            for (entt::entity up = reg.get<Transform::Node>(e).source; up != entt::null; up = reg.get<Transform::Node>(up).source)
                matrix = glm::mat4(reg.get<Transform>(up)) * matrix;
            return matrix;
        }

        glm::vec3 scaleOf(const glm::mat4& m) {
            return { glm::length(glm::vec3(m[0])), glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2])) };
        }

        Pose poseOf(const glm::mat4& m) {
            const glm::vec3 scale = glm::max(scaleOf(m), glm::vec3(1e-6f));
            return { glm::vec3(m[3]), glm::quat_cast(glm::mat3(glm::vec3(m[0]) / scale.x, glm::vec3(m[1]) / scale.y, glm::vec3(m[2]) / scale.z)) };
        }

        void setPose(entt::registry& reg, entt::entity e, const Pose& pose) {
            reg.patch<Transform>(e, [&](Transform& t) { t.position = pose.position; t.rotation = pose.rotation; });
        }

        // What physics moves can't hang below something that moves too. It leaves its parent and stays where it is.
        void leaveParent(entt::registry& reg, entt::entity e) {
            if (reg.get<Transform::Node>(e).source == entt::null) return;
            const glm::mat4 world = worldMatrix(reg, e);
            Transform::attach(reg, e, entt::null);
            reg.patch<Transform>(e, [&](Transform& t) { t.scale = scaleOf(world); });
            setPose(reg, e, poseOf(world));
        }

        bool hasTransform(const entt::registry& reg, entt::entity e, const char* component) {
            const bool has = reg.all_of<Transform>(e);
            if (!has) ROJ_LOG_ERROR("physics: entity %u needs a Transform before it gets a %s", unsigned(entt::to_entity(e)), component);
            return has;
        }

        void startMoving(entt::registry& reg, entt::entity e) {
            const Transform& t = reg.get<Transform>(e);
            const Pose pose{ t.position, t.rotation };
            reg.emplace_or_replace<Moving>(e, pose, pose, pose);
        }

        // ---- shapes --------------------------------------------------------------------------------------------------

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

        struct Triangles {
            std::vector<glm::vec3>                     points;
            std::vector<uint32_t>                      indices;
            std::map<std::array<int32_t, 3>, uint32_t> weld;   // 1 mm grid cell -> index in `points`
        };

        // Nothing is added if the mesh has no positions made of floats.
        void appendMesh(Triangles& out, const GfxMeshData& mesh, const glm::mat4& at) {
            uint32_t stride = 0, position = UINT32_MAX;
            for (const GfxVertexAttribute& a : mesh.layout) {
                if (a.type == GfxVertexSemantic::Position && a.format == GfxVertexFormat::Float && a.component >= 3) position = stride;
                stride += attributeBytes(a);
            }
            if (position == UINT32_MAX || mesh.vertices.size() % stride != 0) return;

            std::vector<uint32_t> remap(mesh.vertices.size() / stride);
            for (std::size_t i = 0; i < remap.size(); ++i) {
                glm::vec3 p;
                std::memcpy(&p, mesh.vertices.data() + i * stride + position, sizeof p);
                p = glm::vec3(at * glm::vec4(p, 1.0f));
                const glm::ivec3 cell = glm::round(p * 1000.0f);
                const auto [found, isNew] = out.weld.try_emplace({ cell.x, cell.y, cell.z }, uint32_t(out.points.size()));
                if (isNew) out.points.push_back(p);
                remap[i] = found->second;
            }

            // A mirroring matrix swaps which side of a triangle is the front. Swapping two corners swaps it back.
            const bool mirrored = glm::determinant(glm::mat3(at)) < 0.0f;
            for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
                std::array<uint32_t, 3> corner{ mesh.indices[i], mesh.indices[i + 1], mesh.indices[i + 2] };
                if (*std::max_element(corner.begin(), corner.end()) >= remap.size()) continue;
                for (uint32_t& c : corner) c = remap[c];
                if (corner[0] == corner[1] || corner[1] == corner[2] || corner[0] == corner[2]) continue;   // welded away
                if (mirrored) std::swap(corner[1], corner[2]);
                out.indices.insert(out.indices.end(), corner.begin(), corner.end());
            }
        }

        Triangles trianglesOf(const entt::registry& reg, std::span<const CollisionPart> parts) {
            Triangles all;
            for (const CollisionPart& part : parts)
                if (const auto* mesh = reg.try_get<GfxMeshData>(part.mesh)) appendMesh(all, *mesh, part.at);
            return all;
        }

        // Triangles are only a skin. Something in the middle of a trigger would touch nothing, and Jolt can't move them
        // around as a dynamic body. Both get the convex hull of every connected piece instead: for a brush from the editor
        // that is the brush itself.
        JPH::ShapeRefC solidShape(const entt::registry& reg, std::span<const CollisionPart> parts) {
            const Triangles all = trianglesOf(reg, parts);

            std::vector<uint32_t> piece(all.points.size());   // every point leads to another one of its piece, or to itself
            std::iota(piece.begin(), piece.end(), 0u);
            const auto first = [&](uint32_t i) {
                while (piece[i] != i) i = piece[i] = piece[piece[i]];
                return i;
                };
            for (std::size_t i = 0; i < all.indices.size(); i += 3)
                for (int k = 1; k < 3; ++k) piece[first(all.indices[i + k])] = first(all.indices[i]);

            std::map<uint32_t, JPH::Array<JPH::Vec3>> pieces;
            for (uint32_t i = 0; i < piece.size(); ++i) pieces[first(i)].push_back(toJolt(all.points[i]));

            JPH::StaticCompoundShapeSettings compound;
            compound.SetEmbedded();   // it is on the stack, Jolt must not delete it
            JPH::ShapeRefC hull;
            int hulls = 0;
            for (const auto& [root, points] : pieces) {
                const auto result = JPH::ConvexHullShapeSettings(points, 0.01f).Create();
                if (result.HasError()) continue;   // flat
                hull = result.Get();
                compound.AddShape(JPH::Vec3::sZero(), JPH::Quat::sIdentity(), hull);
                ++hulls;
            }
            if (hulls < 2) return hull;
            const auto result = compound.Create();
            return result.HasError() ? nullptr : JPH::ShapeRefC(result.Get());
        }

        JPH::ShapeRefC coneShape(float radius, float height) {   // Jolt has none: the hull of a tip and a ring
            constexpr int kRing = 24;
            JPH::Array<JPH::Vec3> points{ JPH::Vec3(0.0f, 0.5f * height, 0.0f) };
            for (int i = 0; i < kRing; ++i) {
                const float angle = 2.0f * JPH::JPH_PI * float(i) / float(kRing);
                points.push_back(JPH::Vec3(radius * std::cos(angle), -0.5f * height, radius * std::sin(angle)));
            }
            return JPH::ConvexHullShapeSettings(points, 0.0f).Create().Get();
        }

        // Null if it can't be made, or if its mesh isn't there yet.
        JPH::ShapeRefC makeShape(entt::registry& reg, const PhysicsShape& wanted, const glm::vec3& scale, bool solid) {
            const glm::vec3 size = glm::max(glm::abs(wanted.size), glm::vec3(1e-3f));
            const float half = 0.5f * size.y, radius = size.x;
            JPH::ShapeRefC shape;
            switch (wanted.type) {
            case ShapeType::Box: {
                const JPH::Vec3 halfSize = toJolt(0.5f * size);
                shape = new JPH::BoxShape(halfSize, std::min(JPH::cDefaultConvexRadius, halfSize.ReduceMin()));
            } break;
            case ShapeType::Sphere:   shape = new JPH::SphereShape(radius); break;
            case ShapeType::Capsule:  shape = new JPH::CapsuleShape(half, radius); break;
            case ShapeType::Cylinder: shape = new JPH::CylinderShape(half, radius, std::min({ JPH::cDefaultConvexRadius, half, radius })); break;
            case ShapeType::Cone:     shape = coneShape(radius, size.y); break;
            case ShapeType::Mesh:
                if (auto* mesh = reg.try_get<CollisionMesh>(wanted.mesh)) {
                    if (solid && !mesh->solid) mesh->solid = solidShape(reg, mesh->parts);
                    shape = solid ? mesh->solid : mesh->triangles;
                }
                break;
            }
            if (!shape || glm::all(glm::lessThan(glm::abs(scale - 1.0f), glm::vec3(1e-4f)))) return shape;
            const auto scaled = shape->ScaleShape(toJolt(scale));   // a ball can only be scaled evenly
            return scaled.HasError() ? nullptr : JPH::ShapeRefC(scaled.Get());
        }

        JPH::ShapeRefC capsuleOf(const PhysicsCharacter& c, float radius) {
            const float half = std::max(0.5f * c.height - c.radius, 0.01f);
            return JPH::RotatedTranslatedShapeSettings(JPH::Vec3(0.0f, 0.5f * c.height, 0.0f), JPH::Quat::sIdentity(),   // up, so the origin is at the feet
                new JPH::CapsuleShape(half, radius)).Create().Get();
        }

        // ---- the parts of a tick -------------------------------------------------------------------------------------

        // You wrote the Transform of something that physics moves: a teleport. Only the half you wrote counts. Turning a
        // character between two ticks must not also move it back to where it was last drawn.
        void takeTeleports(entt::registry& reg) {
            for (const auto [e, moving, t] : reg.view<Moving, const Transform>().each()) {
                const bool isMoved = t.position != moving.shown.position, isTurned = t.rotation != moving.shown.rotation;
                if (!isMoved && !isTurned) continue;
                const BodyHandle* body = reg.try_get<BodyHandle>(e);
                if (body && body->motion == Motion::Kinematic) continue;   // that is how you move one: pushKinematicBodies

                if (isMoved) moving.before.position = moving.now.position = moving.shown.position = t.position;
                if (isTurned) moving.before.rotation = moving.now.rotation = moving.shown.rotation = t.rotation;
                if (body) bodies(reg).SetPositionAndRotation(body->id, toJolt(moving.now.position), toJolt(moving.now.rotation), JPH::EActivation::Activate);
                else if (isMoved) reg.get<CharacterHandle>(e).character->SetPosition(toJolt(moving.now.position));
            }
        }

        // Bodies go where you put their Transform. A static one is simply there; a kinematic one gets the speed that takes
        // it there within this tick, so it pushes and carries.
        void pushKinematicBodies(entt::registry& reg, float dt) {
            PhysicsWorld& world = reg.ctx().get<PhysicsWorld>();
            JPH::BodyInterface& jolt = bodies(reg);

            for (const entt::entity e : std::exchange(world.pushed, {}))
                if (const auto* body = reg.try_get<BodyHandle>(e))
                    jolt.SetLinearAndAngularVelocity(body->id, JPH::Vec3::sZero(), JPH::Vec3::sZero());

            for (const auto [e, body] : reg.view<const Transform::ChangeFlag, const BodyHandle>().each()) world.moved.push_back(e);
            std::sort(world.moved.begin(), world.moved.end());
            world.moved.erase(std::unique(world.moved.begin(), world.moved.end()), world.moved.end());

            for (const entt::entity e : std::exchange(world.moved, {})) {
                const auto* body = reg.try_get<BodyHandle>(e);
                if (!body || body->motion == Motion::Dynamic) continue;
                const Pose to = poseOf(worldMatrix(reg, e));
                JPH::RVec3 position;
                JPH::Quat rotation;
                jolt.GetPositionAndRotation(body->id, position, rotation);
                if (toGlm(JPH::Vec3(position)) == to.position && std::abs(glm::dot(toGlm(rotation), to.rotation)) > 1.0f - 1e-7f) continue;   // it is there
                if (body->motion == Motion::Static) {
                    wakeNeighbours(reg, body->id);
                    jolt.SetPositionAndRotation(body->id, toJolt(to.position), toJolt(to.rotation), JPH::EActivation::DontActivate);
                    continue;
                }
                jolt.MoveKinematic(body->id, toJolt(to.position), toJolt(to.rotation), dt);
                world.pushed.push_back(e);
            }
        }

        // What a character doesn't bump into: its own body, and whatever ignores it.
        struct CharacterFilter final : JPH::BodyFilter {
            const entt::registry& reg;
            entt::entity          self;
            JPH::BodyID           own;

            CharacterFilter(const entt::registry& reg, entt::entity self, JPH::BodyID own) : reg(reg), self(self), own(own) {}
            bool ShouldCollide(const JPH::BodyID& id) const override { return id != own; }
            bool ShouldCollideLocked(const JPH::Body& body) const override { return ignoredBy(reg, body) != self; }
        };

        // The smaller of the two if they point the same way: what was wanted, minus what something stopped.
        float stopped(float wanted, float actual) {
            return wanted * actual <= 0.0f ? 0.0f : std::abs(actual) < std::abs(wanted) ? actual : wanted;
        }

        // Within the height of a step, and not too steep to stand on.
        bool hasFloorBelow(const entt::registry& reg, entt::entity e, const PhysicsCharacter& c, const glm::vec3& feet) {
            const auto floor = physicsRaycast(reg, feet + glm::vec3(0.0f, 0.05f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), c.stepHeight + 0.05f, e);
            return floor && floor->normal.y >= std::cos(glm::radians(c.maxSlopeDeg));
        }

        void moveCharacters(entt::registry& reg, float dt) {
            constexpr float kRising = 0.1f;   // faster than this and it isn't standing any more, it jumps
            constexpr JPH::ObjectLayer kLayer = JPH::ObjectLayer(Layer::Character);
            PhysicsWorld& world = reg.ctx().get<PhysicsWorld>();
            world.characterContacts.nextTick();

            for (const auto [e, c, handle] : reg.view<PhysicsCharacter, const CharacterHandle>().each()) {
                JPH::CharacterVirtual& character = *handle.character;
                const JPH::Vec3 gravity = world.system->GetGravity() * c.gravityScale;
                const bool jumps = c.velocity.y > kRising;

                // Standing on a lift means moving with it.
                character.UpdateGroundVelocity();
                const bool stands = character.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround && !jumps;
                const JPH::Vec3 ground = stands ? character.GetGroundVelocity() : JPH::Vec3::sZero();

                JPH::Vec3 wanted = toJolt(c.velocity);
                if (stands) wanted.SetY(0.0f);
                wanted += gravity * dt;
                character.SetLinearVelocity(wanted + ground);

                JPH::CharacterVirtual::ExtendedUpdateSettings settings;
                settings.mWalkStairsStepUp = JPH::Vec3(0.0f, c.stepHeight, 0.0f);
                if (jumps) settings.mStickToFloorStepDown = JPH::Vec3::sZero();
                const CharacterFilter filter(reg, e, character.GetInnerBodyID());
                const JPH::RVec3 from = character.GetPosition();
                character.ExtendedUpdate(dt, gravity, settings, world.system->GetDefaultBroadPhaseLayerFilter(kLayer),
                    world.system->GetDefaultLayerFilter(kLayer), filter, {}, *world.temp);

                const auto state = character.GetGroundState();
                const bool onFloor = state == JPH::CharacterBase::EGroundState::OnGround;
                // Walking down stairs, the round end of the capsule slides over the edge of a step. That is steep, but the
                // next step is right below, so it still stands.
                const bool onEdge = state == JPH::CharacterBase::EGroundState::OnSteepGround && c.grounded && !jumps && hasFloorBelow(reg, e, c, toGlm(character.GetPosition()));
                c.grounded = onFloor || onEdge;
                c.ground = c.grounded ? entityOf(character.GetGroundUserData()) : entt::entity{ entt::null };

                const JPH::Vec3 actual = JPH::Vec3(character.GetPosition() - from) / dt - ground;
                c.velocity = { stopped(wanted.GetX(), actual.GetX()), stopped(wanted.GetY(), actual.GetY()), stopped(wanted.GetZ(), actual.GetZ()) };
                if (onFloor && !jumps) c.velocity.y = 0.0f;
            }
        }

        // Physics is the owner of what it moves: the Transform follows the body.
        void writeTransforms(entt::registry& reg) {
            for (const auto [e, moving] : reg.view<Moving>().each()) moving.before = moving.now;

            JPH::BodyIDVector active;   // what sleeps didn't move
            reg.ctx().get<PhysicsWorld>().system->GetActiveBodies(JPH::EBodyType::RigidBody, active);
            for (const JPH::BodyID id : active) {
                const entt::entity e = entityOf(bodies(reg).GetUserData(id));
                const auto* body = reg.try_get<BodyHandle>(e);
                if (!body || body->motion != Motion::Dynamic) continue;
                JPH::RVec3 position;
                JPH::Quat rotation;
                bodies(reg).GetPositionAndRotation(id, position, rotation);
                Moving& moving = reg.get<Moving>(e);
                moving.now = moving.shown = { toGlm(JPH::Vec3(position)), toGlm(rotation) };
                setPose(reg, e, moving.now);
            }

            for (const auto [e, handle, moving] : reg.view<const CharacterHandle, Moving>().each()) {
                moving.now = moving.shown = { toGlm(JPH::Vec3(handle.character->GetPosition())), reg.get<Transform>(e).rotation };
                setPose(reg, e, moving.now);
            }

            // A kinematic body did what its Transform said.
            for (const auto [e, body, moving, t] : reg.view<const BodyHandle, Moving, const Transform>().each())
                if (body.motion == Motion::Kinematic) moving.now = moving.shown = { t.position, t.rotation };
        }

        void sendContacts(entt::registry& reg) {
            auto& dispatcher = reg.ctx().emplace<entt::dispatcher>();   // the one that is there, or a new one
            Contacts& contacts = reg.ctx().get<PhysicsWorld>().contacts;
            for (const Touched& event : std::exchange(reg.ctx().get<PhysicsWorld>().characterContacts.touched, {})) dispatcher.enqueue(event);
            for (const Touched& event : std::exchange(contacts.touched, {})) dispatcher.enqueue(event);
            for (const Entered& event : std::exchange(contacts.entered, {})) dispatcher.enqueue(event);
            for (const Left& event : std::exchange(contacts.left, {})) dispatcher.enqueue(event);
        }

        // ---- asking --------------------------------------------------------------------------------------------------

        struct NoTriggers final : JPH::ObjectLayerFilter {
            bool ShouldCollide(JPH::ObjectLayer layer) const override { return Layer(layer) != Layer::Trigger; }
        };

        JPH::BodyID bodyOf(const entt::registry& reg, entt::entity e) {
            if (const auto* body = reg.try_get<BodyHandle>(e)) return body->id;
            const auto* handle = reg.try_get<CharacterHandle>(e);
            return handle ? handle->character->GetInnerBodyID() : JPH::BodyID();
        }

    }  // namespace

    // ---- PhysicsBody -------------------------------------------------------------------------------------------------

    void PhysicsBody::on_construct(entt::registry& reg, entt::entity e) {
        if (!hasTransform(reg, e, "PhysicsBody")) return;
        const PhysicsBody& b = reg.get<PhysicsBody>(e);
        const bool isTrigger = b.layer == Layer::Trigger, isDynamic = b.motion == Motion::Dynamic && !isTrigger;
        if (isDynamic) leaveParent(reg, e);

        const glm::mat4 world = worldMatrix(reg, e);
        const JPH::ShapeRefC shape = makeShape(reg, b.shape, scaleOf(world), isDynamic || isTrigger);
        if (!shape) {
            if (b.shape.type != ShapeType::Mesh || physicsHasMesh(reg, b.shape.mesh)) ROJ_LOG_ERROR("physics: entity %u has a shape that can't be made", unsigned(entt::to_entity(e)));
            return;   // otherwise its mesh is still loading, and physicsBuildMesh comes back to it
        }

        // A trigger is kinematic for Jolt and never sleeps. A static one forgets everything that falls asleep inside it.
        const JPH::EMotionType motion = isDynamic ? JPH::EMotionType::Dynamic
            : isTrigger || b.motion == Motion::Kinematic ? JPH::EMotionType::Kinematic : JPH::EMotionType::Static;
        const Layer layer = isDynamic && b.layer == Layer::World ? Layer::Prop : b.layer;
        const Pose pose = poseOf(world);

        JPH::BodyCreationSettings s(shape, toJolt(pose.position), toJolt(pose.rotation), motion, JPH::ObjectLayer(layer));
        s.mUserData = uint64_t(entt::to_integral(e)) | (b.reportTouches ? kReportsTouches : 0) | (b.ignore != entt::null ? kIgnoresOne : 0);
        s.mIsSensor = isTrigger;
        s.mAllowSleeping = !isTrigger;
        s.mFriction = b.friction;
        s.mRestitution = b.restitution;
        s.mLinearDamping = b.linearDamping;
        s.mAngularDamping = b.angularDamping;
        s.mMotionQuality = b.continuous ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete;
        s.mMassPropertiesOverride.mMass = std::max(b.mass, 1e-3f);
        if (isDynamic) s.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        else {   // Jolt wants a mass for everything that moves, can't work one out for a mesh, and doesn't use it for a kinematic body
            s.mOverrideMassProperties = JPH::EOverrideMassProperties::MassAndInertiaProvided;
            s.mMassPropertiesOverride.mInertia = JPH::Mat44::sIdentity();
        }

        const JPH::BodyID id = bodies(reg).CreateAndAddBody(s, isDynamic || isTrigger ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
        if (id.IsInvalid()) {
            ROJ_LOG_ERROR("physics: more than %u bodies, entity %u has none", kMaxBodies, unsigned(entt::to_entity(e)));
            return;
        }
        ++reg.ctx().get<PhysicsWorld>().added;
        reg.emplace<BodyHandle>(e, id, isTrigger ? Motion::Static : b.motion);
        if (b.motion != Motion::Static && !isTrigger) startMoving(reg, e);
    }

    void PhysicsBody::on_destroy(entt::registry& reg, entt::entity e) {
        reg.remove<BodyHandle, Moving>(e);
    }

    void PhysicsBody::on_update(entt::registry& reg, entt::entity e) {
        on_destroy(reg, e);
        on_construct(reg, e);
    }

    // ---- PhysicsCharacter --------------------------------------------------------------------------------------------

    void PhysicsCharacter::on_construct(entt::registry& reg, entt::entity e) {
        if (!hasTransform(reg, e, "PhysicsCharacter")) return;
        leaveParent(reg, e);
        const PhysicsCharacter& c = reg.get<PhysicsCharacter>(e);
        JPH::PhysicsSystem& system = *reg.ctx().get<PhysicsWorld>().system;
        const uint64_t userData = entt::to_integral(e);

        JPH::Ref<JPH::CharacterVirtualSettings> s = new JPH::CharacterVirtualSettings();
        s->mShape = capsuleOf(c, c.radius);
        s->mInnerBodyShape = capsuleOf(c, 0.9f * c.radius);   // a real body inside it, for rays, triggers and crates
        s->mInnerBodyLayer = JPH::ObjectLayer(Layer::Character);
        s->mMaxSlopeAngle = JPH::DegreesToRadians(c.maxSlopeDeg);
        s->mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -c.radius);   // only the lower end can stand on something
        s->mEnhancedInternalEdgeRemoval = true;                              // no bumps where two floor pieces meet
        s->mMass = c.mass;
        s->mMaxStrength = c.strength;

        CharacterHandle handle{ new JPH::CharacterVirtual(s, toJolt(reg.get<Transform>(e).position), JPH::Quat::sIdentity(), userData, &system) };
        handle.character->SetListener(&reg.ctx().get<PhysicsWorld>().characterContacts);
        reg.emplace<CharacterHandle>(e, std::move(handle));
        startMoving(reg, e);
    }

    void PhysicsCharacter::on_destroy(entt::registry& reg, entt::entity e) {
        reg.remove<CharacterHandle, Moving>(e);
    }

    void PhysicsCharacter::on_update(entt::registry& reg, entt::entity e) {
        on_destroy(reg, e);
        on_construct(reg, e);
    }

    // ---- once per program, once per tick, once per frame ---------------------------------------------------------------

    void physicsInit(entt::registry& reg) {
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();

        PhysicsWorld& world = reg.ctx().emplace<PhysicsWorld>();
        const int threads = int(std::max(2u, std::thread::hardware_concurrency())) - 1;
        world.contacts.reg = &reg;
        world.temp = std::make_unique<JPH::TempAllocatorImplWithMallocFallback>(16 * 1024 * 1024);
        world.jobs = std::make_unique<JPH::JobSystemThreadPool>(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, threads);
        world.system = std::make_unique<JPH::PhysicsSystem>();
        world.system->Init(kMaxBodies, 0, kMaxBodyPairs, kMaxContacts, world.rules, world.rules, world.rules);
        world.system->SetContactListener(&world.contacts);

        reg.on_construct<Transform::ChangeFlag>().connect<&onTransformChanged>();
    }

    void physicsShutdown(entt::registry& reg) {
        reg.on_construct<Transform::ChangeFlag>().disconnect<&onTransformChanged>();
        reg.clear<PhysicsCharacter, PhysicsBody, CollisionMesh>();   // while the world they live in is still there
        reg.ctx().erase<PhysicsWorld>();
        JPH::UnregisterTypes();
        delete JPH::Factory::sInstance;
        JPH::Factory::sInstance = nullptr;
    }

    void physicsStep(entt::registry& reg, float dt) {
        PhysicsWorld& world = reg.ctx().get<PhysicsWorld>();
        if (world.added > 100) {   // e.g. a new map. Slow, but it makes every later search faster
            world.system->OptimizeBroadPhase();
            world.added = 0;
        }

        takeTeleports(reg);
        pushKinematicBodies(reg, dt);
        moveCharacters(reg, dt);
        const JPH::EPhysicsUpdateError error = world.system->Update(dt, 4, world.temp.get(), world.jobs.get());
        if (error != JPH::EPhysicsUpdateError::None && !std::exchange(world.isFull, true))
            ROJ_LOG_WARN("physics: too many contacts at once, some are ignored (kMaxBodyPairs and kMaxContacts in jolt.cpp)");
        writeTransforms(reg);
        sendContacts(reg);
    }

    void physicsRestore(entt::registry& reg) {
        takeTeleports(reg);
        for (const auto [e, moving, t] : reg.view<Moving, const Transform>().each()) {
            if (moving.shown == moving.now) continue;
            // A kinematic body may have been moved since: what you wrote stays.
            const Pose real{ t.position == moving.shown.position ? moving.now.position : t.position,
                t.rotation == moving.shown.rotation ? moving.now.rotation : t.rotation };
            moving.shown = moving.now;
            setPose(reg, e, real);
        }
    }

    void physicsShow(entt::registry& reg, float alpha) {
        takeTeleports(reg);
        for (const auto [e, moving, t] : reg.view<Moving, const Transform>().each()) {
            if (moving.before == moving.now && moving.shown == moving.now) continue;
            Pose pose{ t.position, t.rotation };
            if (pose.position == moving.shown.position) pose.position = moving.shown.position = glm::mix(moving.before.position, moving.now.position, alpha);
            if (pose.rotation == moving.shown.rotation) pose.rotation = moving.shown.rotation = glm::slerp(moving.before.rotation, moving.now.rotation, alpha);
            setPose(reg, e, pose);
        }
    }

    // ---- collision from meshes ------------------------------------------------------------------------------------------

    bool physicsBuildMesh(entt::registry& reg, entt::entity owner, std::span<const CollisionPart> parts) {
        const Triangles all = trianglesOf(reg, parts);
        if (all.indices.empty()) return false;

        JPH::VertexList points;
        points.reserve(all.points.size());
        for (const glm::vec3& p : all.points) points.push_back(JPH::Float3(p.x, p.y, p.z));
        JPH::IndexedTriangleList triangles;
        triangles.reserve(all.indices.size() / 3);
        for (std::size_t i = 0; i < all.indices.size(); i += 3)
            triangles.push_back(JPH::IndexedTriangle(all.indices[i], all.indices[i + 1], all.indices[i + 2]));

        JPH::MeshShapeSettings settings(std::move(points), std::move(triangles));
        settings.SetEmbedded();   // it is on the stack, Jolt must not delete it
        const auto result = settings.Create();
        if (result.HasError()) return false;
        reg.emplace_or_replace<CollisionMesh>(owner, result.Get(), nullptr, std::vector<CollisionPart>(parts.begin(), parts.end()));

        std::vector<entt::entity> waiting;
        for (const auto [e, body] : reg.view<const PhysicsBody>(entt::exclude<BodyHandle>).each())
            if (body.shape.type == ShapeType::Mesh && body.shape.mesh == owner) waiting.push_back(e);
        for (const entt::entity e : waiting) PhysicsBody::on_construct(reg, e);
        return true;
    }

    bool physicsHasMesh(const entt::registry& reg, entt::entity owner) {
        return reg.valid(owner) && reg.all_of<CollisionMesh>(owner);
    }

    // ---- asking ---------------------------------------------------------------------------------------------------------

    std::optional<RayHit> physicsRaycast(const entt::registry& reg, const glm::vec3& from, const glm::vec3& direction, float range, entt::entity ignore) {
        const JPH::PhysicsSystem& system = *reg.ctx().get<PhysicsWorld>().system;
        const JPH::IgnoreSingleBodyFilter notThis(bodyOf(reg, ignore));
        const JPH::RRayCast ray{ toJolt(from), toJolt(direction * range) };
        JPH::RayCastResult hit;
        if (!system.GetNarrowPhaseQueryNoLock().CastRay(ray, hit, {}, NoTriggers(), notThis)) return std::nullopt;

        const JPH::BodyLockRead lock(system.GetBodyLockInterfaceNoLock(), hit.mBodyID);
        const JPH::Body& body = lock.GetBody();
        const JPH::RVec3 point = ray.GetPointOnRay(hit.mFraction);
        return RayHit{ entityOf(body), toGlm(JPH::Vec3(point)), toGlm(body.GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, point)), hit.mFraction * range };
    }

    std::optional<RayHit> physicsSweep(const entt::registry& reg, const glm::vec3& from, const glm::vec3& direction, float range, float radius, entt::entity ignore) {
        const JPH::PhysicsSystem& system = *reg.ctx().get<PhysicsWorld>().system;
        const JPH::IgnoreSingleBodyFilter notThis(bodyOf(reg, ignore));
        const JPH::Ref<JPH::Shape> ball = new JPH::SphereShape(radius);
        const JPH::RShapeCast cast = JPH::RShapeCast::sFromWorldTransform(ball, JPH::Vec3::sReplicate(1.0f),
            JPH::RMat44::sTranslation(toJolt(from)), toJolt(direction * range));
        JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
        system.GetNarrowPhaseQueryNoLock().CastShape(cast, JPH::ShapeCastSettings(), JPH::RVec3::sZero(), collector, {}, NoTriggers(), notThis);
        if (!collector.HadHit()) return std::nullopt;

        const JPH::ShapeCastResult& hit = collector.mHit;
        const JPH::BodyLockRead lock(system.GetBodyLockInterfaceNoLock(), hit.mBodyID2);
        return RayHit{ entityOf(lock.GetBody()), toGlm(hit.mContactPointOn2), -toGlm(hit.mPenetrationAxis.NormalizedOr(JPH::Vec3::sAxisY())), hit.mFraction * range };
    }

    std::vector<entt::entity> physicsOverlap(const entt::registry& reg, const glm::vec3& center, float radius) {
        const JPH::PhysicsSystem& system = *reg.ctx().get<PhysicsWorld>().system;
        const JPH::Ref<JPH::Shape> ball = new JPH::SphereShape(radius);
        JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
        system.GetNarrowPhaseQueryNoLock().CollideShape(ball, JPH::Vec3::sReplicate(1.0f), JPH::RMat44::sTranslation(toJolt(center)),
            JPH::CollideShapeSettings(), JPH::RVec3::sZero(), collector, {}, NoTriggers());

        std::vector<entt::entity> found;
        for (const JPH::CollideShapeResult& hit : collector.mHits)
            found.push_back(entityOf(JPH::BodyLockRead(system.GetBodyLockInterfaceNoLock(), hit.mBodyID2).GetBody()));
        std::sort(found.begin(), found.end());
        found.erase(std::unique(found.begin(), found.end()), found.end());
        return found;
    }

    // ---- pushing --------------------------------------------------------------------------------------------------------

    glm::vec3 physicsVelocity(const entt::registry& reg, entt::entity e) {
        if (const auto* c = reg.try_get<PhysicsCharacter>(e)) return c->velocity;
        const auto* body = reg.try_get<BodyHandle>(e);
        return body ? toGlm(reg.ctx().get<PhysicsWorld>().system->GetBodyInterfaceNoLock().GetLinearVelocity(body->id)) : glm::vec3(0.0f);
    }

    void physicsSetVelocity(entt::registry& reg, entt::entity e, const glm::vec3& velocity, const glm::vec3& spin) {
        if (auto* c = reg.try_get<PhysicsCharacter>(e)) c->velocity = velocity;
        else if (const auto* body = reg.try_get<BodyHandle>(e); body && body->motion == Motion::Dynamic)
            bodies(reg).SetLinearAndAngularVelocity(body->id, toJolt(velocity), toJolt(spin));
    }

    void physicsPush(entt::registry& reg, entt::entity e, const glm::vec3& impulse) {
        if (auto* c = reg.try_get<PhysicsCharacter>(e)) c->velocity += impulse / c->mass;
        else if (const auto* body = reg.try_get<BodyHandle>(e); body && body->motion == Motion::Dynamic)
            bodies(reg).AddImpulse(body->id, toJolt(impulse));
    }

    std::optional<PhysicsBox> physicsBox(const entt::registry& reg, entt::entity e) {
        const JPH::BodyID id = bodyOf(reg, e);
        if (id.IsInvalid()) return std::nullopt;
        const JPH::BodyLockRead lock(reg.ctx().get<PhysicsWorld>().system->GetBodyLockInterfaceNoLock(), id);
        const JPH::Body& body = lock.GetBody();
        const JPH::AABox local = body.GetShape()->GetLocalBounds();
        const JPH::RVec3 center = body.GetCenterOfMassTransform() * local.GetCenter();
        return PhysicsBox{ toGlm(JPH::Vec3(center)), toGlm(local.GetSize()), toGlm(body.GetRotation()) };
    }

}  // namespace roj
