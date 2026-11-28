#include <editor/scene/component_editors.h>

#include <algorithm>

#include <editor/scene/widgets.h>

namespace roj {

	bool draw_camera_fields(Camera& c) {
		using namespace scene_ui;
		bool edited = false;

		edited |= prop_vec3("Position", c.position, 0.05f);
		edited |= prop_float("Yaw", c.yaw, 0.25f, -360.0f, 360.0f, "%.1f deg");
		edited |= prop_float("Pitch", c.pitch, 0.25f, -89.0f, 89.0f, "%.1f deg");
		edited |= prop_slider("FOV (Y)", c.fovY, 10.0f, 120.0f, "%.1f deg");

		edited |= prop_float("Near", c.nearPlane, 0.01f, 0.001f, c.farPlane * 0.999f, "%.3f", ImGuiSliderFlags_Logarithmic);
		edited |= prop_float("Far", c.farPlane, 1.0f, c.nearPlane * 1.001f, 1.0e6f, "%.1f", ImGuiSliderFlags_Logarithmic);

		return edited;
	}

}

namespace roj::scene_ui {

	bool camera_body(SceneEditor&, entt::registry&, entt::entity, Camera& c) { return draw_camera_fields(c); }

}
