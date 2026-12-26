#include <entity/transform.h>
#include <entt/entity/registry.hpp>
namespace roj
{
	namespace {
		template<typename Nodes>
		bool in_subtree(Nodes& nodes, entt::entity node, entt::entity root) {
			if (node == root) return true;
			for (entt::entity it = node; it != entt::null; it = nodes.get(it).source) {
				if (it == root)
					return true;
			}
			return false;
		}

		template<typename Nodes, typename Visit>
		void walk_subtree(Nodes& nodes, entt::entity root, Visit visit) {
			entt::entity it = root;
			for (;;) {
				if (visit(it)) {
					const entt::entity first = nodes.get(it).target;
					if (first != entt::null) {
						it = first;
						continue;
					}
				}
				while (it != root && nodes.get(it).successor == entt::null)
					it = nodes.get(it).source;
				if (it == root)
					return;
				it = nodes.get(it).successor;
			}
		}

		template<typename Nodes>
		void unlink(Nodes& nodes, entt::entity e) {
			auto& n = nodes.get(e);
			if (n.predecessor != entt::null) {
				nodes.get(n.predecessor).successor = n.successor;
			}
			else if (n.source != entt::null) {
				auto& oldParent = nodes.get(n.source);
				if (oldParent.target == e)
					oldParent.target = n.successor;
			}
			if (n.successor != entt::null)
				nodes.get(n.successor).predecessor = n.predecessor;

			n.source = n.predecessor = n.successor = entt::null;
		}

		template<typename Nodes>
		void append_child(Nodes& nodes, entt::entity parent, entt::entity child) {
			auto& p = nodes.get(parent);
			auto& c = nodes.get(child);
			c.source = parent;
			c.successor = entt::null;
			c.predecessor = entt::null;

			if (p.target == entt::null) {
				p.target = child;
			}
			else {
				entt::entity last = p.target;
				while (nodes.get(last).successor != entt::null)
					last = nodes.get(last).successor;
				nodes.get(last).successor = child;
				c.predecessor = last;
			}
		}

		template<typename Nodes>
		void relabel_subtree(Nodes& nodes, entt::entity root, uint16_t lineage, uint16_t depth) {
			walk_subtree(nodes, root, [&](entt::entity e) {
				auto& n = nodes.get(e);
				if (e == root) {
					n.lineage = lineage;
					n.depth = depth;
				}
				else {
					const auto& p = nodes.get(n.source);
					n.lineage = p.lineage;
					n.depth = static_cast<uint16_t>(p.depth + 1);
				}
				return true;
				});
		}
	}

	Transform::operator glm::mat4() const {
		return glm::translate(glm::mat4(1.0f), position) * glm::mat4_cast(rotation) * glm::scale(glm::mat4(1.0f), scale);
	}

	void Transform::on_construct(entt::registry& reg, entt::entity entity) {
		reg.emplace<GlobalMatrix>(entity);
		reg.emplace<Transform::Node>(entity);
		reg.emplace<Transform::ChangeFlag>(entity);
	}

	void Transform::on_destroy(entt::registry& reg, entt::entity entity) {
		reg.remove<Transform::ChangeFlag, Transform::Node, GlobalMatrix>(entity);
	}

	void Transform::on_update(entt::registry& reg, entt::entity entity) {
		auto& nodes = reg.storage<Transform::Node>();
		auto& dirty = reg.storage<Transform::ChangeFlag>();

		walk_subtree(nodes, entity, [&](entt::entity e) {
			if (dirty.contains(e))
				return false;
			dirty.emplace(e);
			return true;
			});
	}

	bool Transform::attach(entt::registry& reg, entt::entity child, entt::entity parent) {
		auto& nodes = reg.storage<Transform::Node>();

		if (!nodes.contains(child) || (parent != entt::null && !nodes.contains(parent)))
			return false;

		if (in_subtree(nodes, parent, child)) 
			return false;

		unlink(nodes, child);
		if (parent != entt::null) {
			append_child(nodes, parent, child);
			const auto& parentNode = nodes.get(parent);
			relabel_subtree(nodes, child, parentNode.lineage, static_cast<uint16_t>(parentNode.depth + 1));
		}
		else {
			relabel_subtree(nodes, child, nodes.get(child).lineage, 0);
		}

		reg.patch<Transform>(child);
		return true;
	}

	bool Transform::insert(entt::registry& reg, entt::entity node, entt::entity child, entt::entity parent) {
		auto& nodes = reg.storage<Transform::Node>();
		auto& dirty = reg.storage<Transform::ChangeFlag>();

		if (node == child)
			return false;
		if (!nodes.contains(node) || !nodes.contains(parent) || !nodes.contains(child))
			return false;
		if (nodes.get(child).source != parent)
			return false;
		if (in_subtree(nodes, parent, node))
			return false;

		unlink(nodes, node); 

		auto& n = nodes.get(node);
		auto& c = nodes.get(child);

		n.source = parent;
		n.predecessor = c.predecessor;
		n.successor = c.successor;
		if (n.predecessor != entt::null)
			nodes.get(n.predecessor).successor = node;
		else
			nodes.get(parent).target = node;
		if (n.successor != entt::null)
			nodes.get(n.successor).predecessor = node;


		append_child(nodes, node, child);

		const auto& parentNode = nodes.get(parent);
		relabel_subtree(nodes, node, parentNode.lineage, static_cast<uint16_t>(parentNode.depth + 1));
		walk_subtree(nodes, node, [&](entt::entity e) { // structural changes do not get to skip branches.
			if (!dirty.contains(e))
				dirty.emplace(e);
			return true;
			});
		return true;
	}

	void Transform::Node::on_construct(entt::registry& reg, entt::entity entity) {
		static uint16_t nTree = 0;
		auto& node = reg.get<Transform::Node>(entity);
		Transform::Node* parent = reg.try_get<Transform::Node>(node.source);
		node.lineage = parent ? parent->lineage : nTree++;
		node.depth = parent ? parent->depth + 1 : 0;
	}

	void Transform::Node::on_destroy(entt::registry& reg, entt::entity entity) {
		auto& nodes = reg.storage<Transform::Node>();
		while (nodes.get(entity).target != entt::null)
			reg.destroy(nodes.get(entity).target);
		unlink(nodes, entity);
	}

	void Transform::propagate(entt::registry& reg) {
		reg.sort<Transform::ChangeFlag>([&reg](const entt::entity lhs, const entt::entity rhs) {
			auto& lnode = reg.get<Transform::Node>(lhs);
			auto& rnode = reg.get<Transform::Node>(rhs);

			return (lnode.lineage < rnode.lineage) ||
				((lnode.lineage == rnode.lineage) && (lnode.depth < rnode.depth));
			});

		for (auto&& entity : reg.view<Transform::ChangeFlag>()) {
			auto& node = reg.get<Transform::Node>(entity);
			auto& local = reg.get<Transform>(entity);
			auto& global = reg.get<Transform::GlobalMatrix>(entity);

			if (node.source != entt::null) {
				auto& parentGlobal = reg.get<Transform::GlobalMatrix>(node.source);
				global = static_cast<Transform::GlobalMatrix>(glm::mat4(parentGlobal) * glm::mat4(local));
			}
			else {
				global = static_cast<Transform::GlobalMatrix>(glm::mat4(local));
			}

		}
		reg.clear<Transform::ChangeFlag>();
	}
}