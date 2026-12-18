#pragma once
#include <core/meta.h>
#include <entt/container/dense_set.hpp>
#include <entt/container/dense_map.hpp>
#include <entt/graph/adjacency_matrix.hpp>
#include <entt/entity/registry.hpp>
#include <entt/entity/helper.hpp>

#include <cstdint>
#include <functional>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
namespace roj
{
	namespace internal
	{
		template<typename Type>
		struct access_traits {
			using accesses = entt::type_list<>;
		};

		template<typename Type>
			requires requires { typename Type::accesses; }
		struct access_traits<Type> {
			using accesses = typename Type::accesses;
		};

		template<bool Cond, typename List>
		using list_if = std::conditional_t<Cond, List, entt::type_list<>>;

		template<typename Type>
		struct access {
			using extra = access<typename access_traits<std::remove_const_t<Type>>::accesses>;

			using ro = entt::type_list_cat_t<
				list_if<std::is_const_v<Type>, entt::type_list<std::remove_const_t<Type>>>,
				typename extra::ro,
				list_if<std::is_const_v<Type>, typename extra::rw>>;

			using rw = entt::type_list_cat_t<
				list_if<!std::is_const_v<Type>, entt::type_list<Type>>,
				list_if<!std::is_const_v<Type>, typename extra::rw>>;

			static decltype(auto) get(entt::registry& reg) {
				if constexpr (std::is_same_v<std::remove_const_t<Type>, entt::registry>) {
					return reg;
				}
				else {
					return reg.ctx().template emplace<std::remove_reference_t<Type>>();
				}
			}
		};

		template<typename... Get, typename... Exclude>
		struct access<entt::basic_view<entt::get_t<Get...>, entt::exclude_t<Exclude...>>> {
			using type = entt::basic_view<entt::get_t<Get...>, entt::exclude_t<Exclude...>>;
			using ro = entt::type_list_cat_t<entt::type_list<typename Exclude::element_type...>, typename access<entt::constness_as_t<typename Get::element_type, Get>>::ro...>;
			using rw = entt::type_list_cat_t<typename access<entt::constness_as_t<typename Get::element_type, Get>>::rw...>;
			static decltype(auto) get(entt::registry& reg) {
				return static_cast<type>(entt::as_view(reg));
			}
		};

		template<typename... Get, typename... Exclude>
		struct access<const entt::basic_view<entt::get_t<Get...>, entt::exclude_t<Exclude...>>>
			: access<entt::basic_view<entt::get_t<Get...>, entt::exclude_t<Exclude...>>> {
		};

		template<typename... Owned, typename... Get, typename... Exclude>
		struct access<entt::basic_group<entt::owned_t<Owned...>, entt::get_t<Get...>, entt::exclude_t<Exclude...>>> {
			using type = entt::basic_group<entt::owned_t<Owned...>, entt::get_t<Get...>, entt::exclude_t<Exclude...>>;
			using ro = entt::type_list_cat_t<entt::type_list<typename Exclude::element_type...>, typename access<entt::constness_as_t<typename Get::element_type, Get>>::ro..., typename access<entt::constness_as_t<typename Owned::element_type, Owned>>::ro...>;
			using rw = entt::type_list_cat_t<typename access<entt::constness_as_t<typename Get::element_type, Get>>::rw..., typename access<entt::constness_as_t<typename Owned::element_type, Owned>>::rw...>;
			static decltype(auto) get(entt::registry& reg) {
				return static_cast<type>(entt::as_group(reg));
			}
		};

		template<typename... Owned, typename... Get, typename... Exclude>
		struct access<const entt::basic_group<entt::owned_t<Owned...>, entt::get_t<Get...>, entt::exclude_t<Exclude...>>>
			: access<entt::basic_group<entt::owned_t<Owned...>, entt::get_t<Get...>, entt::exclude_t<Exclude...>>> {
		};

		template<typename... Args>
		struct access<entt::type_list<Args...>> {
			using args = entt::type_list<std::remove_const_t<Args>...>;
			using ro = entt::type_list_cat_t<typename access<Args>::ro...>;
			using rw = entt::type_list_cat_t<typename access<Args>::rw...>;

			static auto get(entt::registry& reg) {
				return std::tuple<decltype(access<Args>::get(reg))...>(access<Args>::get(reg)...);
			}
		};

		template<typename Ret, typename... Args>
		access<entt::type_list<std::remove_reference_t<Args>...>> declaccess(Ret(*)(Args...)) { return {}; }
	}

	template<auto Fn>
	struct access {
		using type = decltype(internal::declaccess(Fn));
		using ro = typename type::ro;
		using rw = typename type::rw;
		static decltype(auto) get(entt::registry& reg) {
			return type::get(reg);
		}
	};


	enum class SystemAffinity : std::uint8_t { Any, Main };
	enum class ScheduleMode : std::uint8_t { Parallel, Serial };

	struct SystemNode {
		using callback_t = void(*)(entt::registry&);
		callback_t run = nullptr;
		std::string_view name{};
		SystemAffinity affinity = SystemAffinity::Any;     // resolved, includes sets
	};

	struct Schedule {
		std::vector<SystemNode> nodes;
		std::vector<std::uint32_t> order;      // topological order
		std::vector<std::uint32_t> offsets;    // successors of v: [offsets[v], offsets[v + 1])
		std::vector<std::uint32_t> successors;
		std::vector<std::uint32_t> indegree;
		std::vector<std::uint32_t> roots;
		ScheduleMode mode = ScheduleMode::Parallel;
	};

	namespace internal
	{
		// Systems are passed as function pointers, anything else (usually an enum value) names a set.
		template<auto V>
		concept system_function = std::is_pointer_v<decltype(V)> && std::is_function_v<std::remove_pointer_t<decltype(V)>>;

		struct GraphRef {
			std::size_t index;
			bool is_set;
		};

		using access_map = entt::dense_map<entt::id_type, bool, std::identity>; // resource -> writes?

		// Everything that can be attached to a system can also be attached to a set.
		struct Constraints {
			SystemAffinity affinity = SystemAffinity::Any;
			std::vector<std::size_t> parents;   // sets this item belongs to
		};

		struct SystemData {
			Constraints constraints;
			access_map accesses;
		};

	}

	class SystemGraph {
		using id_set = entt::dense_set<std::size_t, std::identity>;
	public:
		using matrix_type = entt::adjacency_matrix<entt::directed_tag>;
		using callback_t = SystemNode::callback_t;

		template<auto Fn>
		std::size_t emplace(entt::registry& reg) {
			static_assert(internal::system_function<Fn>, "emplace expects a system function");
			const std::size_t v = vertex<Fn>().index;
			if (!m_schedule.nodes[v].run) {
				(void)roj::access<Fn>::get(reg);
				record(m_data[v].accesses, typename roj::access<Fn>::ro{}, typename roj::access<Fn>::rw{});
				m_registered.push_back(v);
				m_schedule.nodes[v].run = +[](entt::registry& r) {
					std::apply(Fn, roj::access<Fn>::get(r));
					};
				m_dirty = true;
			}
			return v;
		}

		// Resolves a system (function pointer) or a set (anything else, usually an enum value)
		// to its graph vertex, creating it on first use.
		template<auto X>
		internal::GraphRef vertex() {
			if constexpr (internal::system_function<X>) {
				const auto [it, inserted] = m_systems.emplace(roj::tag<X>::value());
				const auto idx = static_cast<std::size_t>(it - m_systems.begin());
				if (inserted) {
					m_data.emplace_back();
					m_schedule.nodes.emplace_back();
					m_schedule.nodes.back().name = entt::type_name<roj::constant<X>>::value();
					m_dirty = true;
				}
				return { idx, false };
			}
			else {
				const auto [it, inserted] = m_set_ids.emplace(roj::tag<X>::value());
				const auto idx = static_cast<std::size_t>(it - m_set_ids.begin());
				if (inserted) {
					m_sets.emplace_back();
					m_dirty = true;
				}
				return { idx, true };
			}
		}

		// pred runs before succ. Either side may be a system or a set.
		void insert(internal::GraphRef pred, internal::GraphRef succ);

		// Makes child (a system or a set) a member of the set parent.
		void include(internal::GraphRef child, internal::GraphRef parent);

		void affinity(internal::GraphRef target, SystemAffinity a);

		void mode(ScheduleMode m);
		ScheduleMode mode() const;
		std::size_t size() const;

		matrix_type graph() const;
		const Schedule& schedule();

	private:
		void transitiveReduction(matrix_type& graph) const;
		static void link(matrix_type& reach, std::size_t from, std::size_t to);

		// The system's own constraints plus those of every set it is (indirectly) in.
		std::vector<const internal::Constraints*> inherited(std::size_t v) const;

		static bool conflicts(const internal::access_map& lhs, const internal::access_map& rhs);

		template<typename... Ts>
		static void append(std::vector<entt::id_type>& out, entt::type_list<Ts...>) {
			(out.push_back(entt::type_hash<Ts>::value()), ...);
		}

		template<typename... ro, typename... rw>
		static void record(internal::access_map& map, entt::type_list<ro...>, entt::type_list<rw...>) {
			map.emplace(entt::type_hash<entt::registry>::value(), false);
			(map.emplace(entt::type_hash<ro>::value(), false), ...);
			((map[entt::type_hash<rw>::value()] = true), ...);
		}

		internal::Constraints& constraints(internal::GraphRef r);

	private:
		id_set m_systems;
		id_set m_set_ids;
		std::vector<internal::SystemData> m_data;      // parallel to m_systems
		std::vector<internal::Constraints> m_sets;     // parallel to m_set_ids
		std::vector<std::size_t> m_registered;         // systems in emplace order
		std::vector<std::pair<internal::GraphRef, internal::GraphRef>> m_dependencies;
		Schedule m_schedule;
		bool m_dirty = true;
	};

	// Configures either a system or a set.
	class GraphHandle {
	public:
		GraphHandle(SystemGraph& graph, internal::GraphRef self) noexcept
			: m_graph(graph), m_self(self) {
		}

		// Runs after every X (system or set).
		template<auto... Xs>
		GraphHandle& succeed() {
			(m_graph.insert(m_graph.vertex<Xs>(), m_self), ...);
			return *this;
		}

		// Runs before every X (system or set).
		template<auto... Xs>
		GraphHandle& precede() {
			(m_graph.insert(m_self, m_graph.vertex<Xs>()), ...);
			return *this;
		}

		template<auto... Sets>
		GraphHandle& in_set() {
			static_assert((!internal::system_function<Sets> && ...), "in_set expects sets");
			(m_graph.include(m_self, m_graph.vertex<Sets>()), ...);
			return *this;
		}

		GraphHandle& affinity(SystemAffinity affinity) {
			m_graph.affinity(m_self, affinity);
			return *this;
		}

	private:
		SystemGraph& m_graph;
		internal::GraphRef m_self;
	};

	namespace internal {
		void progress(entt::registry& reg, const Schedule& sched);
	}

	template<auto Stage>
	SystemGraph& stage(entt::registry& reg) {
		return reg.ctx().emplace_as<SystemGraph>(roj::tag<Stage>::value());
	}

	template<auto Stage>
	void progress(entt::registry& reg) {
		auto& graph = stage<Stage>(reg);
		auto& schedule = graph.schedule();
		internal::progress(reg, schedule);
	}
	template<auto Schedule, auto Fn>
	GraphHandle system(entt::registry& reg) {
		auto& graph = stage<Schedule>(reg);
		return GraphHandle(graph, { graph.template emplace<Fn>(reg), false });
	}

	template<auto Schedule, auto Set>
	GraphHandle systemSet(entt::registry& reg) {
		static_assert(!internal::system_function<Set>, "a set cannot be a function");
		auto& graph = stage<Schedule>(reg);
		return GraphHandle(graph, graph.template vertex<Set>());
	}

}