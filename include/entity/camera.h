#pragma once
#include <cmath>

#include <glm/vec3.hpp>
#include <glm/gtc/quaternion.hpp>
#include <bx/math.h>

namespace roj {

    struct Camera {
        glm::vec3 position{ 0.0f, 0.0f, 0.0f };
        float yaw = 0.0f;      // degrees
        float pitch = 0.0f;      // degrees
        float fovY = 60.0f;     // degrees
        float nearPlane = 0.1f;
        float farPlane = 1000.0f;
    };

    inline glm::quat cameraRotation(const Camera* c) {
        const glm::quat qYaw = glm::angleAxis(glm::radians(c->yaw), glm::vec3(0.0f, 1.0f, 0.0f));
        const glm::quat qPitch = glm::angleAxis(glm::radians(-c->pitch), glm::vec3(1.0f, 0.0f, 0.0f));
        return qYaw * qPitch;
    }

    inline glm::vec3 cameraForward(const Camera* c) { return cameraRotation(c) * glm::vec3(0.0f, 0.0f, 1.0f); }
    inline glm::vec3 cameraRight(const Camera* c) { return cameraRotation(c) * glm::vec3(1.0f, 0.0f, 0.0f); }
    inline glm::vec3 cameraUp(const Camera* c) { return cameraRotation(c) * glm::vec3(0.0f, 1.0f, 0.0f); }

    inline glm::vec3 cameraLocalToWorld(const Camera* c, const glm::vec3& local) {
        return c->position + cameraRotation(c) * local;
    }

    inline void cameraRotate(Camera* c, float yawDeltaDeg, float pitchDeltaDeg) {
        c->yaw = std::fmod(c->yaw + yawDeltaDeg, 360.0f);                // keep float precision bounded
        c->pitch = glm::clamp(c->pitch + pitchDeltaDeg, -89.0f, 89.0f);
    }

    inline void cameraViewMatrix(const Camera* c, float* out16) {
        const glm::quat rot = cameraRotation(c);
        const glm::vec3 eye = c->position;
        const glm::vec3 at = eye + rot * glm::vec3(0.0f, 0.0f, 1.0f);
        const glm::vec3 up = rot * glm::vec3(0.0f, 1.0f, 0.0f);
        bx::mtxLookAt(out16, { eye.x, eye.y, eye.z }, { at.x, at.y, at.z }, { up.x, up.y, up.z });
    }

    inline void cameraProjMatrix(const Camera* c, float aspect, bool homogeneousDepth, float* out16) {
        bx::mtxProj(out16, c->fovY, aspect, c->nearPlane, c->farPlane, homogeneousDepth);
    }

}