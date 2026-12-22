cmake_minimum_required(VERSION 3.20)

project(ROJ LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)


set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)

set(TF_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(TF_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(ENTT_INCLUDE_HEADERS ON CACHE BOOL "" FORCE)
set(ENTT_USE_ATOMIC ON CACHE BOOL "" FORCE)

set(ASSIMP_BUILD_TESTS            OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ASSIMP_TOOLS     OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_SAMPLES          OFF CACHE BOOL "" FORCE)
set(ASSIMP_NO_EXPORT              ON  CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_DLL_EXPORT       OFF)
set(ASSIMP_INSTALL                OFF)
set(ASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_OBJ_IMPORTER     ON  CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_GLTF_IMPORTER    ON  CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ZLIB             ON  CACHE BOOL "" FORCE)

set(GLM_BUILD_LIBRARY             ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(TARGET_SAMPLES OFF CACHE INTERNAL "")
set(TARGET_UNIT_TESTS OFF CACHE INTERNAL "")
set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE INTERNAL "")

add_subdirectory(deps/jolt/Build)
add_subdirectory(deps/assimp)
add_subdirectory(deps/sdl)
add_subdirectory(deps/bgfx)
add_subdirectory(deps/entt)
add_subdirectory(deps/taskflow)
add_subdirectory(deps/glm)

file(GLOB_RECURSE IMGUI_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/deps/imgui/*.cpp"
)
# The workbench's windows, sections, graphs and nodes register themselves: a file in the folder is all it takes.
# Don't put them in a static library: nothing refers to them by name, so the linker would leave them out.
file(GLOB_RECURSE WORKBENCH_SRC CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/workbench/*.cpp")
add_compile_options(/bigobj)

add_executable(ROJ
    ${IMGUI_SRC}
    deps/stb/stb_image.cpp
    src/gfx/mesh.cpp
    src/gfx/internal/texture_impl.cpp
    src/gfx/renderer.cpp
    src/gfx/lighting.cpp
    src/gfx/environment.cpp
    src/gfx/passes.cpp
    src/gfx/common.cpp
    src/app/clock.cpp
    src/app/platform.cpp
    src/app/log.cpp
    src/asset/scene.cpp
    src/asset/import.cpp
    src/entity/transform.cpp
    src/entity/shapes.cpp

    
    src/animation/animation.cpp
    src/animation/builder.cpp
    src/animation/graph.cpp
    src/animation/pose.cpp
    src/physics/jolt.cpp
    ${WORKBENCH_SRC}
    src/main.cpp)

target_include_directories(ROJ
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/deps/stb
        ${CMAKE_CURRENT_SOURCE_DIR}/deps/nlohmann
        ${CMAKE_CURRENT_SOURCE_DIR}/deps/imgui

)


target_link_libraries(ROJ
    PUBLIC
        assimp
        Taskflow
        EnTT
        SDL3::SDL3
        glm::glm
        bgfx
        bimg
        bimg_decode
        bimg_encode
        bx
        Jolt
)
target_compile_options(ROJ PRIVATE $<$<CONFIG:Release>:/Zi>)
target_link_options(ROJ PRIVATE $<$<CONFIG:Release>:/DEBUG>)

