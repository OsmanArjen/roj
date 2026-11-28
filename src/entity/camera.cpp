#include <entity/camera.h>

#include <cmath>

#include <bx/math.h>

#include <glm/glm.hpp>

#include <app/input.h>

namespace roj {

    void cameraViewMatrix(const Camera* c, float* out16) {
        const glm::quat rot = cameraRotation(c);
        const glm::vec3 eye = c->position;
        const glm::vec3 at = eye + rot * glm::vec3(0.0f, 0.0f, 1.0f);
        const glm::vec3 up = rot * glm::vec3(0.0f, 1.0f, 0.0f);
        bx::mtxLookAt(out16, { eye.x, eye.y, eye.z }, { at.x, at.y, at.z }, { up.x, up.y, up.z });
    }

    void cameraProjMatrix(const Camera* c, float aspect, bool homogeneousDepth, float* out16) {
        bx::mtxProj(out16, c->fovY, aspect, c->nearPlane, c->farPlane, homogeneousDepth);
    }

}