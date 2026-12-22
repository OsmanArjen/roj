#include <workbench/extend.h>

#include <algorithm>
#include <utility>

#include <entity/transform.h>

using namespace workbench;

// The tree is worked out again every frame from the parent links, so it can't be out of date.
struct Tree {
    std::vector<entt::entity> roots;
    std::vector<std::pair<entt::entity, entt::entity>> children;   // parent, child; sorted by parent
    std::vector<entt::entity> toOpen;     // this frame: above something that was selected elsewhere
    bool openAll = false, closeAll = false;
    bool scrollToSelected = false;
};

static Tree treeOf(const entt::registry& reg) {
    Tree tree;
    for (const entt::entity e : reg.view<const roj::Transform>()) {
        const entt::entity parent = parentOf(reg, e);
        if (parent == entt::null) tree.roots.push_back(e);
        else tree.children.emplace_back(parent, e);
    }
    std::stable_sort(tree.children.begin(), tree.children.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    return tree;
}

static void badges(const entt::registry& reg, entt::entity e, ImVec2 pos) {
    for (const Section* section : entries<Section>()) {
        if (!section->badge.text || !section->isOn(reg, e)) continue;
        drawBadge(pos, section->badge);
        pos.x += badgeSize(section->badge).x + 4.0f;
    }
}

static void row(Workbench& wb, const entt::registry& reg, Tree& tree, entt::entity e, entt::entity& clicked) {
    const auto first = std::lower_bound(tree.children.begin(), tree.children.end(), e, [](const auto& edge, entt::entity parent) { return edge.first < parent; });
    const bool isLeaf = first == tree.children.end() || first->first != e;

    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanAvailWidth;
    if (isLeaf) flags |= ImGuiTreeNodeFlags_Leaf;
    if (e == wb.selected) flags |= ImGuiTreeNodeFlags_Selected;
    if (tree.openAll || tree.closeAll) ImGui::SetNextItemOpen(tree.openAll);
    else if (std::find(tree.toOpen.begin(), tree.toOpen.end(), e) != tree.toOpen.end()) ImGui::SetNextItemOpen(true);

    const std::string name = entityName(reg, e);
    ImGui::PushID(int(entt::to_integral(e)));
    const bool open = ImGui::TreeNodeEx("node", flags, "%s", name.c_str());
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) clicked = e;
    if (e == wb.selected && tree.scrollToSelected) ImGui::SetScrollHereY();

    const ImVec2 corner = ImGui::GetItemRectMin(), size = ImGui::GetItemRectSize();
    badges(reg, e, ImVec2(corner.x + ImGui::GetTreeNodeToLabelSpacing() + ImGui::CalcTextSize(name.c_str()).x + 8.0f,
        corner.y + (size.y - ImGui::GetTextLineHeight() - 2.0f) * 0.5f));

    if (open) {
        for (auto child = first; child != tree.children.end() && child->first == e; ++child) row(wb, reg, tree, child->second, clicked);
        ImGui::TreePop();
    }
    ImGui::PopID();
}

static void draw(Workbench& wb, entt::registry& reg) {
    static entt::entity shown = entt::null;   // the selection the tree was last opened for

    Tree tree = treeOf(reg);
    if (wb.selected != shown) {               // selected in another window or in the scene
        for (entt::entity e = wb.selected; e != entt::null; e = parentOf(reg, e))
            if (e != wb.selected) tree.toOpen.push_back(e);
        tree.scrollToSelected = true;
        shown = wb.selected;
    }

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Hierarchy");
    ImGui::SameLine();
    ImGui::TextDisabled("%zu", tree.roots.size() + tree.children.size());
    const ImGuiStyle& style = ImGui::GetStyle();
    const float buttons = ImGui::CalcTextSize("Expand").x + ImGui::CalcTextSize("Collapse").x + 4.0f * style.FramePadding.x + style.ItemSpacing.x;
    ImGui::SameLine(ImGui::GetContentRegionMax().x - buttons);
    tree.openAll = ImGui::Button("Expand");
    ImGui::SameLine();
    tree.closeAll = ImGui::Button("Collapse");
    ImGui::Separator();

    ImGui::BeginChild("##nodes");   // the line above stays where it is
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 3.0f));
    if (tree.roots.empty()) ImGui::TextDisabled("No entities with a Transform");
    entt::entity clicked = wb.selected;
    for (const entt::entity root : tree.roots) row(wb, reg, tree, root, clicked);
    if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsAnyItemHovered()) clicked = entt::null;
    if (clicked != wb.selected) wb.selected = shown = clicked;   // it is in view already
    ImGui::PopStyleVar();
    ImGui::EndChild();
}

static const Window entry{ "Scene", &draw, Dock::LeftBottom, { .flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse } };
