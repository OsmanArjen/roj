#include <core/system.h>
#include <taskflow/taskflow.hpp>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <queue>

namespace roj
{
	void SystemGraph::insert(internal::GraphRef pred, internal::GraphRef succ) {
		m_dependencies.emplace_back(pred, succ);
		m_dirty = true;
	}

	void SystemGraph::include(internal::GraphRef child, internal::GraphRef parent) {
		assert(parent.is_set);
		auto& parents = constraints(child).parents;
		if (std::find(parents.begin(), parents.end(), parent.index) == parents.end()) {
			parents.push_back(parent.index);
			m_dirty = true;
		}
	}

	void SystemGraph::affinity(internal::GraphRef target, SystemAffinity a) {
		constraints(target).affinity = a;
		m_dirty = true;
	}

	void SystemGraph::mode(ScheduleMode m) {
		m_schedule.mode = m;
	}

	ScheduleMode SystemGraph::mode() const {
		return m_schedule.mode;
	}

	std::size_t SystemGraph::size() const {
		return m_schedule.nodes.size();
	}

	SystemGraph::matrix_type SystemGraph::graph() const {
		const std::size_t n = m_data.size();
		// Vertices: n systems, then a begin/end pair of virtual vertices per set.
		// 'reach' is kept transitively closed while edges are added.
		matrix_type reach(n + 2 * m_sets.size());
		const auto entry = [n](internal::GraphRef r) { return r.is_set ? n + 2 * r.index : r.index; };
		const auto exit = [n](internal::GraphRef r) { return r.is_set ? n + 2 * r.index + 1 : r.index; };

		const auto nest = [&](internal::GraphRef child, const internal::Constraints& c) {
			for (const std::size_t p : c.parents) {
				link(reach, entry({ p, true }), entry(child));
				link(reach, exit(child), exit({ p, true }));
			}
			};
		for (std::size_t s = 0; s < m_sets.size(); ++s) {
			link(reach, entry({ s, true }), exit({ s, true }));
			nest({ s, true }, m_sets[s]);
		}
		for (std::size_t v = 0; v < n; ++v) nest({ v, false }, m_data[v].constraints);

		// 1. Explicit constraints go in first, so they can never be reversed.
		for (const auto& [pred, succ] : m_dependencies) link(reach, exit(pred), entry(succ));

		// 2. Order conflicting systems: registration order, unless already ordered.
		std::vector<internal::access_map> accesses;
		accesses.reserve(n);
		for (std::size_t v = 0; v < n; ++v) {
			accesses.push_back(m_data[v].accesses);
		}
		for (std::size_t b = 1; b < m_registered.size(); ++b) {
			for (std::size_t a = b; a-- > 0;) {
				const std::size_t i = m_registered[a], j = m_registered[b];
				if (conflicts(accesses[i], accesses[j]) && !reach.contains(j, i)) link(reach, i, j);
			}
		}

		// 3. Drop the virtual vertices and redundant edges.
		matrix_type matrix(n);
		for (std::size_t i = 0; i < n; ++i) {
			for (std::size_t j = 0; j < n; ++j) {
				if (reach.contains(i, j)) matrix.insert(i, j);
			}
		}
		transitiveReduction(matrix);
		return matrix;
	}

	const Schedule& SystemGraph::schedule() {
		if (!m_dirty) return m_schedule;
		const matrix_type matrix = graph();
		const std::size_t n = m_schedule.nodes.size();

		// Apply inherited affinity
		for (std::size_t v = 0; v < n; ++v) {
			auto& node = m_schedule.nodes[v];
			node.affinity = SystemAffinity::Any;
			for (const auto* c : inherited(v)) {
				if (c->affinity == SystemAffinity::Main) node.affinity = SystemAffinity::Main;
			}
		}

		std::vector<std::uint32_t> degree(n, 0u);
		m_schedule.offsets.assign(n + 1, 0u);
		for (auto [pred, succ] : matrix.edges()) {
			++m_schedule.offsets[pred + 1];
			++degree[succ];
		}
		for (std::size_t i = 0; i < n; ++i) m_schedule.offsets[i + 1] += m_schedule.offsets[i];
		m_schedule.successors.assign(m_schedule.offsets[n], 0u);
		std::vector<std::uint32_t> cursor(m_schedule.offsets.begin(), m_schedule.offsets.end() - 1);
		for (auto [pred, succ] : matrix.edges()) {
			m_schedule.successors[cursor[pred]++] = static_cast<std::uint32_t>(succ);
		}

		// Kahn's algorithm; ties broken by vertex index so serial runs are deterministic.
		m_schedule.order.clear();
		m_schedule.order.reserve(n);
		m_schedule.roots.clear();
		std::vector<std::uint32_t> left = degree;
		std::priority_queue<std::uint32_t, std::vector<std::uint32_t>, std::greater<>> ready;
		for (std::size_t v = 0; v < n; ++v) {
			if (left[v] == 0) {
				ready.push(static_cast<std::uint32_t>(v));
				m_schedule.roots.push_back(static_cast<std::uint32_t>(v));
			}
		}
		while (!ready.empty()) {
			const std::uint32_t v = ready.top();
			ready.pop();
			m_schedule.order.push_back(v);
			for (std::uint32_t e = m_schedule.offsets[v]; e < m_schedule.offsets[v + 1]; ++e) {
				if (--left[m_schedule.successors[e]] == 0) ready.push(m_schedule.successors[e]);
			}
		}

		assert(m_schedule.order.size() == n);
		m_schedule.indegree = std::move(degree);
		m_dirty = false;
		return m_schedule;
	}

	void SystemGraph::transitiveReduction(matrix_type& graph) const {
		const auto length = graph.size();
		for (std::size_t v{}; v < length; ++v) {
			graph.erase(v, v);
		}
		for (std::size_t vj{}; vj < length; ++vj) {
			for (std::size_t vi{}; vi < length; ++vi) {
				if (graph.contains(vi, vj)) {
					for (std::size_t vk{}; vk < length; ++vk) {
						if (graph.contains(vj, vk)) {
							graph.erase(vi, vk);
						}
					}
				}
			}
		}
	}

	void SystemGraph::link(matrix_type& reach, std::size_t from, std::size_t to) {
		assert(!(from == to || reach.contains(to, from)));
		if (reach.contains(from, to)) return;
		for (std::size_t a = 0; a < reach.size(); ++a) {
			if (a != from && !reach.contains(a, from)) continue;
			for (std::size_t b = 0; b < reach.size(); ++b) {
				if (b == to || reach.contains(to, b)) reach.insert(a, b);
			}
		}
	}

	std::vector<const internal::Constraints*> SystemGraph::inherited(std::size_t v) const {
		std::vector<const internal::Constraints*> out{ &m_data[v].constraints };
		std::vector<bool> seen(m_sets.size(), false);
		for (std::size_t i = 0; i < out.size(); ++i) {
			for (const std::size_t p : out[i]->parents) {
				if (!seen[p]) {
					seen[p] = true;
					out.push_back(&m_sets[p]);
				}
			}
		}
		return out;
	}

	bool SystemGraph::conflicts(const internal::access_map& lhs, const internal::access_map& rhs) {
		for (const auto& [id, writes] : lhs) {
			const auto it = rhs.find(id);
			if (it != rhs.end() && (writes || it->second)) return true;
		}
		return false;
	}

	internal::Constraints& SystemGraph::constraints(internal::GraphRef r) {
		return r.is_set ? m_sets[r.index] : m_data[r.index].constraints;
	}

	namespace internal
	{
		namespace {
			// Inbox item that tells the calling thread every node has finished.
			constexpr std::uint32_t done = std::numeric_limits<std::uint32_t>::max();

			struct ExecutorState {
				tf::Executor& pool;
				entt::registry& reg;
				const Schedule& sched;
				std::vector<std::atomic<std::uint32_t>> pending{};   // unfinished predecessors per node
				std::atomic<std::uint32_t> remaining{};              // nodes that have not finished yet

				std::mutex mutex{};                              // guards the inbox
				std::condition_variable wake{};
				std::vector<std::uint32_t> inbox{};              // work for the calling thread, then `done`
				std::uint32_t inboxHead{ 0 };
				std::uint32_t inboxTail{ 0 };
			};

			void execute(ExecutorState& state, std::uint32_t v);

			void prepare(ExecutorState& state, std::size_t n) {
				state.pending = std::vector<std::atomic<std::uint32_t>>(n);
				state.inbox.resize(n + 1);                     // every node at most once, plus `done`
				for (std::size_t i = 0; i < n; ++i) {
					state.pending[i].store(state.sched.indegree[i], std::memory_order_relaxed);
				}
				state.remaining.store(static_cast<std::uint32_t>(n), std::memory_order_relaxed);
				state.inboxHead = 0;
				state.inboxTail = 0;
			}

			void post(ExecutorState& state, std::uint32_t item) {
				std::lock_guard<std::mutex> lock(state.mutex);
				assert(state.inboxTail < state.inbox.size());
				state.inbox[state.inboxTail++] = item;
				// Notify while locked: after `done`, `state` is destroyed as soon as the mutex is free.
				state.wake.notify_one();
			}

			void dispatch(ExecutorState& state, std::uint32_t v) {
				if (state.sched.nodes[v].affinity == SystemAffinity::Main) {
					post(state, v);
				}
				else {
					state.pool.silent_async([&state, v]() { execute(state, v); });
				}
			}

			void run(entt::registry& reg, const SystemNode& node) {
				// A system that is only named in a constraint and was never registered has no callback.
				if (node.run) node.run(reg);
			}

			void execute(ExecutorState& state, std::uint32_t v) {
				run(state.reg, state.sched.nodes[v]);

				// acq_rel: whoever drops a counter to zero sees the writes of all predecessors.
				for (std::uint32_t e = state.sched.offsets[v]; e < state.sched.offsets[v + 1]; ++e) {
					const std::uint32_t w = state.sched.successors[e];
					if (state.pending[w].fetch_sub(1, std::memory_order_acq_rel) == 1) {
						dispatch(state, w);
					}
				}
				// Must stay the last access to `state` (apart from posting `done`).
				if (state.remaining.fetch_sub(1, std::memory_order_acq_rel) == 1) {
					post(state, done);
				}
			}
		}

		void progress(entt::registry& reg, const Schedule& sched) {
			const std::size_t n = sched.nodes.size();
			assert(sched.order.size() == n && sched.indegree.size() == n && sched.offsets.size() == n + 1);
			assert(n < done);

			// Without nodes nobody would ever post `done`.
			if (n == 0) return;

			if (sched.mode == ScheduleMode::Serial) {
				for (const std::uint32_t v : sched.order) {
					run(reg, sched.nodes[v]);
				}
				return;
			}

			assert(reg.ctx().contains<tf::Executor>());
			ExecutorState state{ reg.ctx().get<tf::Executor>(), reg, sched };
			// Blocking one of the pool's own workers here can deadlock the pool.
			assert(state.pool.this_worker_id() == -1);
			assert(!sched.roots.empty());

			prepare(state, n);
			for (const std::uint32_t v : sched.roots) {
				dispatch(state, v);
			}

			// The calling thread runs the Main systems until every node has finished.
			std::unique_lock<std::mutex> lock(state.mutex);
			while (true) {
				state.wake.wait(lock, [&state]() { return state.inboxHead != state.inboxTail; });
				const std::uint32_t v = state.inbox[state.inboxHead++];
				if (v == done) break;
				lock.unlock();
				execute(state, v);
				lock.lock();
			}
		}
	}
}