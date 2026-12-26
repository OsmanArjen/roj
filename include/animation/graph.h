#pragma once
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>
#include <string>
#include <utility>
#include <vector>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/gtc/quaternion.hpp>

#include <entt/core/fwd.hpp>
#include <entt/core/hashed_string.hpp>
#include <entt/entity/entity.hpp>
#include <entt/entity/fwd.hpp>
#include <entt/container/dense_map.hpp>

#include "pose.h"
namespace roj {

    struct AnimationGraph {
        struct Builder;
        struct Instance;
        struct NodeData {
            enum Type : uint8_t {
                Clip, BlendSpace, Layer
            } type;

            uint32_t index;
            uint32_t slot;
            std::pair<uint32_t, uint32_t> inputRange;
        };

        // A pin is a slot of 32-bit words in defaultPinValues, holding one value. A named pin can be set by
        // the game; an unnamed one is a constant. Nodes only know offsets, so they never ask which it is.
        enum class ValueType : uint8_t {
            Float, Vec2, Vec3, Vec4, Quat
        };

        // Where a node reads a value of type T. T only lets the compiler catch a value of the wrong type.
        template<typename T>
        struct Value {
            uint32_t offset = 0;
        };

        // What setPin needs to find a named pin, and check its type.
        struct PinInfo {
            uint32_t offset;
            ValueType type;
        };

        struct ClipNode {
            Value<float> rate;
            entt::entity clip;
            bool loop;
        };

        struct BlendNode {
            Value<glm::vec2> point;
            float smoothing;
        };

        struct LayerNode {
            Value<float> weight;
            uint32_t mask = entt::null;
        };

        uint32_t version = 0;
        std::vector<NodeData> nodes;
        std::vector<ClipNode> clips;
        std::vector<BlendNode> blends;
		std::vector<LayerNode> layers; 
        std::vector<float> defaultPinValues;                    // what instance.pinValues starts as: every pin, named or not
        entt::dense_map<entt::id_type, PinInfo> namedPins;      // only the pins the game can set
        std::vector<uint32_t> inputs;
        std::vector<glm::vec2> inputBlendPoints;
        std::vector<std::vector<float>> masks;
        std::vector<uint32_t> order;
        uint32_t slotCount = 0;

    };

    // Collects nodes from the clips up; animBuilderBuild turns them into a graph. A node can only read
    // nodes that were added before it, so there can't be a cycle.
    struct AnimationGraph::Builder {
        struct Input {
            uint32_t node;
            glm::vec2 point;    // where it sits in the blend space
        };

        AnimationGraph graph;   // complete except for order, slots and version
        std::string error;      // the first mistake; empty = none so far
    };

    struct AnimationGraph::Instance {
        struct NodeData {
            float weight = 0.0f;
            float time = 0.0f;
        };

		entt::entity graph = entt::null;
        std::vector<float> pinValues;   // same layout as graph.defaultPinValues
        std::vector<NodeData> nodes;
        std::vector<float> inputWeights;
        detail::PoseBuffer poses;

        uint32_t version = 0;
        uint32_t frame = 0;

        std::vector<std::uint32_t> scratchSlots;
        std::vector<float> scratchWeights;
		std::vector<glm::quat> scratchRotations;

    };

    namespace detail {
        template <typename T>
        constexpr AnimationGraph::ValueType valueType() {
            using Type = AnimationGraph::ValueType;
            if constexpr (std::is_same_v<T, float>) return Type::Float;
            else if constexpr (std::is_same_v<T, glm::vec2>) return Type::Vec2;
            else if constexpr (std::is_same_v<T, glm::vec3>) return Type::Vec3;
            else if constexpr (std::is_same_v<T, glm::vec4>) return Type::Vec4;
            else {
                static_assert(std::is_same_v<T, glm::quat>, "not a pin type");
                return Type::Quat;
            }
        }

        // What a node reads at `value`.
        template <typename T>
        T readValue(const AnimationGraph::Instance& instance, AnimationGraph::Value<T> value) {
            T out;
            std::memcpy(&out, instance.pinValues.data() + value.offset, sizeof(T));
            return out;
        }
    }

    // A named pin, which the game sets by id. `value` is what every instance starts with.
    AnimationGraph::Value<float> animBuilderAddPin(AnimationGraph::Builder& builder, entt::id_type pinId, const float& value);
    AnimationGraph::Value<glm::quat> animBuilderAddPin(AnimationGraph::Builder& builder, entt::id_type pinId, const glm::quat& value);
    AnimationGraph::Value<glm::vec2> animBuilderAddPin(AnimationGraph::Builder& builder, entt::id_type pinId, const glm::vec2& value);
    AnimationGraph::Value<glm::vec3> animBuilderAddPin(AnimationGraph::Builder& builder, entt::id_type pinId, const glm::vec3& value);
    AnimationGraph::Value<glm::vec4> animBuilderAddPin(AnimationGraph::Builder& builder, entt::id_type pinId, const glm::vec4& value);

    // An unnamed pin: a value that never changes.
    AnimationGraph::Value<float> animBuilderAddConstant(AnimationGraph::Builder& builder, const float& value);
    AnimationGraph::Value<glm::quat> animBuilderAddConstant(AnimationGraph::Builder& builder, const glm::quat& value);
    AnimationGraph::Value<glm::vec2> animBuilderAddConstant(AnimationGraph::Builder& builder, const glm::vec2& value);
    AnimationGraph::Value<glm::vec3> animBuilderAddConstant(AnimationGraph::Builder& builder, const glm::vec3& value);
    AnimationGraph::Value<glm::vec4> animBuilderAddConstant(AnimationGraph::Builder& builder, const glm::vec4& value);

    // All three return the new node's index. The second plays at rate 1.
    uint32_t animBuilderAddClip(AnimationGraph::Builder& builder, entt::entity clip,
        AnimationGraph::Value<float> rate, bool loop = true);
    uint32_t animBuilderAddClip(AnimationGraph::Builder& builder, entt::entity clip, bool loop = true);
    uint32_t animBuilderAddBlend(AnimationGraph::Builder& builder, AnimationGraph::Value<glm::vec2> point,
        const std::vector<AnimationGraph::Builder::Input>& inputs, float smoothing = 0.0f);
    uint32_t animBuilderAddMask(AnimationGraph::Builder& builder, std::vector<float> boneWeights);

    uint32_t animBuilderAddLayer(AnimationGraph::Builder& builder, uint32_t base, uint32_t overlay, uint32_t mask, AnimationGraph::Value<float> weight);
    // Writes the graph that ends in `root`. On a mistake it returns false, says why in builder.error and
    // leaves `graph` alone.
    bool animBuilderBuild(AnimationGraph::Builder& builder, uint32_t root, AnimationGraph& graph);

    // Sizes the instance for the graph and puts every pin at its starting value.
    void animInstanceReset(AnimationGraph::Instance& instance, const AnimationGraph& graph);

    // By id, in the instance's graph. False, and nothing changed, if the graph has no named pin with that id
    // and type.
    bool animInstanceSetPin(const AnimationGraph& graph, AnimationGraph::Instance& instance, entt::id_type pinId, const float& value);
    bool animInstanceSetPin(const AnimationGraph& graph, AnimationGraph::Instance& instance, entt::id_type pinId, const glm::quat& value);
    bool animInstanceSetPin(const AnimationGraph& graph, AnimationGraph::Instance& instance, entt::id_type pinId, const glm::vec2& value);
    bool animInstanceSetPin(const AnimationGraph& graph, AnimationGraph::Instance& instance, entt::id_type pinId, const glm::vec3& value);
    bool animInstanceSetPin(const AnimationGraph& graph, AnimationGraph::Instance& instance, entt::id_type pinId, const glm::vec4& value);

    bool animInstanceGetPin(const AnimationGraph& graph, const AnimationGraph::Instance& instance, entt::id_type pinId, float& out);
    bool animInstanceGetPin(const AnimationGraph& graph, const AnimationGraph::Instance& instance, entt::id_type pinId, glm::quat& out);
    bool animInstanceGetPin(const AnimationGraph& graph, const AnimationGraph::Instance& instance, entt::id_type pinId, glm::vec2& out);
    bool animInstanceGetPin(const AnimationGraph& graph, const AnimationGraph::Instance& instance, entt::id_type pinId, glm::vec3& out);
    bool animInstanceGetPin(const AnimationGraph& graph, const AnimationGraph::Instance& instance, entt::id_type pinId, glm::vec4& out);

    void animInstanceAdvance(entt::registry& reg, const AnimationGraph& graph, AnimationGraph::Instance& instance, float deltaTime);
    void animInstanceEvaluate(entt::registry& reg, const AnimationGraph& graph, AnimationGraph::Instance& instance, const Rig& rig);
}